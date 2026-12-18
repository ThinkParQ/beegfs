#include <program/Program.h>
#include "ShardedInodeDirStore.h"


/**
 * Note: not inlined as we need to include <program/Program.h>
 */
ShardedInodeDirStore::ShardedInodeDirStore()
{
   Config* cfg = Program::getApp()->getConfig();

   unsigned numShards = cfg->getTuneNumStreamListeners();
   if (unlikely(!numShards) )
      numShards = 1;

   stores.reserve(numShards);

   for (unsigned i = 0; i < numShards; i++)
      stores.emplace_back(new InodeDirStore() );
}

size_t ShardedInodeDirStore::getSize()
{
   size_t total = 0;

   for (auto& store : stores)
      total += store->getSize();

   return total;
}

size_t ShardedInodeDirStore::getCacheSize()
{
   size_t total = 0;

   for (auto& store : stores)
      total += store->getCacheSize();

   return total;
}

/**
 * @return true if any shard triggered a cache flush
 */
bool ShardedInodeDirStore::cacheSweepAsync()
{
   bool swept = false;

   for (auto& store : stores)
   {
      // note: call first, so that every shard is swept whatever the previous result was
      const bool shardSwept = store->cacheSweepAsync();
      swept = swept || shardSwept;
   }

   return swept;
}

void ShardedInodeDirStore::invalidateMirroredDirInodes()
{
   /* each shard takes its own write lock in turn, rather than all of them at once. the only
      caller (StorageResyncStartedMsgEx) runs with the workers paused, so a store-wide atomic
      snapshot is not needed. */
   for (auto& store : stores)
      store->invalidateMirroredDirInodes();
}
