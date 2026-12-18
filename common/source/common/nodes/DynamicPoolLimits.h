#pragma once

#include <common/toolkit/MinMaxStore.h>
#include <common/nodes/CapacityPoolType.h>

#include <stdint.h>

class DynamicPoolLimits
{
   public:
      DynamicPoolLimits(int64_t lowLimit, int64_t emergencyLimit,
         int64_t normalSpreadThreshold, int64_t lowSpreadThreshold,
         int64_t lowDynamicLimit, int64_t emergencyDynamicLimit) :
            lowLimit(lowLimit), emergencyLimit(emergencyLimit),
               normalSpreadThreshold(normalSpreadThreshold), lowSpreadThreshold(lowSpreadThreshold),
               lowDynamicLimit(lowDynamicLimit), emergencyDynamicLimit(emergencyDynamicLimit)
      { }

   private:
      const int64_t lowLimit;
      const int64_t emergencyLimit;
      const int64_t normalSpreadThreshold;
      const int64_t lowSpreadThreshold;
      const int64_t lowDynamicLimit;
      const int64_t emergencyDynamicLimit;

   public:
      // getters
      int64_t getLowLimit() const
      {
         return this->lowLimit;
      }

      int64_t getEmergencyLimit() const
      {
         return this->emergencyLimit;
      }

      int64_t getNormalSpreadThreshold() const
      {
         return this->normalSpreadThreshold;
      }

      int64_t getLowSpreadThreshold() const
      {
         return this->lowSpreadThreshold;
      }

      int64_t getLowDynamicLimit() const
      {
         return this->lowDynamicLimit;
      }

      int64_t getEmergencyDynamicLimit() const
      {
         return this->emergencyDynamicLimit;
      }
};

