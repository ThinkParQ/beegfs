#include <common/toolkit/Serialization.h>
#include <common/Common.h>
#include "ReadChannelRespMsg.h"

static void ReadChannelRespMsg_release(NetMessage* this)
{
   ReadChannelRespMsg* thisCast = (ReadChannelRespMsg*)this;
   memset(thisCast, 0, sizeof *thisCast);
}

static const struct NetMessageOps ReadChannelRespMsg_Ops = {
   .serializePayload   = _NetMessage_serializeDummy,
   .deserializePayload = ReadChannelRespMsg_deserializePayload,
   .processIncoming = NetMessage_processIncoming,
   .getSupportedHeaderFeatureFlagsMask = NetMessage_getSupportedHeaderFeatureFlagsMask,
   .release = ReadChannelRespMsg_release,
};

void ReadChannelRespMsg_init(ReadChannelRespMsg* this)
{
   NetMessage_init(&this->netMessage, NETMSGTYPE_ReadChannelResp, &ReadChannelRespMsg_Ops);
}

bool ReadChannelRespMsg_deserializePayload(NetMessage* this, DeserializeCtx* ctx)
{
   ReadChannelRespMsg* thisCast = (ReadChannelRespMsg*)this;
   thisCast->recvBufSize = 0;
   thisCast->recvBuf = NULL;
   return Serialization_deserializeUInt(ctx, &thisCast->errorFlags)
       && Serialization_deserializeUInt(ctx, &thisCast->readPos)
       && Serialization_deserializeCharArray(ctx, &thisCast->recvBufSize, &thisCast->recvBuf);
}
