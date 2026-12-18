#include <common/net/message/control/GenericResponseMsg.h>
#include <cstdint>
#include <common/storage/Path.h>
#include <program/Program.h>
#include <common/net/message/storage/creating/MkFileMsg.h>
#include <common/net/message/storage/creating/MkFileRespMsg.h>
#include <common/net/message/storage/attribs/StatMsg.h>
#include <common/net/message/storage/attribs/StatRespMsg.h>
#include <common/net/message/storage/lookup/LookupIntentRespMsg.h>
#include <common/storage/striping/Raid0Pattern.h>
#include <common/toolkit/SessionTk.h>
#include <components/FileEventLogger.h>
#include <net/msghelpers/MsgHelperMkFile.h>
#include <net/msghelpers/MsgHelperOpen.h>
#include <net/msghelpers/MsgHelperStat.h>
#include <session/EntryLock.h>
#include <session/SessionStore.h>
#include <components/InvalWatchClient.h>
#include <storage/DentryStoreData.h>
#include <common/storage/StoragePool.h>
#include "LookupIntentMsgEx.h"


std::tuple<FileIDLock, ParentNameLock, FileIDLock> LookupIntentMsgEx::lock(EntryLockStore& store)
{
   ParentNameLock dentryLock;
   FileIDLock entryIDLockForDir;
   FileIDLock entryIDLockForFile;
   enum DirEntryType entryType = getEntryInfo()->getEntryType();

   if (getIntentFlags() & LOOKUPINTENTMSG_FLAG_CREATE)
   {
      entryIDLockForDir = {&store, getParentInfo()->getEntryID(), true};
      dentryLock = {&store, getParentInfo()->getEntryID(), getEntryName()};
      entryIDLockForFile = {&store, entryID, true};
   }
   else
   {
      //XXX Note: If you are addding new flag for lookupintent, make sure to
      //check if shared lock for parent dir and file is sufficient.
      //Otherwise add another else if condition.
      // For other lookup flag, we don't have entryID yet. So rather than
      // taking lock on the emptry EntryID(which can serialize lookup on all
      // files even if from different parent directory), lookup the entryID
      // while holding parent lock. And take the lock on the actual entryID.
      entryIDLockForDir = {&store, getParentInfo()->getEntryID(), false};

      seqBeforeRead = inval_current_seq();
      lookupRes = lookup(getParentInfo()->getEntryID(), getEntryName(), isMirrored(),
            &diskEntryInfo, &inodeData, inodeDataOutdated);
      if (lookupRes == FhgfsOpsErr_SUCCESS)
      {
         entryID = diskEntryInfo.getEntryID();
         entryType = diskEntryInfo.getEntryType();
      }

      // for revalidate entryInfo is valid, so use the info from it
      if (entryID.empty() && (getIntentFlags() & LOOKUPINTENTMSG_FLAG_REVALIDATE))
      {
         entryID =  getEntryInfo()->getEntryID();
         entryType =  getEntryInfo()->getEntryType();
      }

      if (getIntentFlags() & LOOKUPINTENTMSG_FLAG_OPEN)
      {
         entryIDLockForFile = {&store, entryID, true};
      }
      else
      {
         if (DirEntryType_ISDIR(entryType) &&
               (entryID < getParentInfo()->getEntryID()))
         {
            // Release parent lock because child lock needs to be taken first.
            entryIDLockForDir = {};

            // Take the lock in reverse order
            entryIDLockForFile = {&store, entryID, false};
            entryIDLockForDir = {&store, getParentInfo()->getEntryID(), false};
         }
         else
         {
            entryIDLockForFile = {&store, entryID, false};
         }
      }
   }

   return std::make_tuple(std::move(entryIDLockForDir), std::move(dentryLock),
                          std::move(entryIDLockForFile));
}

