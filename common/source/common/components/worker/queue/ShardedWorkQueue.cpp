#include "ShardedWorkQueue.h"

#include <common/toolkit/StringTk.h>

#include <sstream>


ShardedWorkQueue::ShardedWorkQueue(unsigned numShards, bool pinDirectWorkerToShard0)
   : pinDirectWorkerToShard0(pinDirectWorkerToShard0)
{
   // Only meta's pinned-direct layout is implemented so far (direct work + the one direct worker
   // live on shard 0). The sharded-direct layout is a later stage.
   BEEGFS_BUG_ON(!pinDirectWorkerToShard0,
      "ShardedWorkQueue: sharded direct path not implemented yet");

   shards.reserve(numShards);
   for (unsigned i=0; i < numShards; i++)
      shards.push_back(std::unique_ptr<Shard>(new Shard() ) );
}

ShardedWorkQueue::~ShardedWorkQueue() = default;

/**
 * Wait for direct work. Serves the single direct worker, which is pinned to shard 0, so this just
 * waits on that one shard exactly like MultiWorkQueue — no stealing, no polling.
 */
Work* ShardedWorkQueue::waitForDirectWork(HighResolutionStats& newStats,
   PersonalWorkQueue* personalWorkQueue)
{
   Shard& shard = *shards[personalWorkQueue->shardIdx]; // pinned to shard 0

   std::lock_guard<Mutex> mutexLock(shard.mutex);

   HighResolutionStatsTk::addHighResIncStats(newStats, shard.stats);
   shard.stats.rawVals.busyWorkers--;

   while (shard.directWorkList->getIsEmpty() && likely(personalWorkQueue->getIsWorkListEmpty() ) )
      shard.newDirectWorkCond.wait(&shard.mutex);

   shard.stats.rawVals.busyWorkers++;

   // personal is always first
   if (unlikely(!personalWorkQueue->getIsWorkListEmpty() ) )
      return personalWorkQueue->getAndPopFirstWork();

   Work* work = shard.directWorkList->getAndPopNextWork();
   shard.numPendingWorks--;
   return work;
}

/**
 * Wait for any work. For indirect (non-specialized) workers. Serves the worker's own shard; if that
 * is empty, steals one item from another shard, else sleeps briefly and retries.
 */
Work* ShardedWorkQueue::waitForAnyWork(HighResolutionStats& newStats,
   PersonalWorkQueue* personalWorkQueue)
{
   Shard& shard = *shards[personalWorkQueue->shardIdx];
   const unsigned ownShardIdx = (unsigned)personalWorkQueue->shardIdx;

   std::unique_lock<Mutex> mutexLock(shard.mutex);

   HighResolutionStatsTk::addHighResIncStats(newStats, shard.stats);
   shard.stats.rawVals.busyWorkers--;

   while (!shard.numPendingWorks && likely(personalWorkQueue->getIsWorkListEmpty() ) )
   {
      // own shard empty: try to steal from another shard before sleeping
      mutexLock.unlock();
      Work* stolen = stealFromOtherShards(ownShardIdx);
      mutexLock.lock();

      if (stolen)
      {
         shard.stats.rawVals.busyWorkers++;
         return stolen;
      }

      // nothing to steal: sleep with a timeout, then re-check. The timeout is needed because work
      // enqueued on another shard only signals that shard's condition, so we must poll to notice a
      // backlog there. Re-test first, in case work arrived while we were stealing.
      if (!shard.numPendingWorks && personalWorkQueue->getIsWorkListEmpty() )
         shard.newWorkCond.timedwait(&shard.mutex, SHARDEDWORKQUEUE_SHARD_POLL_MS);
   }

   shard.stats.rawVals.busyWorkers++;

   #ifdef BEEGFS_DEBUG
      // sanity check: numPendingWorks matches the actual queued count on this shard
      size_t numQueuedWorks = 0;
      for (unsigned i=0; i < QueueWorkType_FINAL_DONTUSE; i++)
         numQueuedWorks += shard.workListVec[i]->getSize();

      if (unlikely(numQueuedWorks != shard.numPendingWorks) )
         throw ShardedWorkQueueException("numQueuedWorks != numPendingWorks: " +
            StringTk::uint64ToStr(numQueuedWorks) + "!=" +
            StringTk::uint64ToStr(shard.numPendingWorks) );
   #endif // BEEGFS_DEBUG

   // personal is always first
   if (unlikely(!personalWorkQueue->getIsWorkListEmpty() ) )
      return personalWorkQueue->getAndPopFirstWork();

   Work* work = popNextWork(shard);
   if (likely(work != nullptr) )
      return work;

   throw ShardedWorkQueueException("Unexpected in " + std::string(__func__) + ": "
      "shard has no work. numPendingWorks: " + StringTk::uint64ToStr(shard.numPendingWorks) );
}

/**
 * Pop the next work item from a shard, round-robin over the work types for fairness.
 * Caller must hold shard.mutex. Returns nullptr if the shard's direct+indirect lists are empty.
 */
