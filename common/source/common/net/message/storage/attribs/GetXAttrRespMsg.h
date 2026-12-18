#pragma once

#include <common/app/log/LogContext.h>
#include <common/net/message/NetMessage.h>
#include <common/storage/CacheId.h>
#include <common/Common.h>

// Compat feature flag: response carries the CacheId minted for this
// subscribing RPC's inode watch.
#define GETXATTRRESPMSG_COMPATFLAG_HAS_CACHEID   0x01

class GetXAttrRespMsg : public NetMessageSerdes<GetXAttrRespMsg>
{
   public:
      GetXAttrRespMsg(const CharVector& value, int size, int returnCode)
         : BaseType(NETMSGTYPE_GetXAttrResp),
           value(value), size(size), returnCode(returnCode)
      {
      }

      /**
       * For deserialization only.
       */
      GetXAttrRespMsg() : BaseType(NETMSGTYPE_GetXAttrResp) {}

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx
            % obj->value
            % obj->size
            % obj->returnCode;

         if (obj->isMsgHeaderCompatFeatureFlagSet(GETXATTRRESPMSG_COMPATFLAG_HAS_CACHEID))
         {
            ctx % obj->cacheId;
         }
      }

   private:
      CharVector value;
      int32_t size;
      int32_t returnCode;
      CacheId cacheId = CACHE_ID_NONE;

   public:
      // getters & setters
      const CharVector& getValue() const
      {
         return this->value;
      }

      int getReturnCode() const
      {
         return this->returnCode;
      }

      int getSize() const
      {
         return this->size;
      }

      void setCacheId(CacheId cid)
      {
         if (cid == CACHE_ID_NONE)
            return;
         this->cacheId = cid;
         addMsgHeaderCompatFeatureFlag(GETXATTRRESPMSG_COMPATFLAG_HAS_CACHEID);
      }
};

