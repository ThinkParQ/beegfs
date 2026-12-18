#ifndef POSTOPINTMSG_H_
#define POSTOPINTMSG_H_

#include "NetMessage.h"
#include <common/storage/CacheObjectMetadata.h>
#include <common/storage/StatData.h>

// msg carries the entry's post-op stat data and cache metadata (client meta caching)
#define POSTOPINTMSG_COMPAT_HAS_POSTOPSTAT 1

struct PostOpIntMsg;
typedef struct PostOpIntMsg PostOpIntMsg;

void PostOpIntMsg_init(PostOpIntMsg* this, unsigned short msgType);

// getters & setters
static inline int PostOpIntMsg_getValue(PostOpIntMsg* this);

/**
 * SimpleIntMsg plus an entry's post-op stat data, for the response to a mutation.
 */
struct PostOpIntMsg
{
   NetMessage netMessage;

   int value;
   CacheObjectMetadata cacheMeta; // cacheId CACHE_ID_NONE if not sent
   StatData statData;
};


int PostOpIntMsg_getValue(PostOpIntMsg* this)
{
   return this->value;
}

#endif /*POSTOPINTMSG_H_*/
