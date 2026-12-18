#include "ReadChannelMsg.h"

static void ReadChannelMsg_serializePayload(NetMessage* this, SerializeCtx* ctx)
{
   ReadChannelMsg* thisCast = (ReadChannelMsg*)this;
   Serialization_serializeUInt64(ctx, thisCast->sessionId);
   Serialization_serializeUInt(ctx, thisCast->channelId);
   Serialization_serializeUInt(ctx, thisCast->readPos);
   Serialization_serializeUInt(ctx, thisCast->readSize);
   Serialization_serializeBool(ctx, thisCast->resync);
}

static const struct NetMessageOps ReadChannelMsg_Ops = {
   .serializePayload = ReadChannelMsg_serializePayload,
   .deserializePayload = _NetMessage_deserializeDummy,
   .processIncoming = NetMessage_processIncoming,
   .getSupportedHeaderFeatureFlagsMask = NetMessage_getSupportedHeaderFeatureFlagsMask,
};

void ReadChannelMsg_init(ReadChannelMsg* this, uint64_t sessionId, uint32_t channelId,
   uint32_t readPos, uint32_t readSize, bool resync)
{
   NetMessage_init(&this->netMessage, NETMSGTYPE_ReadChannel, &ReadChannelMsg_Ops);
   this->sessionId = sessionId;
   this->channelId = channelId;
   this->readPos = readPos;
   this->readSize = readSize;
   this->resync = resync;
}
