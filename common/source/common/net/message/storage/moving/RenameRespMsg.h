#pragma once

#include <common/net/message/NetMessage.h>
#include <common/storage/CacheObjectMetadata.h>
#include <common/storage/StatData.h>

// msg carries the post-op stat data and cache metadata of the source directory and of the target
// directory, if it is a different one on the same meta (client meta caching); a slot not filled has
// cacheId CACHE_ID_NONE
#define RENAMERESPMSG_COMPAT_HAS_POSTOPSTAT 1

class RenameRespMsg : public NetMessageSerdes<RenameRespMsg>
{
   public:
      RenameRespMsg(int result) : BaseType(NETMSGTYPE_RenameResp), value(result)
      {
         // a slot not filled is sent too
         statData.setAllFake();
         toDirStatData.setAllFake();
      }

      RenameRespMsg() : BaseType(NETMSGTYPE_RenameResp)
      {
      }

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx % obj->value;

         if (obj->isMsgHeaderCompatFeatureFlagSet(RENAMERESPMSG_COMPAT_HAS_POSTOPSTAT) )
         {
            ctx
               % obj->cacheMeta
               % obj->statData.serializeAs(StatDataFormat_NET)
               % obj->toDirCacheMeta
               % obj->toDirStatData.serializeAs(StatDataFormat_NET);
         }
      }

      int getValue() const { return value; }

      void addPostOpStat(const CacheObjectMetadata& cacheMeta, const StatData& statData)
      {
         this->cacheMeta = cacheMeta;
         this->statData = statData;
         addMsgHeaderCompatFeatureFlag(RENAMERESPMSG_COMPAT_HAS_POSTOPSTAT);
      }

      void addToDirPostOpStat(const CacheObjectMetadata& cacheMeta, const StatData& statData)
      {
         this->toDirCacheMeta = cacheMeta;
         this->toDirStatData = statData;
         addMsgHeaderCompatFeatureFlag(RENAMERESPMSG_COMPAT_HAS_POSTOPSTAT);
      }

   private:
      int32_t value = 0;
      CacheObjectMetadata cacheMeta;
      StatData statData;
      CacheObjectMetadata toDirCacheMeta;
      StatData toDirStatData;
};
