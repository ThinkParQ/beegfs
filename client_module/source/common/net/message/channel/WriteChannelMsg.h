#ifndef WRITECHANNELMSG_H_
#define WRITECHANNELMSG_H_

#include <common/net/message/NetMessage.h>

typedef struct WriteChannelMsg WriteChannelMsg;
struct WriteChannelMsg
{
   NetMessage netMessage;
   uint64_t sessionId;
   uint32_t channelId;
   const void *buffer;
   unsigned sizeBytes;
};

void WriteChannelMsg_init(WriteChannelMsg* this, uint64_t sessionId, uint32_t channelId,
   const void *buffer, unsigned sizeBytes);

#endif /*WRITECHANNELMSG_H_*/
