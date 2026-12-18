#include "UpdateFileAttribsMsgEx.h"

#include <components/InvalWatch.h>
#include <net/msghelpers/MsgHelperStat.h>
#include <common/storage/Path.h>
#include <program/Program.h>
#include <toolkit/BuddyCommTk.h>

bool UpdateFileAttribsMsgEx::processIncoming(ResponseContext& ctx)
{
   const char* logContext = "UpdateFileAttribsMsg incoming";

   MetaStore* metaStore = Program::getApp()->getMetaStore();
   EntryLockStore* entryLockStore = Program::getApp()->getMirroredSessions()->getEntryLockStore();

   FsckFileInodeList& inodes = getInodes();
   FsckFileInodeList failedInodes;

   for (FsckFileInodeListIter iter = inodes.begin(); iter != inodes.end(); iter++)
   {
      if (!Path::isValidPathComponent(iter->getID() )
            || !Path::isNonEscapingPath(iter->getParentDirID() ) )
      {
         LOG(GENERAL, WARNING, "Rejecting unsafe fsck file inode.", ("from", ctx.peerName()),
               ("parentID", iter->getParentDirID()), ("id", iter->getID()));
         failedInodes.push_back(*iter);
         continue;
      }

      // create an EntryInfo object (NOTE: dummy fileName)
      EntryInfo entryInfo(iter->getSaveNodeID(), iter->getParentDirID(), iter->getID(), "",
            DirEntryType_REGULARFILE,
            (iter->getIsBuddyMirrored() ? ENTRYINFO_FEATURE_BUDDYMIRRORED : 0) |
            (iter->getIsInlined() ? ENTRYINFO_FEATURE_INLINED : 0));

      FileIDLock lock;

      if (iter->getIsBuddyMirrored())
         lock = {entryLockStore, entryInfo.getEntryID(), true};

      auto [inode, referenceRes] = metaStore->referenceFile(&entryInfo);

      if (inode)
      {
         inode->setNumHardlinksUnpersistent(iter->getNumHardLinks());
         inode->updateInodeOnDisk(&entryInfo);

         // fsck may repair the hardlink count and/or the dynamic attribs. The hardlink count is a
         // static attrib that the storageVersion-based change check inside refreshDynAttribs cannot
         // detect, so we disable its invalidation (notifyWatchers=false) and invalidate
         // unconditionally below.
         FhgfsOpsErr refreshRes = MsgHelperStat::refreshDynAttribs(&entryInfo, true,
            getMsgHeaderUserID(), false);
         if (refreshRes != FhgfsOpsErr_SUCCESS)
         {
            LogContext(logContext).log(Log_WARNING, "Failed to update dynamic attributes of file. "
               "entryID: " + iter->getID());
            failedInodes.push_back(*iter);
         }
         else
            invalidate_target_by_entryid(entryInfo.getEntryID() );

         /* only release it here, as refreshDynAttribs() also takes an inode reference and can
          * do the reference from in-memory data then */
         metaStore->releaseFile(entryInfo.getParentEntryID(), inode);
      }
      else
      {
         LogContext(logContext).log(Log_WARNING, "Could not reference inode to update attributes. "
            "entryID: " + iter->getID());
         failedInodes.push_back(*iter);
      }
   }

   ctx.sendResponse(UpdateFileAttribsRespMsg(&failedInodes) );

   return true;
}
