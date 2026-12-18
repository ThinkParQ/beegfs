#include <common/toolkit/Serialization.h>
#include "PostOpIntMsg.h"

static bool PostOpIntMsg_deserializePayload(NetMessage* this, DeserializeCtx* ctx)
{
   PostOpIntMsg* thisCast = (PostOpIntMsg*)this;

   if(!Serialization_deserializeInt(ctx, &thisCast->value) )
      return false;

   if(NetMessage_isMsgHeaderCompatFeatureFlagSet(this, POSTOPINTMSG_COMPAT_HAS_POSTOPSTAT) )
      return CacheObjectMetadata_deserialize(ctx, &thisCast->cacheMeta)
         && StatData_deserialize(ctx, &thisCast->statData);

   return true;
}

static const struct NetMessageOps PostOpIntMsg_Ops = {
   .serializePayload   = _NetMessage_serializeDummy,
   .deserializePayload = PostOpIntMsg_deserializePayload,
   .processIncoming = NetMessage_processIncoming,
   .getSupportedHeaderFeatureFlagsMask = NetMessage_getSupportedHeaderFeatureFlagsMask,
};

void PostOpIntMsg_init(PostOpIntMsg* this, unsigned short msgType)
{
   NetMessage_init(&this->netMessage, msgType, &PostOpIntMsg_Ops);
   this->cacheMeta.cacheId = CACHE_ID_NONE;
}
