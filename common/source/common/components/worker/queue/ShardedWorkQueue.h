#pragma once

#include <common/app/log/LogContext.h>
#include <common/components/worker/queue/AbstractWorkQueue.h>
#include <common/components/worker/Work.h>
#include <common/threading/Mutex.h>
#include <common/threading/Condition.h>
#include <common/threading/Atomics.h>
#include <common/toolkit/NamedException.h>
#include <common/toolkit/HighResolutionStats.h>
#include <common/Common.h>
#include "AbstractWorkContainer.h"
#include "ListWorkContainer.h"
#include "PersonalWorkQueue.h"

#include <memory>
#include <mutex>
#include <vector>


DECLARE_NAMEDEXCEPTION(ShardedWorkQueueException, "ShardedWorkQueueException")


// How long an idle worker waits on its own shard before re-checking the other shards for stealable
// work. Needed because enqueuing to shard A only wakes shard A's workers; without this timeout an
// idle worker on shard B would never notice a backlog on shard A (see waitForAnyWork()).
#define SHARDEDWORKQUEUE_SHARD_POLL_MS   10


// A work queue split into N independent shards to reduce lock contention.
//
// Each shard is a self-contained queue (its own lock, lists, wait conditions and stats), so workers
// bound to different shards never contend. Producers spread work across shards round-robin; each
// worker binds to one shard at registerWorker() and serves it. An idle worker whose shard is empty
// steals an item from another shard before sleeping, so no worker idles while work waits.
//
// Used by meta only, and only when the configured shard count is > 1 (the single-queue case builds
// a plain MultiWorkQueue instead). Implements the AbstractWorkQueue contract, so callers and
// Worker treat it exactly like a MultiWorkQueue.
class ShardedWorkQueue : public AbstractWorkQueue
{
   private:
      typedef std::vector<AbstractWorkContainer*> WorkListVec;

      // One independent queue. Everything the hot path touches lives here, so two workers on
      // different shards share neither a lock nor a cache line.
      struct Shard
      {
         Mutex mutex;
         Condition newDirectWorkCond; // direct workers wait on this condition
         Condition newWorkCond;       // any type of work (indirect workers wait on this condition)

         AbstractWorkContainer* directWorkList;
         AbstractWorkContainer* indirectWorkList;
         WorkListVec workListVec;      // [direct, indirect]; indexed by QueueWorkType for fair pop

         size_t numPendingWorks = 0;      // direct+indirect items (not incl. personal lists)
         unsigned lastWorkListVecIdx = 0; // round-robins the work types in popNextWork()

         HighResolutionStats stats;

         Shard()
         {
            directWorkList = new ListWorkContainer();
            indirectWorkList = new ListWorkContainer();
            // order must match QueueWorkType (direct first, then indirect)
            workListVec.push_back(directWorkList);
            workListVec.push_back(indirectWorkList);
            HighResolutionStatsTk::resetStats(&stats);
         }

         ~Shard()
         {
            delete directWorkList;
            delete indirectWorkList;
         }
      };

   public:
      // numShards is expected to be > 1 (meta builds a MultiWorkQueue for the single-queue case).
      // pinDirectWorkerToShard0: meta's layout — the single direct worker and all direct work live on
      // shard 0. (The sharded-direct layout, pinDirectWorkerToShard0=false, is not implemented yet.)
      explicit ShardedWorkQueue(unsigned numShards, bool pinDirectWorkerToShard0 = true);
      ~ShardedWorkQueue();

      Work* waitForDirectWork(HighResolutionStats& newStats,
         PersonalWorkQueue* personalWorkQueue) override;
      Work* waitForAnyWork(HighResolutionStats& newStats,
         PersonalWorkQueue* personalWorkQueue) override;
      void registerWorker(PersonalWorkQueue* personalWorkQueue, QueueWorkType workType) override;

      void getAndResetStats(HighResolutionStats* outStats) override;
      void getStatsAsStr(std::string& outIndirectQueueStats, std::string& outDirectQueueStats,
         std::string& outBusyStats) override;


   private:
      std::vector<std::unique_ptr<Shard>> shards; // Shard holds a Mutex/Conditions -> non-movable

      // When true (meta's layout): the single direct worker binds to shard 0 AND all direct work is
      // enqueued there, keeping the direct path on one lock. When false (future): direct work and
      // direct workers are sharded like indirect. Only true is implemented so far.
      const bool pinDirectWorkerToShard0;

