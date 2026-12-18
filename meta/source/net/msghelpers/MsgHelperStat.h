#pragma once

#include <common/Common.h>
#include <common/net/message/NetMessage.h>
#include <common/storage/CacheObjectMetadata.h>
#include <storage/MetaStore.h>
#include <storage/MetadataEx.h>


class MsgHelperStat
{
   public:
      static FhgfsOpsErr stat(EntryInfo* entryInfo, bool loadFromDisk, unsigned msgUserID,
         StatData& outStatData, NumNodeID* outParentNodeID = NULL,
         std::string* outParentEntryID = NULL);
      static FhgfsOpsErr refreshDynAttribs(EntryInfo* entryInfo, bool makePersistent,
         unsigned msgUserID, bool notifyWatchers = true);
      static bool postOpStat(NetMessage::ResponseContext& ctx, const EntryInfo* entryInfo,
         unsigned msgUserID, CacheObjectMetadata& outCacheMeta, StatData& outStatData);


   private:
      MsgHelperStat() {}

      static FhgfsOpsErr refreshDynAttribsSequential(FileInode& inode, const std::string& entryID,
         unsigned msgUserID, bool* outDynAttribsChanged);
      static FhgfsOpsErr refreshDynAttribsParallel(FileInode& inode, const std::string& entryID,
         unsigned msgUserID, bool* outDynAttribsChanged);


   public:
      // inliners
};

