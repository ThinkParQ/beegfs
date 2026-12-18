#pragma once


#include "common/toolkit/serialization/Serialization.h"
#include <common/net/message/NetMessage.h>
#include <common/storage/quota/QuotaData.h>
#include <common/storage/quota/Quota.h>
#include <common/Common.h>


class GetQuotaInfoRespMsg: public NetMessageSerdes<GetQuotaInfoRespMsg>
{
   public:
      // The number of bytes taken by this struct serialized on the wire (without the map contents).
      // Important for calculating max quota entries per message, so must be updated if the struct
      // or serialization changes.
      static const auto SERIALIZED_SIZE = 4 + 8;

      static const uint8_t HAS_MORE_ENTRIES_COMPATFLAG = 1;

      GetQuotaInfoRespMsg(QuotaDataMap* quotaData, QuotaInodeSupport inodeSupport)
         : BaseType(NETMSGTYPE_GetQuotaInfoResp), quotaData(quotaData),
           quotaInodeSupport(inodeSupport) {};

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx
            % obj->quotaInodeSupport
            % serdes::backedPtr(obj->quotaData, obj->parsed.quotaData);
      }

   private:
      QuotaDataMap* quotaData;
      uint32_t quotaInodeSupport;

      // for deserialization
      struct {
         QuotaDataMap quotaData;
      } parsed;
};