bool LookupIntentMsgEx::processIncoming(ResponseContext& ctx)
{
   if (!getParentInfo()->hasNonEscapingIDs()
         || !getEntryInfo()->hasNonEscapingIDs()
         || (!getNewEntryID().empty() && !Path::isValidPathComponent(getNewEntryID() ) ) )
   {
      LOG(GENERAL, WARNING, "Rejecting message with unsafe entry info.",
            ("from", ctx.peerName()));
      return false;
   }

   App* app = Program::getApp();

   const std::string& parentEntryID = getParentInfo()->getEntryID();
   const std::string& entryName = getEntryName();

   inodeDataOutdated = false; // true if the file/inode is currently open (referenced)

   lookupRes = FhgfsOpsErr_INTERNAL;

   LOG_DBG(GENERAL, DEBUG, "", parentEntryID, entryName, getParentInfo()->getIsBuddyMirrored());

   // sanity checks
   if (unlikely(parentEntryID.empty() || entryName.empty()))
   {
      LOG(GENERAL, WARNING, "Sanity check failed", parentEntryID, entryName);

      ctx.sendResponse(LookupIntentRespMsg(FhgfsOpsErr_INTERNAL));
      return true;
   }

   if (getIntentFlags() & LOOKUPINTENTMSG_FLAG_CREATE)
      entryID = StorageTk::generateFileID(app->getLocalNode().getNumID());

   return BaseType::processIncoming(ctx);
}

