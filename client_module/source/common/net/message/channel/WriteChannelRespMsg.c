#include <common/toolkit/Serialization.h>
#include <common/Common.h>
#include "WriteChannelRespMsg.h"

static const struct NetMessageOps WriteChannelRespMsg_Ops = {
   .serializePayload   = _NetMessage_serializeDummy,
   .deserializePayload = WriteChannelRespMsg_deserializePayload,
   .processIncoming = NetMessage_processIncoming,
   .getSupportedHeaderFeatureFlagsMask = NetMessage_getSupportedHeaderFeatureFlagsMask,
};

void WriteChannelRespMsg_init(WriteChannelRespMsg* this)
{
   NetMessage_init(&this->netMessage, NETMSGTYPE_WriteChannelResp, &WriteChannelRespMsg_Ops);
}

bool WriteChannelRespMsg_deserializePayload(NetMessage* this, DeserializeCtx* ctx)
{
   WriteChannelRespMsg* thisCast = (WriteChannelRespMsg*)this;
   return Serialization_deserializeUInt(ctx, &thisCast->result)
       && Serialization_deserializeUInt64(ctx, &thisCast->windowLen);
}
