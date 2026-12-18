#pragma once

#include <storage/DirInode.h>
#include <common/storage/StorageErrors.h>
#include <common/net/message/storage/attribs/RefreshEntryInfoMsg.h>
#include <common/net/message/storage/attribs/RefreshEntryInfoRespMsg.h>
#include <common/net/message/control/GenericResponseMsg.h>
#include <common/storage/CacheId.h>
#include <net/message/MirroredMessage.h>

// Update entry info, called by fsck or by fhgfs-ctl

class RefreshEntryInfoResponseState : public MirroredMessageResponseState
{
   public:
      explicit RefreshEntryInfoResponseState(Deserializer& des)
      {
         des % serdes::as<int32_t>(result);
      }

      explicit RefreshEntryInfoResponseState(FhgfsOpsErr result) : result(result) {}

      void sendResponse(NetMessage::ResponseContext& ctx) override
      {
         if (result == FhgfsOpsErr_COMMUNICATION)
         {
            ctx.sendResponse(
                  GenericResponseMsg(
                     GenericRespMsgCode_INDIRECTCOMMERR,
                     "Communication with storage targets failed"));
            return;
         }
         RefreshEntryInfoRespMsg resp(result);
         resp.setCacheId(inodeCacheId);
         ctx.sendResponse(resp);
      }

      bool changesObservableState() const override
      {
         return result == FhgfsOpsErr_SUCCESS;
      }

      FhgfsOpsErr getResult() const { return result; }
      void setInodeCacheId(CacheId cid) { this->inodeCacheId = cid; }

   protected:
      uint32_t serializerTag() const override { return NETMSGTYPE_RefreshEntryInfo; }

      void serializeContents(Serializer& ser) const override
      {
         ser % serdes::as<int32_t>(result);
      }

   private:
      FhgfsOpsErr result;
      CacheId inodeCacheId = CACHE_ID_NONE;
};

class RefreshEntryInfoMsgEx : public MirroredMessage<RefreshEntryInfoMsg,
   std::tuple<FileIDLock, FileIDLock>>
{
   public:
      typedef RefreshEntryInfoResponseState ResponseState;

      virtual bool processIncoming(ResponseContext& ctx) override;

      std::tuple<FileIDLock, FileIDLock> lock(EntryLockStore& store) override;

      bool isMirrored() override { return getEntryInfo()->getIsBuddyMirrored(); }

   private:
      std::unique_ptr<MirroredMessageResponseState> executeLocally(ResponseContext& ctx,
         bool isSecondary) override;
      FhgfsOpsErr refreshInfoRec();
      FhgfsOpsErr refreshInfoRoot();

      void forwardToSecondary(ResponseContext& ctx) override;

      FhgfsOpsErr processSecondaryResponse(NetMessage& resp) override
      {
         return (FhgfsOpsErr) static_cast<RefreshEntryInfoRespMsg&>(resp).getValue();
      }

      const char* mirrorLogContext() const override { return "RefreshEntryInfoMsgEx/forward"; }
};