std::unique_ptr<MirroredMessageResponseState> LookupIntentMsgEx::executeLocally(
   ResponseContext& ctx, bool isSecondary)
{
   LookupIntentResponseState response;

   int createFlag = getIntentFlags() & LOOKUPINTENTMSG_FLAG_CREATE;
   FhgfsOpsErr createRes = FhgfsOpsErr_INTERNAL;

   // Note: Actually we should first do a lookup. However, a successful create also implies a
   // failed Lookup, so we can take a shortcut.

   // lookup-create
   if (createFlag)
   {
      LOG_DBG(GENERAL, SPAM, "Create");

      createRes = create(getParentInfo(), getEntryName(), &diskEntryInfo, &inodeData, isSecondary);
      seqBeforeRead = inval_current_seq();
      switch (createRes)
      {
         case FhgfsOpsErr_SUCCESS:
            // Successful Create, which implies Lookup-before-create would have been failed.
            response.setLookupResult(FhgfsOpsErr_PATHNOTEXISTS);
            response.setEntryInfo(diskEntryInfo);
            response.addResponseCreate(createRes);
            break;

         case FhgfsOpsErr_EXISTS:
            // NOTE: we need to do a Lookup to get required lookup data
            if (getIntentFlags() & LOOKUPINTENTMSG_FLAG_CREATEEXCLUSIVE)
               response.addResponseCreate(FhgfsOpsErr_EXISTS);
            else
               response.addResponseCreate(FhgfsOpsErr_SUCCESS);
            break;
         case FhgfsOpsErr_DQUOT:
            response.addResponseCreate(FhgfsOpsErr_DQUOT);
            break;

         default:
            response.addResponseCreate(FhgfsOpsErr_INTERNAL);
      }

      // the parent's post-op attributes so the client doesn't refetch it
      if (createRes == FhgfsOpsErr_SUCCESS && !isSecondary
            && isMsgHeaderCompatFeatureFlagSet(LOOKUPINTENTMSG_COMPATFLAG_PARENTPOSTOPSTAT) )
      {
         CacheObjectMetadata parentCacheMeta;
         StatData parentStatData;

         if (MsgHelperStat::postOpStat(ctx, getParentInfo(), getMsgHeaderUserID(), parentCacheMeta,
               parentStatData) )
            response.setParentPostOpStat(parentCacheMeta, parentStatData);
      }

      // note: don't quit here on error because caller might still have requested stat info
   }

   // lookup
   if ((!createFlag) || (createRes == FhgfsOpsErr_EXISTS) )
   {
      LOG_DBG(GENERAL, SPAM, "Lookup");

      // Lookup will happen for secondary node or create failed or lookup
      // failed earlier.
      if (isSecondary || (createRes == FhgfsOpsErr_EXISTS) ||
          lookupRes != FhgfsOpsErr_SUCCESS)
      {
         // lock is not taken on secondary, so we need to perform lookup()
         // for secondary here.
          seqBeforeRead = inval_current_seq();
          lookupRes = lookup(getParentInfo()->getEntryID(), getEntryName(), isMirrored(),
                 &diskEntryInfo, &inodeData, inodeDataOutdated);

      }
      // Lookup was already done in lock() function after taking lock on parent.
      response.setLookupResult(lookupRes);
      response.setEntryInfo(diskEntryInfo);

      if (unlikely(lookupRes != FhgfsOpsErr_SUCCESS && createFlag))
      {
         // so createFlag is set, so createRes is either Success or Exists, but now lookup fails
         // create/unlink race?

         StatData statData;
         statData.setAllFake(); // set arbitrary stat values (receiver won't use the values)

         response.addResponseStat(lookupRes, statData);

         // Use actual createRes to prevent incorrect forwarding to secondary
         // See LookupIntentMsgEx::changesObservableState() for more details
         response.addResponseCreate(createRes);

         return std::make_unique<ResponseState>(std::move(response));
      }

      if (!createFlag && lookupRes == FhgfsOpsErr_PATHNOTEXISTS)
      {
         uint64_t dentryInvalVersion = 0;
         CacheId dentryCid = mint_dentry_cacheid_for_connected_watcher(
            ctx, getParentInfo()->getEntryID(), getEntryName(), &dentryInvalVersion);
         if (dentryInvalVersion <= seqBeforeRead) // see the stat intent below
         {
            response.setDentryCacheId(dentryCid);
            response.setDentryInvalVersion(dentryInvalVersion);
         }
      }
   }

   // lookup-revalidate
   if (getIntentFlags() & LOOKUPINTENTMSG_FLAG_REVALIDATE)
   {
      LOG_DBG(GENERAL, SPAM, "Revalidate");
      auto revalidateRes = revalidate(&diskEntryInfo, inodeData.getMetaVersion());
      response.addResponseRevalidate(revalidateRes);

      if (revalidateRes != FhgfsOpsErr_SUCCESS)
         return std::make_unique<ResponseState>(std::move(response));
   }

   // lookup-stat
   // note: we do stat before open to avoid the dyn attribs refresh if the file is not opened by
   // someone else currently.
   if ((getIntentFlags() & LOOKUPINTENTMSG_FLAG_STAT) &&
        (lookupRes == FhgfsOpsErr_SUCCESS || createRes == FhgfsOpsErr_SUCCESS))
   {
      LOG_DBG(GENERAL, SPAM, "Stat");

      // check if lookup and create failed (we don't have an entryID to stat then)
      if (diskEntryInfo.getEntryID().empty())
         return std::make_unique<ResponseState>(std::move(response));

      // Only mint cacheID when this meta actually owns the inode.
      uint64_t inodeInvalVersion = 0;
      CacheId inodeCid = CACHE_ID_NONE;
      // check for commContext to see if client has meta caching feature enabled
      // feature gate here to prevent unnecessary taking of locks
      if (ctx.getSocket()->commContext)
      {
         App* app = Program::getApp();
         NumNodeID ownerNodeID = diskEntryInfo.getOwnerNodeID();
         bool isLocalInode = ((!diskEntryInfo.getIsBuddyMirrored()
               && ownerNodeID == app->getLocalNode().getNumID())
            || (diskEntryInfo.getIsBuddyMirrored()
               && ownerNodeID.val() == app->getMetaBuddyGroupMapper()->getLocalGroupID()));
         if (isLocalInode)
            inodeCid = mint_inode_cacheid_for_connected_watcher(ctx, &diskEntryInfo, &inodeInvalVersion);
      }
      response.setInodeCacheId(inodeCid);
      response.setInodeInvalVersion(inodeInvalVersion);

      // seqBeforeRead and the fast path's inode data were read in lookup(), before the mint. 
      // we now check if there has been a change between data read and mint 
      // if target's version is at most seqBeforeRead from before read means there has been no change since
      // if there has been a change, stat data again below
      uint64_t dentryInvalVersion = 0;
      CacheId dentryCid = mint_dentry_cacheid_for_connected_watcher(
         ctx, getParentInfo()->getEntryID(), getEntryName(), &dentryInvalVersion);
      if (dentryInvalVersion <= seqBeforeRead)
      {
         response.setDentryCacheId(dentryCid);
         response.setDentryInvalVersion(dentryInvalVersion);
      }

      if ((diskEntryInfo.getFeatureFlags() & ENTRYINFO_FEATURE_INLINED) && !inodeDataOutdated
            && inodeInvalVersion <= seqBeforeRead)
      {
         // For inlined inodes with up-to-date inode data, use stat data fetched during lookup()
         response.addResponseStat(FhgfsOpsErr_SUCCESS, *inodeData.getInodeStatData());
      }
      else
      {  // read stat data separately, after the mint: never older than the version sent
         StatData statData;
         FhgfsOpsErr statRes = stat(&diskEntryInfo, true, statData);

         response.addResponseStat(statRes, statData);

         if (statRes != FhgfsOpsErr_SUCCESS)
            return std::make_unique<ResponseState>(std::move(response));
      }
   }

   // lookup-open
   if(getIntentFlags() & LOOKUPINTENTMSG_FLAG_OPEN)
   {
      LOG_DBG(GENERAL, SPAM, "Open");

      std::string fileHandleID;
      PathInfo pathInfo;
      Raid0Pattern dummyPattern(1, UInt16Vector() );

      // don't open if create failed
      if ((createRes != FhgfsOpsErr_SUCCESS) && (getIntentFlags() & LOOKUPINTENTMSG_FLAG_CREATE))
         return std::make_unique<ResponseState>(std::move(response));

      // if it's not a regular file, we don't open that
      if (!DirEntryType_ISREGULARFILE(diskEntryInfo.getEntryType()))
         return std::make_unique<ResponseState>(std::move(response));

      // check if lookup and/or create failed (we don't have an entryID to open then)
      if (diskEntryInfo.getEntryID().empty())
         return std::make_unique<ResponseState>(std::move(response));

      StripePattern* pattern = NULL;

      FhgfsOpsErr openRes = open(&diskEntryInfo, &fileHandleID, &pattern, &pathInfo, isSecondary);

      if(openRes != FhgfsOpsErr_SUCCESS)
      { // open failed => use dummy pattern for response
         response.addResponseOpen(openRes, std::move(fileHandleID),
               std::unique_ptr<StripePattern>(dummyPattern.clone()), pathInfo);

         return std::make_unique<ResponseState>(std::move(response));
      }

      response.addResponseOpen(openRes, std::move(fileHandleID),
            std::unique_ptr<StripePattern>(pattern->clone()), pathInfo);
   }

   updateNodeOp(ctx, getOpCounterType());

   return std::make_unique<ResponseState>(std::move(response));
}

