#ifndef STATRESPMSG_H_
#define STATRESPMSG_H_

#include <common/net/message/NetMessage.h>
#include <common/storage/CacheId.h>
#include <common/storage/StatData.h>

#define STATRESPMSG_FLAG_HAS_PARENTINFO  1 /* msg includes parentOwnerNodeID and parentEntryID */

#define STATRESPMSG_COMPATFLAG_HAS_CACHEID  0x01

typedef struct StatRespMsg StatRespMsg;
struct StatRespMsg
{
   NetMessage netMessage;
   int result;
   StatData statData;
   const char* parentEntryID;
   NumNodeID parentNodeID;
   CacheId cacheId;
   // InvalWatch version of statData:number of the most recent change to entry
   // Unrelated to StatData::metaVersion.
   uint64_t invalVersion;
};

void StatRespMsg_init(StatRespMsg* this);

#endif /*STATRESPMSG_H_*/
