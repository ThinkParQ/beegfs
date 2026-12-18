#include "StatRespMsg.h"

static bool StatRespMsg_deserializePayload(NetMessage* this, DeserializeCtx* ctx)
{
   StatRespMsg* thisCast = (StatRespMsg*)this;

   // result
   if(!Serialization_deserializeInt(ctx, &thisCast->result) )
      return false;

   // statData
   if(!StatData_deserialize(ctx, &thisCast->statData) )
      return false;

   if(NetMessage_isMsgHeaderFeatureFlagSet(this, STATRESPMSG_FLAG_HAS_PARENTINFO) )
   {
      {  // parentEntryID
         unsigned strLen;

         if (!Serialization_deserializeStrAlign4(ctx, &strLen, &thisCast->parentEntryID) )
            return false;
      }

      // parentNodeID
      if(!NumNodeID_deserialize(ctx, &thisCast->parentNodeID) )
         return false;
   }

   if (NetMessage_isMsgHeaderCompatFeatureFlagSet(this, STATRESPMSG_COMPATFLAG_HAS_CACHEID))
   {
      if (! Serialization_deserializeUInt64(ctx, &thisCast->cacheId))
         return false;
      if (!Serialization_deserializeUInt64(ctx, &thisCast->invalVersion) )
         return false;
   }

   return true;
}

static unsigned StatRespMsg_getSupportedHeaderFeatureFlagsMask(NetMessage* this)
{
   return STATRESPMSG_FLAG_HAS_PARENTINFO;
}

static const struct NetMessageOps StatRespMsg_Ops = {
   .serializePayload   = _NetMessage_serializeDummy,
   .deserializePayload = StatRespMsg_deserializePayload,
   .processIncoming = NetMessage_processIncoming,
   .getSupportedHeaderFeatureFlagsMask = StatRespMsg_getSupportedHeaderFeatureFlagsMask,
};

void StatRespMsg_init(StatRespMsg* this)
{
   NetMessage_init(&this->netMessage, NETMSGTYPE_StatResp, &StatRespMsg_Ops);
   NumNodeID_set(&this->parentNodeID, 0);
   this->parentEntryID = NULL;
   this->cacheId = CACHE_ID_NONE;
   this->invalVersion = 0;  // stays 0 if meta sent none
}
