#pragma once

#include <common/app/log/LogContext.h>
#include <common/net/message/NetMessage.h>
#include <common/storage/CacheId.h>
#include <common/Common.h>

// Compat feature flag: response carries the CacheId minted for this
// subscribing RPC's inode watch.
#define LISTXATTRRESPMSG_COMPATFLAG_HAS_CACHEID   0x01

class ListXAttrRespMsg : public NetMessageSerdes<ListXAttrRespMsg>
{
   public:
      ListXAttrRespMsg(const StringVector& value, int size, int returnCode)
         : BaseType(NETMSGTYPE_ListXAttrResp),
           value(value), size(size), returnCode(returnCode)
      {
      }

      /**
       * For deserialization only.
       */
      ListXAttrRespMsg() : BaseType(NETMSGTYPE_ListXAttrResp) {}

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx
            % obj->value
            % obj->size
            % obj->returnCode;

         if (obj->isMsgHeaderCompatFeatureFlagSet(LISTXATTRRESPMSG_COMPATFLAG_HAS_CACHEID))
         {
            ctx % obj->cacheId;
         }
      }

   private:
      StringVector value;
      int32_t size;
      int32_t returnCode;
      CacheId cacheId = CACHE_ID_NONE;


   public:
      // getters & setters
      const StringVector& getValue() const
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
         addMsgHeaderCompatFeatureFlag(LISTXATTRRESPMSG_COMPATFLAG_HAS_CACHEID);
      }
};