FhgfsOpsErr LookupIntentMsgEx::lookup(const std::string& parentEntryID,
   const std::string& entryName, bool isBuddyMirrored, EntryInfo* outEntryInfo,
   FileInodeStoreData* outInodeStoreData, bool& outInodeDataOutdated)
{
   MetaStore* metaStore = Program::getApp()->getMetaStore();

   DirInode* parentDir = metaStore->referenceDir(parentEntryID, isBuddyMirrored, false);
   if (unlikely(!parentDir))
   { // out of memory
      return FhgfsOpsErr_INTERNAL;
   }

   auto [lookupRes1, isFileOpen] = metaStore->getEntryData(parentDir, entryName, outEntryInfo,
      outInodeStoreData);

   if (lookupRes1 == FhgfsOpsErr_DYNAMICATTRIBSOUTDATED)
   {
      lookupRes1 = FhgfsOpsErr_SUCCESS;
      outInodeDataOutdated = isFileOpen;

      // Fast path: if the inode is inlined, we already have the stat data
      if (outEntryInfo->getIsInlined())
      {
         metaStore->releaseDir(parentEntryID);
         return lookupRes1;
      }

      // Slow path: non-inlined inodes with create or revalidate flag
      int intentFlags = getIntentFlags();

      // For non-inlined inodes with CREATE or REVALIDATE flags, we need additional processing:
      // - CREATE: Use a different overload of getEntryData() to correctly retrieve the inode
      //   disk data and prevent potential crashes due to race conditions between lookup
      //   operation and hardlink creation.
      // - REVALIDATE: Fetch metadata version either locally or via remote stat.
      if (intentFlags & LOOKUPINTENTMSG_FLAG_CREATE)
      {
         FhgfsOpsErr getRes = metaStore->getEntryData(outEntryInfo, outInodeStoreData);
         if (getRes != FhgfsOpsErr_SUCCESS)
            lookupRes1 = getRes;

         // Check for NULL stripe pattern after getEntryData()
         // This can happen when due to races, dangling dentry is left without
         // a valid inode associated with it. In such cases, stripe pattern will be
         // nullptr in outInodeStoreData and since we set FhgfsOpsErr_SUCCESS instead
         // of FhgfsOpsErr_EXISTS during create() call - so as per result from changesObservableState()
         // it will try to forward call to secondary and thats where crash happen while trying to
         // serialize stripePattern (which is null). Check for nullptr and set correct lookup result.
         if (!outInodeStoreData->getStripePattern())
         {
            LOG_DBG(GENERAL, WARNING, "Inode with NULL stripe pattern (likely dangling dentry).",
                    ("entryID", outEntryInfo->getEntryID()), ("parentEntryID", parentEntryID),
                    ("entryName", entryName));
            lookupRes1 = FhgfsOpsErr_PATHNOTEXISTS;
         }
      }
      else if (intentFlags & LOOKUPINTENTMSG_FLAG_REVALIDATE)
      {
         App* app = Program::getApp();
         NumNodeID ownerNodeID = outEntryInfo->getOwnerNodeID();
         bool isLocalInode = ((!isMirrored() && ownerNodeID == app->getLocalNode().getNumID()) ||
            (isMirrored() && ownerNodeID.val() == app->getMetaBuddyGroupMapper()->getLocalGroupID()));

         if (isLocalInode)
         {
            //inode is non-inlined, revalidate Flag is set and data is on this node
            FhgfsOpsErr getRes = metaStore->getEntryData(outEntryInfo, outInodeStoreData);
            if (getRes != FhgfsOpsErr_SUCCESS)
               lookupRes1 = getRes;
         }
         else
         {
            const char* logContext = "Direct stat for revalidate in non-inlined inode case";
            // inode is non-inlined, revalidate Flag is set and data is not on this node, so we do a direct stat to get metaVersion
            StatMsg statMsg(outEntryInfo);
            RequestResponseArgs rrArgs(NULL, &statMsg, NETMSGTYPE_StatResp);
            RequestResponseNode rrNode(ownerNodeID, app->getMetaNodes());
            rrNode.setTargetStates(app->getMetaStateStore());


            if (outEntryInfo->getIsBuddyMirrored())
               rrNode.setMirrorInfo(app->getMetaBuddyGroupMapper(), false);
            FhgfsOpsErr resp = MessagingTk::requestResponseNode(&rrNode, &rrArgs);
            if (unlikely(resp != FhgfsOpsErr_SUCCESS))
            {
               LogContext(logContext).logErr("Communication with metadata server failed. "
                  "nodeID: " + ownerNodeID.str());
               lookupRes1 = resp;
               metaStore->releaseDir(parentEntryID);
               return lookupRes1;
            }

            // response received
            const auto statRespMsg = (StatRespMsg*) rrArgs.outRespMsg.get();
            FhgfsOpsErr statRes = (FhgfsOpsErr) statRespMsg->getResult();
            if (statRes != FhgfsOpsErr_SUCCESS)
            {
               LogContext(logContext).logErr("Stat Failed!. nodeID: " + ownerNodeID.str()
                  + "; entryID: " + outEntryInfo->getEntryID());
               lookupRes1 = statRes;
               metaStore->releaseDir(parentEntryID);
               return lookupRes1;
            }
            StatData* statData = statRespMsg->getStatData();
            outInodeStoreData->setMetaVersion(statData->getMetaVersion());
         }
      }
   }
   metaStore->releaseDir(parentEntryID);
   return lookupRes1;
}

