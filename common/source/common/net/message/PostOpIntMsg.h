#pragma once

#include "NetMessage.h"
#include <common/storage/CacheObjectMetadata.h>
#include <common/storage/StatData.h>

// msg carries the entry's post-op stat data and cache metadata (client meta caching)
#define POSTOPINTMSG_COMPAT_HAS_POSTOPSTAT 1

/**
 * SimpleIntMsg plus an entry's post-op stat data, for the response to a mutation.
 */
class PostOpIntMsg : public NetMessageSerdes<PostOpIntMsg>
{
   protected:
      PostOpIntMsg(unsigned short msgType, int value) : BaseType(msgType), value(value)
      {
      }

      PostOpIntMsg(unsigned short msgType) : BaseType(msgType)
      {
      }

   public:
      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx % obj->value;

         if (obj->isMsgHeaderCompatFeatureFlagSet(POSTOPINTMSG_COMPAT_HAS_POSTOPSTAT) )
         {
            ctx
               % obj->cacheMeta
               % obj->statData.serializeAs(StatDataFormat_NET);
         }
      }

   private:
      int32_t value = 0;
      CacheObjectMetadata cacheMeta;
      StatData statData;

   public:
      int getValue() const { return value; }

      void addPostOpStat(const CacheObjectMetadata& cacheMeta, const StatData& statData)
      {
         this->cacheMeta = cacheMeta;
         this->statData = statData;
         addMsgHeaderCompatFeatureFlag(POSTOPINTMSG_COMPAT_HAS_POSTOPSTAT);
      }
};
