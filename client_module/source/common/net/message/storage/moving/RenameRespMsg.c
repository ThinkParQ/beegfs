#include <common/toolkit/Serialization.h>
#include "RenameRespMsg.h"

static bool RenameRespMsg_deserializePayload(NetMessage* this, DeserializeCtx* ctx)
{
   RenameRespMsg* thisCast = (RenameRespMsg*)this;

   // result
   if(!Serialization_deserializeInt(ctx, &thisCast->value) )
      return false;

   if(NetMessage_isMsgHeaderCompatFeatureFlagSet(this, RENAMERESPMSG_COMPAT_HAS_POSTOPSTAT) )
      return CacheObjectMetadata_deserialize(ctx, &thisCast->cacheMeta)
         && StatData_deserialize(ctx, &thisCast->statData)
         && CacheObjectMetadata_deserialize(ctx, &thisCast->toDirCacheMeta)
         && StatData_deserialize(ctx, &thisCast->toDirStatData);

   return true;
}

static const struct NetMessageOps RenameRespMsg_Ops = {
   .serializePayload   = _NetMessage_serializeDummy,
   .deserializePayload = RenameRespMsg_deserializePayload,
   .processIncoming = NetMessage_processIncoming,
   .getSupportedHeaderFeatureFlagsMask = NetMessage_getSupportedHeaderFeatureFlagsMask,
};

void RenameRespMsg_init(RenameRespMsg* this)
{
   NetMessage_init(&this->netMessage, NETMSGTYPE_RenameResp, &RenameRespMsg_Ops);
   this->cacheMeta.cacheId = CACHE_ID_NONE;
   this->toDirCacheMeta.cacheId = CACHE_ID_NONE;
}
