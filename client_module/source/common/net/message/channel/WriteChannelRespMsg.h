#ifndef WRITECHANNELRESPMSG_H_
#define WRITECHANNELRESPMSG_H_

#include <common/net/message/NetMessage.h>

typedef struct WriteChannelRespMsg WriteChannelRespMsg;
struct WriteChannelRespMsg
{
   NetMessage netMessage;
   uint32_t result;
   uint64_t windowLen;
};

void WriteChannelRespMsg_init(WriteChannelRespMsg* this);
bool WriteChannelRespMsg_deserializePayload(NetMessage* this, DeserializeCtx* ctx);

#endif /*WRITECHANNELRESPMSG_H_*/
