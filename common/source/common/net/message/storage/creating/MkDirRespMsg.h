#pragma once

#include <common/net/message/NetMessage.h>
#include <common/storage/CacheObjectMetadata.h>
#include <common/storage/EntryInfo.h>
#include <common/storage/StatData.h>

// msg carries the parent directory's post-op stat data and cache metadata (client meta caching)
#define MKDIRRESPMSG_COMPAT_HAS_POSTOPSTAT  1

class MkDirRespMsg : public NetMessageSerdes<MkDirRespMsg>
{
   public:

      /**
       * @param ownerNodeID just a reference, so do not free it as long as you use this object!
       * @param entryID just a reference, so do not free it as long as you use this object!
       */
      MkDirRespMsg(int result, EntryInfo* entryInfo) :
         BaseType(NETMSGTYPE_MkDirResp)
      {
         this->result       = result;
         this->entryInfoPtr = entryInfo;
      }

      MkDirRespMsg() : BaseType(NETMSGTYPE_MkDirResp)
      {
      }

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx
            % obj->result
            % serdes::backedPtr(obj->entryInfoPtr, obj->entryInfo);

         if (obj->isMsgHeaderCompatFeatureFlagSet(MKDIRRESPMSG_COMPAT_HAS_POSTOPSTAT) )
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
         addMsgHeaderCompatFeatureFlag(MKDIRRESPMSG_COMPAT_HAS_POSTOPSTAT);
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

