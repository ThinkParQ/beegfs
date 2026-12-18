#pragma once

#include <common/net/message/NetMessage.h>
#include <common/nodes/NumNodeID.h>
#include <common/storage/Metadata.h>
#include <common/storage/CacheId.h>
#include <common/storage/StatData.h>
#include <common/Common.h>


#define STATRESPMSG_FLAG_HAS_PARENTINFO                  1 /* msg includes parentOwnerNodeID and
                                                              parentEntryID */

// Compat feature flag: response carries the CacheId minted for this
// subscribing RPC's inode watch.
// msg includes invalVersion, appended last. Omitted when the version is 0, since the client
// reads an absent version as 0 (unversioned) anyway.
#define STATRESPMSG_COMPATFLAG_HAS_CACHEID              0x01


class StatRespMsg : public NetMessageSerdes<StatRespMsg>
{
   public:
      StatRespMsg(int result, StatData statData) :
         BaseType(NETMSGTYPE_StatResp)
      {
         this->result = result;
         this->statData = statData;
      }

      /**
       * For deserialization only.
       */
      StatRespMsg() : BaseType(NETMSGTYPE_StatResp)
      {
      }

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx
            % obj->result
            % obj->statData.serializeAs(StatDataFormat_NET);

         if(obj->isMsgHeaderFeatureFlagSet(STATRESPMSG_FLAG_HAS_PARENTINFO) )
         {
            ctx
               % serdes::stringAlign4(obj->parentEntryID)
               % obj->parentNodeID;
         }

         if (obj->isMsgHeaderCompatFeatureFlagSet(STATRESPMSG_COMPATFLAG_HAS_CACHEID))
         {
            ctx % obj->cacheId;
            ctx % obj->invalVersion;
         }
      }

      virtual unsigned getSupportedHeaderFeatureFlagsMask() const
      {
         return STATRESPMSG_FLAG_HAS_PARENTINFO;
      }

   private:
      int32_t result;
      StatData statData;

      NumNodeID parentNodeID;
      std::string parentEntryID;

      CacheId cacheId = CACHE_ID_NONE;
      // InvalWatch version of the metadata in statData: the number of the most recent
      // change to this entry, or 0 if unknown.
      // Unrelated to StatData::metaVersion, which is for internal meta changes only (e.g. stripe pattern change)
      uint64_t invalVersion = 0;

   public:
      // getters & setters
      int getResult()
      {
         return result;
      }

      StatData* getStatData()
      {
         return &this->statData;
      }

      void addParentInfo(NumNodeID parentNodeID, std::string parentEntryID)
      {
         this->parentNodeID  = parentNodeID;
         this->parentEntryID = parentEntryID;

         addMsgHeaderFeatureFlag(STATRESPMSG_FLAG_HAS_PARENTINFO);
      }

      NumNodeID getParentNodeID()
      {
         return this->parentNodeID;
      }

      void setCacheId(CacheId cid)
      {
         if (cid == CACHE_ID_NONE)
            return;
         this->cacheId = cid;
         addMsgHeaderCompatFeatureFlag(STATRESPMSG_COMPATFLAG_HAS_CACHEID);
      }

      void addInvalVersion(uint64_t invalVersion)
      {
         this->invalVersion = invalVersion;
         addMsgHeaderCompatFeatureFlag(STATRESPMSG_COMPATFLAG_HAS_CACHEID);
      }
};

