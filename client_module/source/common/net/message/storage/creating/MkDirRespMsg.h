#ifndef MKDIRRESPMSG_H_
#define MKDIRRESPMSG_H_

#include <common/net/message/NetMessage.h>
#include <common/storage/CacheObjectMetadata.h>
#include <common/storage/EntryInfo.h>
#include <common/storage/StatData.h>

// msg carries the parent directory's post-op stat data and cache metadata (client meta caching)
#define MKDIRRESPMSG_COMPAT_HAS_POSTOPSTAT  1

struct MkDirRespMsg;
typedef struct MkDirRespMsg MkDirRespMsg;

static inline void MkDirRespMsg_init(MkDirRespMsg* this);

// virtual functions
bool MkDirRespMsg_deserializePayload(NetMessage* this, DeserializeCtx* ctx);

// getters & setters
static inline int MkDirRespMsg_getResult(MkDirRespMsg* this);
static inline const EntryInfo* MkDirRespMsg_getEntryInfo(MkDirRespMsg* this);


struct MkDirRespMsg
{
   NetMessage netMessage;

   int result;

   // for deserialization
   EntryInfo entryInfo;
   CacheObjectMetadata cacheMeta; // cacheId CACHE_ID_NONE if not sent
   StatData statData;
};

extern const struct NetMessageOps MkDirRespMsg_Ops;

void MkDirRespMsg_init(MkDirRespMsg* this)
{
   NetMessage_init(&this->netMessage, NETMSGTYPE_MkDirResp, &MkDirRespMsg_Ops);
   this->cacheMeta.cacheId = CACHE_ID_NONE;
}

int MkDirRespMsg_getResult(MkDirRespMsg* this)
{
   return this->result;
}

const EntryInfo* MkDirRespMsg_getEntryInfo(MkDirRespMsg* this)
{
   return &this->entryInfo;
}

#endif /*MKDIRRESPMSG_H_*/
