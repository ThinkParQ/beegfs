#pragma once

#include <common/Common.h>
#include <common/threading/Mutex.h>
#include <common/threading/RWLockGuard.h>
#include <common/threading/UniqueRWLock.h>
#include <common/threading/RWLock.h>

#include <map>
#include <mutex>
#include <string>

struct ChunkLock
{
   RWLock lock;
   unsigned refs = 0; // holders and waiters; the entry is erased when this drops to 0
};

struct ChunkLockStoreContents
{
   std::map<std::string, ChunkLock> lockedChunks; // only chunks that are held or awaited
   Mutex lockedChunksMutex;
};

/**
 * Can be used to lock access to a chunk, especially needed for resync; locks will be on a very
 * high, abstract level, as we do only restrict access by chunk ID.
 *
 * Chunks can be locked exclusively (lockChunk) or shared (lockChunkShared). Shared holders only
 * exclude exclusive holders, not each other. RWLock prefers writers, so a stream of shared lockers
 * cannot starve an exclusive one.
 *
 * Locks are not reentrant; a thread must not request a chunk lock it already holds in any mode.
 * A chunk lock must be unlocked by the thread that locked it.
 */
class ChunkLockStore
{
   friend class GenericDebugMsgEx;

   public:
      ChunkLockStore() { };

   private:
      std::map<uint16_t, std::shared_ptr<ChunkLockStoreContents>> targetsMap;
      RWLock targetsLock; // synchronizes insertion into targetsMap

      ChunkLockStoreContents* getOrInsertTargetLockStore(uint16_t targetID)
      {
         UniqueRWLock lock(targetsLock, SafeRWLock_READ);

         auto targetsIter = targetsMap.find(targetID);
         if (targetsIter != targetsMap.end())
         {
            return targetsIter->second.get();
         }
         else
         {
            lock.unlock();
            lock.lock(SafeRWLock_WRITE);

            return targetsMap.insert({targetID, std::make_shared<ChunkLockStoreContents>()})
               .first->second.get();
         }
      }

      ChunkLockStoreContents* findTargetLockStore(uint16_t targetID)
      {
         RWLockGuard lock(targetsLock, SafeRWLock_READ);
         auto targetsIter = targetsMap.find(targetID);

         if (unlikely(targetsIter == targetsMap.end()))
         {
            LogContext(__func__).log(Log_WARNING,
               "Tried to access chunk lock, but target not found in lock map. Printing backtrace. "
               "targetID: " + StringTk::uintToStr(targetID) );
            LogContext(__func__).logBacktrace();

            return nullptr;
         }

         return targetsIter->second.get();
      }

      // the reference keeps the entry alive, so the lock can be waited for outside the mutex
      RWLock& referenceChunk(uint16_t targetID, const std::string& chunkID)
      {
         auto targetLockStore = getOrInsertTargetLockStore(targetID);

         const std::lock_guard<Mutex> chunksLock(targetLockStore->lockedChunksMutex);

         ChunkLock& chunk = targetLockStore->lockedChunks[chunkID];
         chunk.refs++;
         return chunk.lock;
      }

      void releaseChunk(uint16_t targetID, const std::string& chunkID)
      {
         auto targetLockStore = findTargetLockStore(targetID);
         if(unlikely(targetLockStore == nullptr))
            return;

         const std::lock_guard<Mutex> chunksLock(targetLockStore->lockedChunksMutex);

         auto lockChunksIter = targetLockStore->lockedChunks.find(chunkID);
         if(unlikely(lockChunksIter == targetLockStore->lockedChunks.end() ) )
         {
            LogContext(__func__).log(Log_WARNING,
               "Tried to unlock chunk, but chunk is not locked. Printing backtrace. "
               "targetID: " + StringTk::uintToStr(targetID) + "; "
               "chunkID: " + chunkID);
            LogContext(__func__).logBacktrace();
            return;
         }

         lockChunksIter->second.lock.unlock();

         if (!--lockChunksIter->second.refs)
            targetLockStore->lockedChunks.erase(lockChunksIter);
      }

   public:
      void lockChunk(uint16_t targetID, const std::string& chunkID)
      {
         referenceChunk(targetID, chunkID).writeLock();
      }

      void unlockChunk(uint16_t targetID, const std::string& chunkID)
      {
         releaseChunk(targetID, chunkID);
      }

      void lockChunkShared(uint16_t targetID, const std::string& chunkID)
      {
         referenceChunk(targetID, chunkID).readLock();
      }

      void unlockChunkShared(uint16_t targetID, const std::string& chunkID)
      {
         releaseChunk(targetID, chunkID);
      }

   protected:
      // only used for GenericDebugMsg at the moment; counts waiters as well as holders
      size_t getSize(uint16_t targetID)
      {
         auto targetLockStore = findTargetLockStore(targetID);
         if(!targetLockStore)
            return 0;

         const std::lock_guard<Mutex> chunksLock(targetLockStore->lockedChunksMutex);

         return targetLockStore->lockedChunks.size();
      }

      StringSet getLockStoreCopy(uint16_t targetID)
      {
         StringSet outLockStore;

         auto targetLockStore = findTargetLockStore(targetID);
         if(targetLockStore) // map does exist
         {
            const std::lock_guard<Mutex> chunksLock(targetLockStore->lockedChunksMutex);

            for (const auto& chunk : targetLockStore->lockedChunks)
               outLockStore.insert(chunk.first);
         }

         return outLockStore;
      }
};
