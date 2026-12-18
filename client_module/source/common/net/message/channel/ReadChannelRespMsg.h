#ifndef READCHANNELRESPMSG_H_
#define READCHANNELRESPMSG_H_

#include <common/net/message/NetMessage.h>
#include <common/storage/CacheId.h>

#define READCHANNEL_MAX_RESP_BYTES    (512 * 1024)
#define READCHANNEL_PAYLOAD_OVERHEAD  (NETMSG_HEADER_LENGTH + 3 * sizeof(uint32_t))
// one invalidation record on the wire: CacheId followed by its version
#define READCHANNEL_INVAL_RECORD_SIZE (sizeof(CacheId) + sizeof(uint64_t))
#define READCHANNEL_MAX_IDS \
   ((READCHANNEL_MAX_RESP_BYTES - READCHANNEL_PAYLOAD_OVERHEAD) / READCHANNEL_INVAL_RECORD_SIZE)

enum
{
   ReadChannel_InvalidReadPos        = 1 << 0,
   ReadChannel_QueueOverflow         = 1 << 1,
   ReadChannel_Disabled              = 1 << 2,
   ReadChannel_Unavailable           = 1 << 3,
   ReadChannel_ResyncNeeded          = 1 << 4,
};

typedef struct ReadChannelRespMsg ReadChannelRespMsg;
struct ReadChannelRespMsg
{
   NetMessage netMessage;
   uint32_t errorFlags;
   uint32_t readPos;
   unsigned recvBufSize;
   const char *recvBuf;
};

typedef struct ReadChannelData ReadChannelData;
struct ReadChannelData
{
   uint32_t errorFlags;
   uint32_t readPos;
   unsigned bytesRead;
};

void ReadChannelRespMsg_init(ReadChannelRespMsg* this);
bool ReadChannelRespMsg_deserializePayload(NetMessage* this, DeserializeCtx* ctx);

#endif /*READCHANNELRESPMSG_H_*/
