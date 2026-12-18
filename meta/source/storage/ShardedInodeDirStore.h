#pragma once

#include "InodeDirStore.h"

/**
 * Routes directory operations to one of several InodeDirStore shards, picked by directory ID.
 *
 * Each shard is a complete InodeDirStore with its own lock, map and reference cache, so work on
 * directories that land in different shards does not contend. A directory ID always maps to the
 * same shard, so which shard holds it is an implementation detail - nothing outside this class
 * needs to know the store is split.
 *
 * Note on the cache: every shard gets the full tuneDirMetadataCacheLimit, so at most
 * limit * tuneNumStreamListeners dir inodes are cached in total. Splitting the configured limit between
 * shards instead would let one shard evict directories that a single cache would have kept, and
 * every eviction turns the next reference into a cache miss - which is the path that still needs
 * the write lock.
 */
class ShardedInodeDirStore
{
   public:
      ShardedInodeDirStore();

      // shards own locks and live references, so this store must not be copied or moved
      ShardedInodeDirStore(const ShardedInodeDirStore&) = delete;
      ShardedInodeDirStore(ShardedInodeDirStore&&) = delete;

      ShardedInodeDirStore& operator=(const ShardedInodeDirStore&) = delete;
      ShardedInodeDirStore& operator=(ShardedInodeDirStore&&) = delete;

      size_t getSize();
      size_t getCacheSize();
      bool cacheSweepAsync();
      void invalidateMirroredDirInodes();

      DirInode* referenceDirInode(const std::string& dirID, bool isBuddyMirrored, bool forceLoad)
      {
         return shard(dirID).referenceDirInode(dirID, isBuddyMirrored, forceLoad);
      }

      void releaseDir(const std::string& dirID)
      {
         shard(dirID).releaseDir(dirID);
      }

      FhgfsOpsErr removeDirInode(const std::string& dirID, bool isBuddyMirrored)
      {
         return shard(dirID).removeDirInode(dirID, isBuddyMirrored);
      }

      FhgfsOpsErr stat(const std::string& dirID, bool isBuddyMirrored, StatData& outStatData,
         NumNodeID* outParentNodeID, std::string* outParentEntryID)
      {
         return shard(dirID).stat(dirID, isBuddyMirrored, outStatData, outParentNodeID,
            outParentEntryID);
      }

      FhgfsOpsErr setAttr(const std::string& dirID, bool isBuddyMirrored, int validAttribs,
         SettableFileAttribs* attribs)
      {
         return shard(dirID).setAttr(dirID, isBuddyMirrored, validAttribs, attribs);
      }


   private:
      std::vector<std::unique_ptr<InodeDirStore>> stores;

      InodeDirStore& shard(const std::string& dirID)
      {
         if (stores.size() == 1)
            return *stores[0]; // unsharded: skip hashing entirely

         return *stores[std::hash<std::string>()(dirID) % stores.size()];
      }
};
