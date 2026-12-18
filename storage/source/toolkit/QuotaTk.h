#pragma once

#include <common/storage/StorageErrors.h>
#include <common/storage/quota/QuotaData.h>
#include <storage/QuotaBlockDevice.h>

class QuotaTk {
   public:
      static FhgfsOpsErr queryEntriesInRange(const QuotaBlockDevice& device, uint16_t targetID,
         uint32_t rangeStart, uint32_t rangeEnd, uint32_t maxResults, QuotaDataType type,
         QuotaDataMap& outQuotaData);
      static FhgfsOpsErr queryEntriesInList(const QuotaBlockDevice& device, uint16_t targetID,
         QuotaDataType type, const UIntList& quotaIDs, QuotaDataMap& outQuotaData);

   private:
      QuotaTk();
};

