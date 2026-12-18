#pragma once

#include <common/net/message/NetMessage.h>
#include <common/storage/CacheId.h>

// Compat feature flag: response carries the CacheId minted for this
// subscribing RPC's inode watch.
#define REFRESHENTRYINFORESPMSG_COMPATFLAG_HAS_CACHEID   0x01

class RefreshEntryInfoRespMsg : public NetMessageSerdes<RefreshEntryInfoRespMsg>
{
   public:
      RefreshEntryInfoRespMsg(int result) : BaseType(NETMSGTYPE_RefreshEntryInfoResp)
      {
         this->value = result;
      }

      RefreshEntryInfoRespMsg() : BaseType(NETMSGTYPE_RefreshEntryInfoResp)
      {
      }

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx % obj->value;

         if (obj->isMsgHeaderCompatFeatureFlagSet(REFRESHENTRYINFORESPMSG_COMPATFLAG_HAS_CACHEID))
         {
            ctx % obj->cacheId;
         }
      }

      int getValue() const { return value; }

      void setCacheId(CacheId cid)
      {
         if (cid == CACHE_ID_NONE)
            return;
         this->cacheId = cid;
         addMsgHeaderCompatFeatureFlag(REFRESHENTRYINFORESPMSG_COMPATFLAG_HAS_CACHEID);
      }

   private:
      int32_t value;
      CacheId cacheId = CACHE_ID_NONE;
};

