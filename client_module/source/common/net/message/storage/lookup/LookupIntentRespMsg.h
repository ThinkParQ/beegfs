#ifndef LOOKUPINTENTRESPMSG_H_
#define LOOKUPINTENTRESPMSG_H_

#include <common/net/message/NetMessage.h>
#include <common/storage/CacheId.h>
#include <common/storage/CacheObjectMetadata.h>
#include <common/storage/StorageErrors.h>
#include <common/storage/striping/StripePattern.h>
#include <common/storage/StatData.h>
#include <common/storage/StorageDefinitions.h>
#include <common/storage/PathInfo.h>
#include <common/storage/EntryInfo.h>

/**
 * This message supports only deserialization; serialization is not implemented!
 */


/* Keep these flags in sync with the userspace msg flags:
   fhgfs_common/source/common/net/message/storage/LookupIntentRespMsg.h */

#define LOOKUPINTENTRESPMSG_FLAG_REVALIDATE         1 /* revalidate entry, cancel if invalid */
#define LOOKUPINTENTRESPMSG_FLAG_CREATE             2 /* create file response */
#define LOOKUPINTENTRESPMSG_FLAG_OPEN               4 /* open file response */
#define LOOKUPINTENTRESPMSG_FLAG_STAT               8 /* stat file response */

#define LOOKUPINTENTRESPMSG_COMPATFLAG_HAS_CACHEIDS   0x01
#define LOOKUPINTENTRESPMSG_COMPATFLAG_HAS_PARENTPOSTOPSTAT 0x02 // parent dir after a create


struct LookupIntentRespMsg;
typedef struct LookupIntentRespMsg LookupIntentRespMsg;


static inline void LookupIntentRespMsg_init(LookupIntentRespMsg* this);

// virtual functions
bool LookupIntentRespMsg_deserializePayload(NetMessage* this, DeserializeCtx* ctx);

struct LookupIntentRespMsg
{
   NetMessage netMessage;

   int responseFlags; // combination of LOOKUPINTENTRESPMSG_FLAG_...

   int lookupResult;

   EntryInfo entryInfo; // only deserialized if either lookup or create was successful

   int statResult;
   StatData statData;
   // InvalWatch versions of the subscribed inode/dentry — the sequence of the
   // most recent change to each target, or 0 if unversioned.
   // Unrelated to StatData::metaVersion.
   uint64_t inodeInvalVersion;
   uint64_t dentryInvalVersion;

   int revalidateResult; // FhgfsOpsErr_SUCCESS if still valid, any other value otherwise

   int createResult; // FhgfsOpsErr_...

   int openResult;
   unsigned fileHandleIDLen;
   const char* fileHandleID;

   // for deserialization
   const char* patternStart; // (open file data)
   uint32_t patternLength; // (open file data)
   PathInfo pathInfo;
   CacheId inodeCacheId;
   CacheId dentryCacheId;
   CacheObjectMetadata parentCacheMeta; // cacheId CACHE_ID_NONE if not sent
   StatData parentStatData;
};

extern const struct NetMessageOps LookupIntentRespMsg_Ops;

void LookupIntentRespMsg_init(LookupIntentRespMsg* this)
{
   NetMessage_init(&this->netMessage, NETMSGTYPE_LookupIntentResp, &LookupIntentRespMsg_Ops);
   this->inodeCacheId = CACHE_ID_NONE;
   this->dentryCacheId = CACHE_ID_NONE;
   this->parentCacheMeta.cacheId = CACHE_ID_NONE;
}

#endif /* LOOKUPINTENTRESPMSG_H_ */
