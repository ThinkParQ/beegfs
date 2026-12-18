#ifndef RENAMERESPMSG_H_
#define RENAMERESPMSG_H_

#include <common/net/message/NetMessage.h>
#include <common/storage/CacheObjectMetadata.h>
#include <common/storage/StatData.h>

// msg carries the post-op stat data and cache metadata of the source directory and of the target
// directory, if it is a different one on the same meta (client meta caching); a slot not filled has
// cacheId CACHE_ID_NONE
#define RENAMERESPMSG_COMPAT_HAS_POSTOPSTAT 1


struct RenameRespMsg;
typedef struct RenameRespMsg RenameRespMsg;

void RenameRespMsg_init(RenameRespMsg* this);

// getters & setters
static inline int RenameRespMsg_getValue(RenameRespMsg* this);

struct RenameRespMsg
{
   NetMessage netMessage;
   int value;
   CacheObjectMetadata cacheMeta; // cacheId CACHE_ID_NONE if not sent
   StatData statData;
   CacheObjectMetadata toDirCacheMeta; // cacheId CACHE_ID_NONE if not sent
   StatData toDirStatData;
};


int RenameRespMsg_getValue(RenameRespMsg* this)
{
   return this->value;
}

#endif /*RENAMERESPMSG_H_*/