      AtomicUInt32 nextEnqueueShard; // round-robins producers across shards
      AtomicUInt32 nextWorkerShard;  // round-robins workers across shards at registration

      // Round-robin shard for the producer side. Unsigned overflow wraps cleanly; the modulo keeps
      // the index valid, so a wrap is harmless.
      Shard& getShardForEnqueue()
      {
         return *shards[nextEnqueueShard.increase() % shards.size()];
      }

      // Where addDirectWork() puts work: shard 0 when direct is pinned (meta), else round-robin.
      Shard& getShardForDirectEnqueue()
      {
         return pinDirectWorkerToShard0 ? *shards[0] : getShardForEnqueue();
      }

      // The shard a newly-registering worker binds to: direct workers -> shard 0 when pinned,
      // everything else round-robin.
      int getShardForWorker(QueueWorkType workType)
      {
         if (pinDirectWorkerToShard0 && workType == QueueWorkType_DIRECT)
            return 0;
         return (int)(nextWorkerShard.increase() % shards.size());
      }

      Work* popNextWork(Shard& shard);              // caller holds shard.mutex; returns nullptr if shard is empty
      Work* stealFromOtherShards(unsigned ownShardIdx); // returns one indirect item from another shard, or nullptr


   public:
      void addDirectWork(Work* work, unsigned userID = ABSTRACTWORKQUEUE_DEFAULT_USERID) override
      {
#ifdef BEEGFS_DEBUG_PROFILING
         LOG(WORKQUEUES, DEBUG, "Adding direct work item.", work);
#endif
         Shard& shard = getShardForDirectEnqueue();
         std::lock_guard<Mutex> mutexLock(shard.mutex);

         shard.directWorkList->addWork(work, userID);
         shard.numPendingWorks++;

         shard.newWorkCond.signal();
         shard.newDirectWorkCond.signal();
      }

      void addIndirectWork(Work* work, unsigned userID = ABSTRACTWORKQUEUE_DEFAULT_USERID) override
      {
#ifdef BEEGFS_DEBUG_PROFILING
         LOG(WORKQUEUES, DEBUG, "Adding indirect work item.", work);
#endif
         Shard& shard = getShardForEnqueue();
         std::lock_guard<Mutex> mutexLock(shard.mutex);

         shard.indirectWorkList->addWork(work, userID);
         shard.numPendingWorks++;

         shard.newWorkCond.signal();
      }

      // Personal work goes to the owning worker's bound shard, synced by that shard's mutex.
      void addPersonalWork(Work* work, PersonalWorkQueue* personalWorkQueue) override
      {
         // worker must be registered (bound to a shard) before it gets personal work
         BEEGFS_BUG_ON(personalWorkQueue->shardIdx < 0, "worker not registered with the queue yet");
         Shard& shard = *shards[personalWorkQueue->shardIdx];
         std::lock_guard<Mutex> mutexLock(shard.mutex);

         personalWorkQueue->addWork(work);
         // note: personal work is not counted in numPendingWorks (same as MultiWorkQueue)

         // rarely used, so just wake all of this shard's workers (inefficient but simple)
         shard.newDirectWorkCond.broadcast();
         shard.newWorkCond.broadcast();
      }

      bool getIsPersonalQueueEmpty(PersonalWorkQueue* personalWorkQueue) override
      {
         // worker must be registered (bound to a shard) before this is queried
         BEEGFS_BUG_ON(personalWorkQueue->shardIdx < 0, "worker not registered with the queue yet");
         Shard& shard = *shards[personalWorkQueue->shardIdx];
         std::lock_guard<Mutex> mutexLock(shard.mutex);
         return personalWorkQueue->getIsWorkListEmpty();
      }

      // Aggregate counts across all shards (each read under its own lock).
      size_t getNumPendingWorks() override
      {
         size_t size = 0;
         for (auto& shard : shards)
         {
            std::lock_guard<Mutex> mutexLock(shard->mutex);
            size += shard->numPendingWorks;
         }
         return size;
      }

      size_t getDirectWorkListSize() override
      {
         size_t size = 0;
         for (auto& shard : shards)
         {
            std::lock_guard<Mutex> mutexLock(shard->mutex);
            size += shard->directWorkList->getSize();
         }
         return size;
      }

      size_t getIndirectWorkListSize() override
      {
         size_t size = 0;
         for (auto& shard : shards)
         {
            std::lock_guard<Mutex> mutexLock(shard->mutex);
            size += shard->indirectWorkList->getSize();
         }
         return size;
      }
};
