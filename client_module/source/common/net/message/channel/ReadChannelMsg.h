#ifndef READCHANNELMSG_H_
#define READCHANNELMSG_H_

#include <common/net/message/NetMessage.h>

typedef struct ReadChannelMsg ReadChannelMsg;
struct ReadChannelMsg
{
   NetMessage netMessage;
   uint64_t sessionId;
   uint32_t channelId;
   uint32_t readPos;
   uint32_t readSize;
   bool resync; // true if the reader is asking meta to resync (first contact or after desync)
};

void ReadChannelMsg_init(ReadChannelMsg* this, uint64_t sessionId, uint32_t channelId,
   uint32_t readPos, uint32_t readSize, bool resync);

#endif /*READCHANNELMSG_H_*/
