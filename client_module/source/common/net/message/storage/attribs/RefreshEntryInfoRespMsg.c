#include <common/toolkit/Serialization.h>
#include "RefreshEntryInfoRespMsg.h"

// Wire format (matches C++ RefreshEntryInfoRespMsg::serialize):
//   int32_t  result
//   [ uint64_t cacheId ]     (only if COMPATFLAG_HAS_CACHEID is set)
static bool RefreshEntryInfoRespMsg_deserializePayload(NetMessage* this, DeserializeCtx* ctx)
{
   RefreshEntryInfoRespMsg* thisCast = (RefreshEntryInfoRespMsg*)this;

   if (!Serialization_deserializeInt(ctx, &thisCast->result))
      return false;

   if (NetMessage_isMsgHeaderCompatFeatureFlagSet(this,
      REFRESHENTRYINFORESPMSG_COMPATFLAG_HAS_CACHEID))
   {
      if (!Serialization_deserializeUInt64(ctx, &thisCast->cacheId))
         return false;
   }

   return true;
}

static const struct NetMessageOps RefreshEntryInfoRespMsg_Ops = {
   .serializePayload   = _NetMessage_serializeDummy,
   .deserializePayload = RefreshEntryInfoRespMsg_deserializePayload,
   .processIncoming = NetMessage_processIncoming,
   .getSupportedHeaderFeatureFlagsMask = NetMessage_getSupportedHeaderFeatureFlagsMask,
};

void RefreshEntryInfoRespMsg_init(RefreshEntryInfoRespMsg* this)
{
   NetMessage_init(&this->netMessage, NETMSGTYPE_RefreshEntryInfoResp,
      &RefreshEntryInfoRespMsg_Ops);
   this->result = 0;
   this->cacheId = CACHE_ID_NONE;
}