/**
 * compare entryInfo on disk with EntryInfo send by the client
 * @return FhgfsOpsErr_SUCCESS if revalidation successful, FhgfsOpsErr_PATHNOTEXISTS otherwise, FhgfsOpsErr_METAVERSIONMISMATCH in case of version change.
 */
FhgfsOpsErr LookupIntentMsgEx::revalidate(EntryInfo* diskEntryInfo, uint32_t metaVersion)
   {
   EntryInfo* clientEntryInfo = this->getEntryInfo();
   uint32_t clientMetaVersion = this->getMetaVersion();


   if ( (diskEntryInfo->getEntryID()     == clientEntryInfo->getEntryID() ) &&
        (diskEntryInfo->getOwnerNodeID() == clientEntryInfo->getOwnerNodeID() ) )
      {
      if (clientMetaVersion != metaVersion)
         return FhgfsOpsErr_METAVERSIONMISMATCH;

      return FhgfsOpsErr_SUCCESS;
      }

   return FhgfsOpsErr_PATHNOTEXISTS;
}

FhgfsOpsErr LookupIntentMsgEx::create(EntryInfo* parentInfo, const std::string& entryName,
   EntryInfo *outEntryInfo, FileInodeStoreData* outInodeData, bool isSecondary)
{
   MkFileDetails mkDetails(entryName, getUserID(), getGroupID(), getMode(), getUmask(),
         TimeAbs().getTimeval()->tv_sec);
   StripePattern* pattern = nullptr;
   std::unique_ptr<RemoteStorageTarget> rstInfo;
   FhgfsOpsErr res;

   DirInode* dir = Program::getApp()->getMetaStore()->referenceDir(
         parentInfo->getEntryID(), parentInfo->getIsBuddyMirrored(), true);
   if (!dir)
      return FhgfsOpsErr_PATHNOTEXISTS;

   // create new RST object and set remote storage target info from parentDir if available
   if (dir->getIsRstAvailable())
   {
      rstInfo = std::make_unique<RemoteStorageTarget>();
      rstInfo->set(dir->getRemoteStorageTargetInfo());
   }

   if (isSecondary)
   {
      mkDetails.setNewEntryID(getNewEntryID().c_str());
      mkDetails.createTime = fileTimestamps.creationTimeSecs;
      pattern = getNewStripePattern()->clone();
   }
   else
   {
      if (!entryID.empty())
         mkDetails.setNewEntryID(entryID.c_str());

      pattern = dir->createFileStripePattern(&getPreferredTargets(), 0, 0, StoragePoolId(0));
   }

   if (!pattern)
   {
      LogContext("Lookup Create").logErr(
         "StripePattern is NULL. Can't proceed. Filename: " + getEntryName() + 
         " (hint: verify the storage pool assigned to the parent directory contains targets or buddy groups depending on the stripe pattern type)");

      res = FhgfsOpsErr_INTERNAL;
      goto releasedir_and_return;
   }

   if (isMsgHeaderFeatureFlagSet(LOOKUPINTENTMSG_FLAG_USE_QUOTA) &&
         Program::getApp()->getConfig()->getQuotaEnableEnforcement())
   {
      const char* logContext = "Quota Enforcement for create";
      StoragePoolPtr storagePool =
         Program::getApp()->getStoragePoolStore()->getPool(pattern->getStoragePoolId());

      if (!storagePool)
      {
         LOG(QUOTA, WARNING, "Requested storage pool doesn't exist on metadata server.",
                      ("StoragePoolId", pattern->getStoragePoolId()));

         res = FhgfsOpsErr_UNKNOWNPOOL;
         goto releasedir_and_return;
      }

      UInt16Set targetIds = storagePool->getTargets();
      for (auto targetId : targetIds)
      {
         ExceededQuotaStorePtr exceededQuotaStore = Program::getApp()->getExceededQuotaStores()->get(targetId);
         if (exceededQuotaStore && exceededQuotaStore->someQuotaExceeded())
         {
            QuotaExceededErrorType quotaExceeded = exceededQuotaStore->isQuotaExceeded(mkDetails.userID, mkDetails.groupID);
            if (quotaExceeded != QuotaExceededErrorType_NOT_EXCEEDED)
            {
               LogContext(logContext).log(Log_NOTICE,
                  QuotaData::QuotaExceededErrorTypeToString(quotaExceeded) + " "
                  "UID: " + StringTk::uintToStr(mkDetails.userID) + "; "
                  "GID: " + StringTk::uintToStr(mkDetails.groupID));
               res = FhgfsOpsErr_DQUOT;
               goto releasedir_and_return;
            }
         }
      }
   }

   res = MsgHelperMkFile::mkFile(*dir, &mkDetails, &getPreferredTargets(), 0, 0,
      pattern, rstInfo.get(), outEntryInfo, outInodeData);

   // before executeLocally() samples seqBeforeRead, so the creator's reply keeps its dentry CacheId
   if (!isSecondary && res == FhgfsOpsErr_SUCCESS)
      invalidate_dentry_by_parent_entryid(parentInfo->getEntryID(), entryName);

   if (res == FhgfsOpsErr_SUCCESS && shouldFixTimestamps())
   {
      fixInodeTimestamp(*dir, dirTimestamps);

      if (!isSecondary)
         fileTimestamps = outInodeData->getInodeStatData()->getMirroredTimestamps();
   }

   if (!isSecondary && res == FhgfsOpsErr_SUCCESS && Program::getApp()->getFileEventLogger()
       && getFileEvent())
   {
      EventContext eventCtx = makeEventContext(outEntryInfo, outEntryInfo->getParentEntryID(),
         getMsgHeaderUserID(), "", outInodeData->getInodeStatData()->getNumHardlinks(), isSecondary);
      logEvent(Program::getApp()->getFileEventLogger(), *getFileEvent(), eventCtx);
   }

releasedir_and_return:
   Program::getApp()->getMetaStore()->releaseDir(dir->getID());

   return res;
}

