#pragma once


#include <common/components/worker/Work.h>

#include <string>


#define ABSTRACTWORKQUEUE_DEFAULT_USERID  (~0) // usually similar to NETMESSAGE_DEFAULT_USERID


// only pointers/references are used below, so forward declarations suffice
class PersonalWorkQueue;
struct HighResolutionStats;


// Work type of a worker and of a work list.
// Note: these numbers are also used as indices into the per-queue work-list vector (direct first,
// then indirect), so keep the order in sync with that vector when changing this enum.
enum QueueWorkType
{
   QueueWorkType_DIRECT=0,
   QueueWorkType_INDIRECT,

   QueueWorkType_FINAL_DONTUSE // the final element as terminating vector index
};


// Abstract contract for a worker work queue.
//
// Producers (stream listeners and other components) push work with addDirectWork/addIndirectWork.
// Worker threads pull work with waitForDirectWork/waitForAnyWork and register themselves once via
// registerWorker. Monitoring reads aggregate numbers via the get*/getStats methods.
//
// Implementations:
//  - MultiWorkQueue:   a single queue behind one lock (the long-standing default).
//  - ShardedWorkQueue: several independent shards, to spread the lock contention.
class AbstractWorkQueue
{
   public:
      virtual ~AbstractWorkQueue() {};

      // --- producer side (called by stream listeners and other components) ---

      virtual void addDirectWork(Work* work,
         unsigned userID = ABSTRACTWORKQUEUE_DEFAULT_USERID) = 0;
      virtual void addIndirectWork(Work* work,
         unsigned userID = ABSTRACTWORKQUEUE_DEFAULT_USERID) = 0;

      // Assign work to one specific worker's personal queue. Rarely used (e.g. barriers during
      // buddy resync). Synchronized by the (owning shard's) queue mutex.
      virtual void addPersonalWork(Work* work, PersonalWorkQueue* personalWorkQueue) = 0;

      // --- consumer side (called by the worker thread that owns personalWorkQueue) ---

      // Block until direct (or personal) work is available, then return one item.
      // Called only by direct workers.
      virtual Work* waitForDirectWork(HighResolutionStats& newStats,
         PersonalWorkQueue* personalWorkQueue) = 0;
      // Block until any (direct/indirect/personal) work is available, then return one item.
      // Called by indirect (non-specialized) workers.
      virtual Work* waitForAnyWork(HighResolutionStats& newStats,
         PersonalWorkQueue* personalWorkQueue) = 0;

      // Register a worker with the queue at startup. Must be called exactly once per worker,
      // before its first waitFor...Work() call. The worker is identified by its personalWorkQueue
      // and workType; sharded implementations use these to bind the worker to a shard.
      virtual void registerWorker(PersonalWorkQueue* personalWorkQueue, QueueWorkType workType) = 0;

      // --- status / monitoring (aggregated across shards by sharded implementations) ---

      virtual bool getIsPersonalQueueEmpty(PersonalWorkQueue* personalWorkQueue) = 0;
      virtual size_t getNumPendingWorks() = 0;
      virtual size_t getDirectWorkListSize() = 0;
      virtual size_t getIndirectWorkListSize() = 0;

      // Copy out current stats and reset the incremental counters (busyWorkers is kept).
      virtual void getAndResetStats(HighResolutionStats* outStats) = 0;
      virtual void getStatsAsStr(std::string& outIndirectQueueStats,
         std::string& outDirectQueueStats, std::string& outBusyStats) = 0;
};

