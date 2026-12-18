#include <program/Program.h>
#include <common/net/message/storage/attribs/StatRespMsg.h>
#include <common/toolkit/MessagingTk.h>
#include <net/msghelpers/MsgHelperStat.h>
#include <components/InvalWatchClient.h>
#include "StatMsgEx.h"


bool StatMsgEx::processIncoming(ResponseContext& ctx)
{
   if (!getEntryInfo()->hasNonEscapingIDs() )
   {
      LOG(GENERAL, WARNING, "Rejecting message with unsafe entry info.",
            ("from", ctx.peerName()));
      return false;
   }

#ifdef BEEGFS_DEBUG
   const char* logContext = "StatMsgEx incoming";
#endif // BEEGFS_DEBUG

   LOG_DEBUG(logContext, 5, "ParentID: " + getEntryInfo()->getParentEntryID() +
      "; EntryID: " + getEntryInfo()->getEntryID() +
      "; EntryType: " + StringTk::intToStr(getEntryInfo()->getEntryType() ) +
      "; isBuddyMirrored: " + StringTk::intToStr(getEntryInfo()->getIsBuddyMirrored()));

   return BaseType::processIncoming(ctx);
}

FileIDLock StatMsgEx::lock(EntryLockStore& store)
{
   return {&store, getEntryInfo()->getEntryID(), false};
}

std::unique_ptr<MirroredMessageResponseState> StatMsgEx::executeLocally(ResponseContext& ctx,
   bool isSecondary)
{
   StatMsgResponseState resp;

   StatData statData;
   FhgfsOpsErr statRes;

   NumNodeID parentNodeID;
   std::string parentEntryID;

   EntryInfo* entryInfo = this->getEntryInfo();

   // Subscribe before reading the stat data below, and report the version as of that point.
   // Those two are made atomic by target->mutex inside add_target_watch(), not by *shared* FileIDLock from this message
   // so a concurrent stat of the same entry can invalidate via refreshDynAttribs().
   uint64_t invalVersion = 0;
   CacheId inodeCid = mint_inode_cacheid_for_connected_watcher(ctx, entryInfo, &invalVersion);

   if (entryInfo->getParentEntryID().empty() || (entryInfo->getEntryID() == META_ROOTDIR_ID_STR) )
   { // special case: stat for root directory
      statRes = statRoot(statData);
   }
   else
   {
      statRes = MsgHelperStat::stat(entryInfo, true, getMsgHeaderUserID(), statData, &parentNodeID,
         &parentEntryID);
   }

   LOG_DBG(GENERAL, DEBUG, "", statRes);

   if (statRes != FhgfsOpsErr_SUCCESS)
      statData.setAllFake();
   resp.setStatResult(statRes);
   resp.setStatData(statData);
   resp.setInodeCacheId(inodeCid);
   resp.setInvalVersion(invalVersion);

   if (isMsgHeaderFeatureFlagSet(STATMSG_FLAG_GET_PARENTINFO) && parentNodeID)
      resp.setParentInfo(parentNodeID, parentEntryID);

   updateNodeOp(ctx, MetaOpCounter_STAT);

   return std::make_unique<ResponseState>(std::move(resp));
}

FhgfsOpsErr StatMsgEx::statRoot(StatData& outStatData)
{
   App* app = Program::getApp();
   Node& localNode = app->getLocalNode();
   DirInode* rootDir = app->getRootDir();
   NumNodeID expectedOwnerID;

   // if root is buddy mirrored compare ownership to buddy group id, otherwise to node id itself
   if ( rootDir->getIsBuddyMirrored() )
      expectedOwnerID =
         NumNodeID(app->getMetaBuddyGroupMapper()->getBuddyGroupID(localNode.getNumID().val() ) );
   else
      expectedOwnerID = localNode.getNumID();

   if(expectedOwnerID != rootDir->getOwnerNodeID() )
   {
      return FhgfsOpsErr_NOTOWNER;
   }

   rootDir->getStatData(outStatData);


   return FhgfsOpsErr_SUCCESS;
}

