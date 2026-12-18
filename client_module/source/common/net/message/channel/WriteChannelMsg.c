#include <common/toolkit/Serialization.h>
#include "WriteChannelMsg.h"

static void WriteChannelMsg_serializePayload(NetMessage* this, SerializeCtx* ctx)
{
   WriteChannelMsg* thisCast = (WriteChannelMsg*)this;
   Serialization_serializeUInt64(ctx, thisCast->sessionId);
   Serialization_serializeUInt(ctx, thisCast->channelId);
   Serialization_serializeCharArray(ctx, thisCast->sizeBytes, thisCast->buffer);
}

static const struct NetMessageOps WriteChannelMsg_Ops = {
   .serializePayload = WriteChannelMsg_serializePayload,
   .deserializePayload = _NetMessage_deserializeDummy,
   .processIncoming = NetMessage_processIncoming,
   .getSupportedHeaderFeatureFlagsMask = NetMessage_getSupportedHeaderFeatureFlagsMask,
};

void WriteChannelMsg_init(WriteChannelMsg* this, uint64_t sessionId, uint32_t channelId,
   const void *buffer, unsigned sizeBytes)
{
   NetMessage_init(&this->netMessage, NETMSGTYPE_WriteChannel, &WriteChannelMsg_Ops);
   this->sessionId = sessionId;
   this->channelId = channelId;
   this->buffer = buffer;
   this->sizeBytes = sizeBytes;
}