FhgfsOpsErr LookupIntentMsgEx::stat(EntryInfo* entryInfo, bool loadFromDisk, StatData& outStatData)
{
   Node& localNode = Program::getApp()->getLocalNode();
   MirrorBuddyGroupMapper* metaBuddyGroupMapper = Program::getApp()->getMetaBuddyGroupMapper();

   FhgfsOpsErr statRes = FhgfsOpsErr_NOTOWNER;

   // check if we can stat on this machine or if entry is owned by another server
   NumNodeID expectedOwner;
   if (entryInfo->getIsBuddyMirrored())
      expectedOwner = NumNodeID(metaBuddyGroupMapper->getLocalGroupID());
   else
      expectedOwner = localNode.getNumID();

   if(entryInfo->getOwnerNodeID() == expectedOwner)
      statRes = MsgHelperStat::stat(entryInfo, loadFromDisk, getMsgHeaderUserID(), outStatData);

   return statRes;
}

/**
 * @param outPattern only set if success is returned; points to referenced open file, so it does
 * not need to be free'd/deleted.
 */
FhgfsOpsErr LookupIntentMsgEx::open(EntryInfo* entryInfo, std::string* outFileHandleID,
   StripePattern** outPattern, PathInfo* outPathInfo, bool isSecondary)
{
   App* app = Program::getApp();
   SessionStore* sessions = entryInfo->getIsBuddyMirrored()
      ? app->getMirroredSessions()
      : app->getSessions();

   MetaFileHandle inode;

   bool useQuota = isMsgHeaderFeatureFlagSet(LOOKUPINTENTMSG_FLAG_USE_QUOTA);

   FhgfsOpsErr openRes = MsgHelperOpen::openFile(
      entryInfo, getAccessFlags(), useQuota, /* bypassFileAccessCheck */ false,
      getMsgHeaderUserID(), inode, isSecondary);

   if (openRes == FhgfsOpsErr_SUCCESS && shouldFixTimestamps())
      fixInodeTimestamp(*inode, fileTimestamps, entryInfo);

   if(openRes != FhgfsOpsErr_SUCCESS)
      return openRes; // error occurred

   // open successful => insert session

   SessionFile* sessionFile = new SessionFile(std::move(inode), getAccessFlags(), entryInfo);

   Session* session = sessions->referenceSession(getSessionID(), true);

   *outPattern = sessionFile->getInode()->getStripePattern();
   sessionFile->getInode()->getPathInfo(outPathInfo);

   unsigned sessionFileID;

   if (!hasFlag(NetMessageHeader::Flag_BuddyMirrorSecond))
   {
      sessionFileID = session->getFiles()->addSession(sessionFile);
      newOwnerFD = sessionFileID;
   }
   else
   {
      sessionFileID = newOwnerFD;
      bool addRes = session->getFiles()->addSession(sessionFile, sessionFileID);

      if (!addRes)
         LOG(GENERAL, NOTICE, "Couldn't add sessionFile on secondary",
            ("sessionID", this->getSessionID()), sessionFileID);
   }

   sessions->releaseSession(session);

   *outFileHandleID = SessionTk::generateFileHandleID(sessionFileID, entryInfo->getEntryID() );

   return openRes;
}

