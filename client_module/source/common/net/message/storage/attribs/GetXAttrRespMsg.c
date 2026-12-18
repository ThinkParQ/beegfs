#include <common/toolkit/Serialization.h>

#include "GetXAttrRespMsg.h"

const struct NetMessageOps GetXAttrRespMsg_Ops = {
   .serializePayload   = _NetMessage_serializeDummy,
   .deserializePayload = GetXAttrRespMsg_deserializePayload,
   .processIncoming = NetMessage_processIncoming,
   .getSupportedHeaderFeatureFlagsMask = NetMessage_getSupportedHeaderFeatureFlagsMask,
};

bool GetXAttrRespMsg_deserializePayload(NetMessage* this, DeserializeCtx* ctx)
{
   GetXAttrRespMsg* thisCast = (GetXAttrRespMsg*)this;

   if (!Serialization_deserializeCharArray(ctx,
            &thisCast->valueBufLen, (const char**)&thisCast->valueBuf))
      return false;

   if (!Serialization_deserializeInt(ctx, &thisCast->size) )
      return false;

   if (!Serialization_deserializeInt(ctx, &thisCast->returnCode) )
      return false;

   if (NetMessage_isMsgHeaderCompatFeatureFlagSet(this,
      GETXATTRRESPMSG_COMPATFLAG_HAS_CACHEID))
   {
      if (!Serialization_deserializeUInt64(ctx, &thisCast->cacheId))
         return false;
   }

   return true;
}
