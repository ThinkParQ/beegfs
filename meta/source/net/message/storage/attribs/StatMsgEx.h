#pragma once

#include <storage/DirInode.h>
#include <common/storage/StorageErrors.h>
#include <common/net/message/storage/attribs/StatMsg.h>
#include <common/net/message/storage/attribs/StatRespMsg.h>
#include <common/storage/CacheId.h>
#include <net/message/MirroredMessage.h>

// The "getattr" operation for linux-kernel filesystems

class StatMsgResponseState : public MirroredMessageResponseState
{
   public:
      StatMsgResponseState() : result(FhgfsOpsErr_INTERNAL), hasParentInfo(false) {}

      explicit StatMsgResponseState(Deserializer& des)
      {
         serialize(this, des);
      }

      StatMsgResponseState(StatMsgResponseState&& other) :
         result(other.result),
         statData(other.statData),
         parentNodeID(other.parentNodeID),
         parentEntryID(other.parentEntryID),
         hasParentInfo(other.hasParentInfo),
         inodeCacheId(other.inodeCacheId),
         invalVersion(other.invalVersion)
      {}

      void sendResponse(NetMessage::ResponseContext& ctx) override
      {
         StatRespMsg resp(result, statData);

         if (this->hasParentInfo)
         {
            resp.addParentInfo(parentNodeID, parentEntryID);
         }

         resp.setCacheId(inodeCacheId);

         // Omitted when 0; the client treats an absent version as 0 (unversioned) anyway.
         if (this->invalVersion)
         {
            resp.addInvalVersion(invalVersion);
         }

         ctx.sendResponse(resp);
      }

      // StatMsgEx is converted to mirrored message to leverage locking part of
      // mirrored messages to prevent races with unlink, open etc.
      //
      // Always return false from changesObservableState() to prohibit forwarding
      // to secondary. See MirroredMessage::finishOperation() for more details.
      bool changesObservableState() const override
      {
         return false;
      }

      void setParentInfo(NumNodeID nodeID, const std::string& parentEntryID)
      {
         this->hasParentInfo = true;
         this->parentNodeID = nodeID;
         this->parentEntryID = parentEntryID;
      }

      void setStatData(const StatData& statData)
      {
         this->statData = statData;
      }

      void setStatResult(FhgfsOpsErr statRes) { this->result = statRes; }

      void setInodeCacheId(CacheId cid) { this->inodeCacheId = cid; }
      void setInvalVersion(uint64_t invalVersion) { this->invalVersion = invalVersion; }

   protected:
      uint32_t serializerTag() const override { return NETMSGTYPE_Stat; }

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx
            % obj->result
            % obj->statData.serializeAs(StatDataFormat_NET);

         if (obj->hasParentInfo)
         {
            ctx
               % serdes::stringAlign4(obj->parentEntryID)
               % obj->parentNodeID;
         }
      }

      void serializeContents(Serializer& ser) const override
      {
         serialize(this, ser);
      }

   private:
      FhgfsOpsErr result;
      StatData statData;
      NumNodeID parentNodeID;
      std::string parentEntryID;
      bool hasParentInfo;
      CacheId inodeCacheId = CACHE_ID_NONE;
      // Not serialized if zero (invalid) or if on secondary
      uint64_t invalVersion = 0;
};

class StatMsgEx: public MirroredMessage<StatMsg, FileIDLock>
{
   public:
      typedef StatMsgResponseState ResponseState;

      virtual bool processIncoming(ResponseContext& ctx) override;

      FileIDLock lock(EntryLockStore& store) override;

      bool isMirrored() override
      {
         return getEntryInfo()->getIsBuddyMirrored();
      }

   private:
      std::unique_ptr<MirroredMessageResponseState> executeLocally(ResponseContext& ctx,
         bool isSecondary) override;

      void forwardToSecondary(ResponseContext& ctx) override {}

      FhgfsOpsErr processSecondaryResponse(NetMessage& resp) override
      {
         return FhgfsOpsErr_SUCCESS;
      }

      const char* mirrorLogContext() const override { return "StatMsgEx/forward"; }

      FhgfsOpsErr statRoot(StatData& outStatData);
};

