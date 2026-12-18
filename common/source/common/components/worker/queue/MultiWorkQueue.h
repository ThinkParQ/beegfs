#pragma once

#include <common/app/log/LogContext.h>
#include <common/components/worker/queue/AbstractWorkQueue.h>
#include <common/components/worker/Work.h>
#include <common/threading/Mutex.h>
#include <common/threading/Condition.h>
#include <common/toolkit/NamedException.h>
#include <common/toolkit/HighResolutionStats.h>
#include <common/toolkit/Time.h>
#include <common/Common.h>
#include "ListWorkContainer.h"
#include "PersonalWorkQueue.h"

#include <mutex>


DECLARE_NAMEDEXCEPTION(MultiWorkQueueException, "MultiWorkQueueException")


class MultiWorkQueue; // forward declaration


typedef std::map<uint16_t, MultiWorkQueue*> MultiWorkQueueMap; // maps targetIDs to WorkQueues
typedef MultiWorkQueueMap::iterator MultiWorkQueueMapIter;
typedef MultiWorkQueueMap::const_iterator MultiWorkQueueMapCIter;
typedef MultiWorkQueueMap::value_type MultiWorkQueueMapVal;



class MultiWorkQueue : public AbstractWorkQueue
{
   private:
      // type definitions
      typedef std::vector<AbstractWorkContainer*> WorkListVec;
      typedef WorkListVec::iterator WorkListVecIter;
      typedef WorkListVec::const_iterator WorkListVecCIter;


   public:
      MultiWorkQueue();
      ~MultiWorkQueue();

      Work* waitForDirectWork(HighResolutionStats& newStats,
         PersonalWorkQueue* personalWorkQueue) override;
      Work* waitForAnyWork(HighResolutionStats& newStats,
         PersonalWorkQueue* personalWorkQueue) override;

      void registerWorker(PersonalWorkQueue* personalWorkQueue, QueueWorkType workType) override;

      void setIndirectWorkList(AbstractWorkContainer* newWorkList);

      void getStatsAsStr(std::string& outIndirectQueueStats, std::string& outDirectQueueStats,
         std::string& outBusyStats) override;


   private:
      AbstractWorkContainer* directWorkList;
      AbstractWorkContainer* indirectWorkList;

      Mutex mutex;
      Condition newDirectWorkCond; // direct workers wait only on this condition
      Condition newWorkCond; // for any type of work (indirect workers wait on this condition)

      size_t numPendingWorks; // length of direct+indirect list (not incl personal list)
      unsigned lastWorkListVecIdx; // toggles indirect workers types of work (% queue types)
      WorkListVec workListVec; // used to toggle next work type with nextWorkType as index

      HighResolutionStats stats;

   public:
      void addDirectWork(Work* work, unsigned userID = ABSTRACTWORKQUEUE_DEFAULT_USERID) override
      {
#ifdef BEEGFS_DEBUG_PROFILING
         LOG(WORKQUEUES, DEBUG, "Adding direct work item.", work);
#endif

         std::lock_guard<Mutex> mutexLock(mutex);

         directWorkList->addWork(work, userID);

         numPendingWorks++;

         newWorkCond.signal();
         newDirectWorkCond.signal();
      }

      void addIndirectWork(Work* work, unsigned userID = ABSTRACTWORKQUEUE_DEFAULT_USERID) override
      {
#ifdef BEEGFS_DEBUG_PROFILING
         LOG(WORKQUEUES, DEBUG, "Adding indirect work item.", work);
#endif

         std::lock_guard<Mutex> mutexLock(mutex);

         indirectWorkList->addWork(work, userID);

         numPendingWorks++;

         newWorkCond.signal();
      }

      void addPersonalWork(Work* work, PersonalWorkQueue* personalQ) override
      {
         /* note: this is in the here (instead of the PersonalWorkQueue) because the MultiWorkQueue
            mutex also syncs the personal queue. */

         std::lock_guard<Mutex> mutexLock(mutex);

         personalQ->addWork(work);

         // note: we do not increase numPendingWorks here (it is only for the other queues)

         // we assume this method is rarely used, so we just wake up all wokers (inefficient)
         newDirectWorkCond.broadcast();
         newWorkCond.broadcast();
      }

      size_t getDirectWorkListSize() override
      {
         std::lock_guard<Mutex> mutexLock(mutex);
         return directWorkList->getSize();
      }

      size_t getIndirectWorkListSize() override
      {
         std::lock_guard<Mutex> mutexLock(mutex);
         return indirectWorkList->getSize();
      }

      bool getIsPersonalQueueEmpty(PersonalWorkQueue* personalQ) override
      {
         std::lock_guard<Mutex> mutexLock(mutex);
         return personalQ->getIsWorkListEmpty();
      }

      size_t getNumPendingWorks() override
      {
         std::lock_guard<Mutex> mutexLock(mutex);
         return numPendingWorks;
      }

      /**
       * Returns current stats and _resets_ them.
       */
      void getAndResetStats(HighResolutionStats* outStats) override
      {
         std::lock_guard<Mutex> mutexLock(mutex);

         *outStats = stats;
         outStats->rawVals.queuedRequests = numPendingWorks;

         /* note: we only reset incremental stats vals, because otherwise we would lose info
            like number of busyWorkers */
         HighResolutionStatsTk::resetIncStats(&stats);
      }


};

