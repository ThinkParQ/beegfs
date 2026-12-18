#pragma once

#include <common/Common.h>
#include <common/net/message/NetMessage.h>
#include <common/storage/striping/StripePattern.h>
#include <common/storage/StorageErrors.h>
#include <common/storage/CacheId.h>
#include <common/storage/CacheObjectMetadata.h>
#include <common/storage/PathInfo.h>
#include <common/storage/StatData.h>
#include <common/storage/EntryInfo.h>


/* Keep these flags in sync with the client msg flags:
   fhgfs_client_mode/source/closed/net/message/storage/LookupIntentRespMsg.h */

#define LOOKUPINTENTRESPMSG_FLAG_REVALIDATE         1 /* revalidate entry, cancel if invalid */
#define LOOKUPINTENTRESPMSG_FLAG_CREATE             2 /* create file response */
#define LOOKUPINTENTRESPMSG_FLAG_OPEN               4 /* open file response */
#define LOOKUPINTENTRESPMSG_FLAG_STAT               8 /* stat file response */

// Compat feature flag: response carries the CacheId(s) subscribed for this
// LookupIntent. 
// Both the inode-watch and dentry-watch CacheIds are always serialised
// together when this flag is set;
#define LOOKUPINTENTRESPMSG_COMPATFLAG_HAS_CACHEIDS   0x01
// Compat feature flag: response carries the parent directory's post-op stat data and cache
// metadata after a create.
#define LOOKUPINTENTRESPMSG_COMPATFLAG_HAS_PARENTPOSTOPSTAT 0x02


class LookupIntentRespMsg : public NetMessageSerdes<LookupIntentRespMsg>
{
   public:
      /**
       * This just prepares the basic lookup response. Use the addResponse...() methods to
       * add responses for intents.
       *
       * Serialization constructor.
       *
       * @param ownerNodeID just a reference, so do not free it as long as you use this object!
       * @param entryID just a reference, so do not free it as long as you use this object!
       */
      LookupIntentRespMsg(FhgfsOpsErr lookupResult)
         : BaseType(NETMSGTYPE_LookupIntentResp)
      {
         this->responseFlags = 0;

         this->lookupResult   = (int)lookupResult;

         this->createResult = FhgfsOpsErr_INTERNAL;

         this->entryInfoPtr = NULL;
      }

      /**
       * Deserialization constructor.
       */
      LookupIntentRespMsg() : BaseType(NETMSGTYPE_LookupIntentResp)
      {
         this->lookupResult = FhgfsOpsErr_INTERNAL;
         this->createResult = FhgfsOpsErr_INTERNAL;
      }

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx
            % obj->responseFlags
            % obj->lookupResult;

         if(obj->responseFlags & LOOKUPINTENTRESPMSG_FLAG_STAT)
            ctx
               % obj->statResult
               % obj->statData.serializeAs(StatDataFormat_NET);

         if(obj->responseFlags & LOOKUPINTENTRESPMSG_FLAG_REVALIDATE)
            ctx % obj->revalidateResult;

         if(obj->responseFlags & LOOKUPINTENTRESPMSG_FLAG_CREATE)
            ctx % obj->createResult;

         if(obj->responseFlags & LOOKUPINTENTRESPMSG_FLAG_OPEN)
            ctx
               % obj->openResult
               % serdes::rawString(obj->fileHandleID, obj->fileHandleIDLen, 4)
               % serdes::backedPtr(obj->pattern, obj->parsed.pattern)
               % serdes::backedPtr(obj->pathInfoPtr, obj->pathInfo);

         if( (obj->lookupResult == FhgfsOpsErr_SUCCESS || obj->createResult == FhgfsOpsErr_SUCCESS)
               && (ctx.isReading() || likely(obj->entryInfoPtr) ) )
            ctx % serdes::backedPtr(obj->entryInfoPtr, obj->entryInfo);

         if (obj->isMsgHeaderCompatFeatureFlagSet(LOOKUPINTENTRESPMSG_COMPATFLAG_HAS_CACHEIDS))
         {
            ctx % obj->inodeCacheId  % obj->inodeInvalVersion;
            ctx % obj->dentryCacheId % obj->dentryInvalVersion;
         }