Work* ShardedWorkQueue::popNextWork(Shard& shard)
{
   for (unsigned i=0; i < QueueWorkType_FINAL_DONTUSE; i++)
   {
      // advance to the next work type (keeps direct/indirect fair)
      shard.lastWorkListVecIdx = (shard.lastWorkListVecIdx + 1) % QueueWorkType_FINAL_DONTUSE;

      AbstractWorkContainer* currentWorkList = shard.workListVec[shard.lastWorkListVecIdx];
      if (!currentWorkList->getIsEmpty() )
      {
         Work* work = currentWorkList->getAndPopNextWork();
         shard.numPendingWorks--;
         return work;
      }
   }

   return nullptr;
}

/**
 * Try to steal one indirect work item from another shard. Scans the other shards starting just
 * after our own (to spread the load). Uses tryLock and never blocks: a shard that is busy is
 * already being served, and blocking here would reintroduce the cross-shard contention that
 * sharding removes. Returns nullptr if no other shard had stealable work.
 *
 * Only indirect work is stolen; direct work stays on shard 0 with its dedicated direct worker.
 */
Work* ShardedWorkQueue::stealFromOtherShards(unsigned ownShardIdx)
{
   const size_t numShards = shards.size();

   for (size_t i=1; i < numShards; i++)
   {
      Shard& victim = *shards[(ownShardIdx + i) % numShards];

      if (!victim.mutex.tryLock() )
         continue; // busy -> already being served

      Work* work = nullptr;
      if (!victim.indirectWorkList->getIsEmpty() )
      {
         work = victim.indirectWorkList->getAndPopNextWork();
         victim.numPendingWorks--;
      }

      victim.mutex.unlock();

      if (work)
         return work;
   }

   return nullptr;
}

/**
 * Register a worker: bind it to a shard (once, before it ever waits) and count it as busy on that
 * shard. The busyWorkers++ here is balanced by the busyWorkers-- on the worker's first
 * waitFor...Work() call (same accounting as MultiWorkQueue).
 */
void ShardedWorkQueue::registerWorker(PersonalWorkQueue* personalWorkQueue, QueueWorkType workType)
{
   personalWorkQueue->shardIdx = getShardForWorker(workType);

   Shard& shard = *shards[personalWorkQueue->shardIdx];
   std::lock_guard<Mutex> mutexLock(shard.mutex);
   shard.stats.rawVals.busyWorkers++;
}

/**
 * Returns current stats summed across all shards and _resets_ the incremental counters.
 * Monitoring sees one server, exactly as with a single MultiWorkQueue.
 */
void ShardedWorkQueue::getAndResetStats(HighResolutionStats* outStats)
{
   HighResolutionStatsTk::resetStats(outStats);

   size_t pending = 0;
   for (auto& shard : shards)
   {
      std::lock_guard<Mutex> mutexLock(shard->mutex);

      HighResolutionStatsTk::addHighResIncStats(shard->stats, *outStats);
      outStats->rawVals.busyWorkers += shard->stats.rawVals.busyWorkers;
      pending += shard->numPendingWorks;

      // reset only incremental vals, so we don't lose busyWorkers (same as MultiWorkQueue)
      HighResolutionStatsTk::resetIncStats(&shard->stats);
   }

   outStats->rawVals.queuedRequests = pending;
}

/**
 * Note: Holds each shard's lock in turn while generating stats strings => slow => use carefully.
 */
void ShardedWorkQueue::getStatsAsStr(std::string& outIndirectQueueStats,
   std::string& outDirectQueueStats, std::string& outBusyStats)
{
   std::ostringstream indirectStream;
   std::ostringstream directStream;
   unsigned busyWorkers = 0;
   uint64_t workRequests = 0;
   uint64_t diskReadBytes = 0;
   uint64_t diskWriteBytes = 0;

   for (size_t i=0; i < shards.size(); i++)
   {
      Shard& shard = *shards[i];
      std::string indirectStr;
      std::string directStr;

      {
         std::lock_guard<Mutex> mutexLock(shard.mutex);

         shard.indirectWorkList->getStatsAsStr(indirectStr);
         shard.directWorkList->getStatsAsStr(directStr);

         busyWorkers    += shard.stats.rawVals.busyWorkers;
         workRequests   += shard.stats.incVals.workRequests;
         diskReadBytes  += shard.stats.incVals.diskReadBytes;
         diskWriteBytes += shard.stats.incVals.diskWriteBytes;
      }

      indirectStream << "* Shard " << i << ":" << std::endl << indirectStr;
      directStream   << "* Shard " << i << ":" << std::endl << directStr;
   }

   outIndirectQueueStats = indirectStream.str();
   outDirectQueueStats = directStream.str();

   std::ostringstream busyStream;
   busyStream << "* Queue shards:  " << shards.size() << std::endl;
   busyStream << "* Busy workers:  " << busyWorkers << std::endl;
   busyStream << "* Work Requests: " << workRequests << " (reset every second)" << std::endl;
   busyStream << "* Bytes read:    " << diskReadBytes << " (reset every second)" << std::endl;
   busyStream << "* Bytes written: " << diskWriteBytes << " (reset every second)" << std::endl;
   outBusyStats = busyStream.str();
}