/**
 * Decide which type of client stats op counter we increase for this msg (based on given msg flags).
 */
MetaOpCounterTypes LookupIntentMsgEx::getOpCounterType()
{
   /* note: as introducting a speparate opCounter type for each flag would have been too much,
      we assign prioritiess here as follows: create > open > revalidate > stat > simple_no_flags */

   /* NOTE: Those if's are rather slow, maybe we should create a table that has the values?
    *       Problem is that the table has to be filled for flag combinations, which is also ugly
    */

   if(this->getIntentFlags() & LOOKUPINTENTMSG_FLAG_CREATE)
      return MetaOpCounter_LOOKUPINTENT_CREATE;

   if(this->getIntentFlags() & LOOKUPINTENTMSG_FLAG_OPEN)
      return MetaOpCounter_LOOKUPINTENT_OPEN;

   if(this->getIntentFlags() & LOOKUPINTENTMSG_FLAG_REVALIDATE)
      return MetaOpCounter_LOOKUPINTENT_REVALIDATE;

   if(this->getIntentFlags() & LOOKUPINTENTMSG_FLAG_STAT)
      return MetaOpCounter_LOOKUPINTENT_STAT;

   return MetaOpCounter_LOOKUPINTENT_SIMPLE;

}

void LookupIntentMsgEx::forwardToSecondary(ResponseContext& ctx)
{
   addBuddyInfo(entryID, inodeData.getStripePattern());
   sendToSecondary(ctx, *this, NETMSGTYPE_LookupIntentResp);
}
