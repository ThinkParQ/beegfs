#pragma once

#include <common/net/message/NetMessage.h>
#include <common/storage/CacheObjectMetadata.h>
#include <common/storage/EntryInfo.h>
#include <common/storage/StatData.h>

// msg carries the parent directory's post-op stat data and cache metadata (client meta caching)
#define MKFILERESPMSG_COMPAT_HAS_POSTOPSTAT  1

class MkFileRespMsg : public NetMessageSerdes<MkFileRespMsg>
{
   public:

      /**
       * @param entryInfo just a reference, so do not free it as long as you use this object!
       */
      MkFileRespMsg(int result, EntryInfo* entryInfo) :
         BaseType(NETMSGTYPE_MkFileResp)
      {
         this->result = result;
         this->entryInfoPtr = entryInfo;
      }

      MkFileRespMsg() : BaseType(NETMSGTYPE_MkFileResp)
      {
      }

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx
            % obj->result
            % serdes::backedPtr(obj->entryInfoPtr, obj->entryInfo);

         if (obj->isMsgHeaderCompatFeatureFlagSet(MKFILERESPMSG_COMPAT_HAS_POSTOPSTAT) )
         {
            ctx
               % obj->cacheMeta
               % obj->statData.serializeAs(StatDataFormat_NET);
         }
      }

   private:
      int32_t result;

      // for serialization
      EntryInfo* entryInfoPtr;

      // for deserialization
      EntryInfo entryInfo;

      CacheObjectMetadata cacheMeta;
      StatData statData;

   public:

      // inliners

      void addPostOpStat(const CacheObjectMetadata& cacheMeta, const StatData& statData)
      {
         this->cacheMeta = cacheMeta;
         this->statData = statData;
         addMsgHeaderCompatFeatureFlag(MKFILERESPMSG_COMPAT_HAS_POSTOPSTAT);
      }

      // getters & setters
      int getResult()
      {
         return result;
      }

      EntryInfo* getEntryInfo(void)
      {
         return &this->entryInfo;
      }

};

