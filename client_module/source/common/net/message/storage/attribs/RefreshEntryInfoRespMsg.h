#ifndef REFRESHENTRYINFORESPMSG_H_
#define REFRESHENTRYINFORESPMSG_H_

#include <common/net/message/NetMessage.h>
#include <common/storage/CacheId.h>

// Compat feature flag mirror of meta-side RefreshEntryInfoRespMsg.h.
#define REFRESHENTRYINFORESPMSG_COMPATFLAG_HAS_CACHEID   0x01

typedef struct RefreshEntryInfoRespMsg RefreshEntryInfoRespMsg;
struct RefreshEntryInfoRespMsg
{
   NetMessage netMessage;
   int32_t result;
   CacheId cacheId;
};

void RefreshEntryInfoRespMsg_init(RefreshEntryInfoRespMsg* this);

static inline int RefreshEntryInfoRespMsg_getResult(RefreshEntryInfoRespMsg* this)
{
   return this->result;
}

#endif /*REFRESHENTRYINFORESPMSG_H_*/
