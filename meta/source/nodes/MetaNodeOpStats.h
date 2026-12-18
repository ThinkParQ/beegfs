#pragma once

#include <common/nodes/OpCounter.h>
#include <common/threading/UniqueRWLock.h>
#include <common/nodes/Node.h>
#include <common/nodes/NodeOpStats.h>

/**
 * Count filesystem metadata operations
 */
class MetaNodeOpStats : public NodeOpStats
{
   public:

      /**
       * Update operation counter for the given nodeIP and userID.
       *
       * @param nodeIP IP of the node
       * @param opType the filesystem operation to count
       */
      void updateNodeOp(const IPAddress& nodeIP, MetaOpCounterTypes opType, unsigned userID)
      {
         UniqueRWLock safeLock(lock, SafeRWLock_READ);

         uint128_t cookieIP = nodeIP.toUint128();
         NodeOpCounterMapIter nodeIter = clientCounterMap.find(cookieIP);
         NodeOpCounterMapIter userIter = userCounterMap.find(userID);

         if( (nodeIter == clientCounterMap.end() ) ||
             (userIter == userCounterMap.end() ) )
         { // nodeIP or userID NOT found in map yet, we need a write lock

            safeLock.unlock(); // possible race, but insert below is a NOOP if key already exists
            safeLock.lock(SafeRWLock_WRITE);

            if(nodeIter == clientCounterMap.end() )
            {
               nodeIter = clientCounterMap.insert(
                  NodeOpCounterMapVal(cookieIP, MetaOpCounter() ) ).first;
            }

            if(userIter == userCounterMap.end() )
            {
               userIter = userCounterMap.insert(
                  NodeOpCounterMapVal(userID, MetaOpCounter() ) ).first;
            }
         }

         nodeIter->second.increaseOpCounter(opType);
         userIter->second.increaseOpCounter(opType);
      }
};