         if (obj->isMsgHeaderCompatFeatureFlagSet(LOOKUPINTENTRESPMSG_COMPATFLAG_HAS_PARENTPOSTOPSTAT))
         {
            ctx
               % obj->parentCacheMeta
               % obj->parentStatData.serializeAs(StatDataFormat_NET);
         }
      }

   private:
      int32_t responseFlags; // combination of LOOKUPINTENTRESPMSG_FLAG_...

      int32_t lookupResult;

      int32_t statResult;
      StatData statData;

      // InvalWatch versions of the subscribed inode/dentry — the sequence value
      // of the most recent change to each target (see invalidate_target()), or 0
      // if unknown. Unrelated to StatData::metaVersion.
      uint64_t inodeInvalVersion  = 0;
      uint64_t dentryInvalVersion = 0;

      int32_t revalidateResult; // FhgfsOpsErr_SUCCESS if still valid, any other value otherwise

      int32_t createResult; // FhgfsOpsErr_...

      int32_t openResult;
      unsigned fileHandleIDLen;
      const char* fileHandleID;

      // for serialization
      EntryInfo* entryInfoPtr; // not owned by this object
      StripePattern* pattern;  // not owned by this object! (open file data)
      PathInfo* pathInfoPtr;   // not owned by this object!

      // for deserialization
      EntryInfo entryInfo;
      struct {
         std::unique_ptr<StripePattern> pattern;
      } parsed;
      PathInfo pathInfo;                 // (open file data)

      CacheId inodeCacheId  = CACHE_ID_NONE;
      CacheId dentryCacheId = CACHE_ID_NONE;

      CacheObjectMetadata parentCacheMeta;
      StatData parentStatData;


   public:

      // inliners

      void setLookupResult(FhgfsOpsErr lookupRes)
      {
         this->lookupResult = (int)lookupRes;
      }

      void addResponseRevalidate(FhgfsOpsErr revalidateResult)
      {
         this->responseFlags |= LOOKUPINTENTRESPMSG_FLAG_REVALIDATE;

         this->revalidateResult = (int)revalidateResult;
      }

      void addResponseCreate(FhgfsOpsErr createResult)
      {
         this->responseFlags |= LOOKUPINTENTRESPMSG_FLAG_CREATE;

         this->createResult = (int)createResult;
      }

      void addResponseOpen(FhgfsOpsErr openResult, std::string& fileHandleID,
         StripePattern* pattern, PathInfo* pathInfo)
      {
         this->responseFlags |= LOOKUPINTENTRESPMSG_FLAG_OPEN;

         this->openResult = (int)openResult;

         this->fileHandleID = fileHandleID.c_str();
         this->fileHandleIDLen = fileHandleID.length();

         this->pattern = pattern;
         this->pathInfoPtr = pathInfo;
      }

      void addParentPostOpStat(const CacheObjectMetadata& cacheMeta, const StatData& statData)
      {
         this->parentCacheMeta = cacheMeta;
         this->parentStatData = statData;
         addMsgHeaderCompatFeatureFlag(LOOKUPINTENTRESPMSG_COMPATFLAG_HAS_PARENTPOSTOPSTAT);
      }

      void addResponseStat(FhgfsOpsErr statResult, StatData* statData)
      {
         this->responseFlags |= LOOKUPINTENTRESPMSG_FLAG_STAT;

         this->statResult = (int)statResult;
         this->statData   = *statData;
      }

      void addInvalVersion(uint64_t invalVersion)
      {
         this->inodeInvalVersion = invalVersion;
         addMsgHeaderCompatFeatureFlag(LOOKUPINTENTRESPMSG_COMPATFLAG_HAS_CACHEIDS);
      }

      // getters & setters

      int getResponseFlags() const
      {
         return responseFlags;
      }

      FhgfsOpsErr getLookupResult() const { return (FhgfsOpsErr)lookupResult; }
      FhgfsOpsErr getCreateResult() const { return (FhgfsOpsErr)createResult; }
      FhgfsOpsErr getOpenResult() const { return (FhgfsOpsErr)openResult; }

      EntryInfo* getEntryInfo(void)
      {
         return &this->entryInfo;
      }

      StatData* getStatData(void)
      {
         return &this->statData;
      }

      /*
       * @param entryInfo not owned by this object
       */
      void setEntryInfo(EntryInfo *entryInfo)
      {
         this->entryInfoPtr = entryInfo;
      }

      // Single setter — guarantees that cids and versions always travel together
      // on the wire. 
      void setCacheIdsAndVersions(CacheId inodeCid, uint64_t inodeVersion,
                                  CacheId dentryCid, uint64_t dentryVersion)
      {
         if (inodeCid == CACHE_ID_NONE && dentryCid == CACHE_ID_NONE
               && inodeVersion == 0 && dentryVersion == 0)
            return;
         this->inodeCacheId       = inodeCid;
         this->inodeInvalVersion  = inodeVersion;
         this->dentryCacheId      = dentryCid;
         this->dentryInvalVersion = dentryVersion;
         addMsgHeaderCompatFeatureFlag(LOOKUPINTENTRESPMSG_COMPATFLAG_HAS_CACHEIDS);
      }

};

