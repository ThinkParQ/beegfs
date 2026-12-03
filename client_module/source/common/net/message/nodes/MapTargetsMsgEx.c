#include <app/App.h>
#include <common/nodes/Node.h>
#include <common/toolkit/SocketTk.h>
#include <common/net/msghelpers/MsgHelperAck.h>
#include <common/toolkit/ListTk.h>
#include <components/InternodeSyncer.h>
#include <app/config/Config.h>
#include "MapTargetsMsgEx.h"


static void MapTargetsMsgEx_release(NetMessage* msg)
{
   MapTargetsMsgEx* this = container_of(msg, struct MapTargetsMsgEx, netMessage);

   BEEGFS_KFREE_LIST(&this->poolMappings, struct TargetPoolMapping, _list);
}

const struct NetMessageOps MapTargetsMsgEx_Ops = {
   .serializePayload = _NetMessage_serializeDummy,
   .deserializePayload = MapTargetsMsgEx_deserializePayload,
   .processIncoming = __MapTargetsMsgEx_processIncoming,
   .getSupportedHeaderFeatureFlagsMask = NetMessage_getSupportedHeaderFeatureFlagsMask,
   .release = MapTargetsMsgEx_release,
};

bool MapTargetsMsgEx_deserializePayload(NetMessage* this, DeserializeCtx* ctx)
{
   MapTargetsMsgEx* thisCast = (MapTargetsMsgEx*)this;

   // targets
   if (!TargetPoolMappingList_deserialize(ctx, &thisCast->poolMappings))
      return false;

   // nodeID
   if(!NumNodeID_deserialize(ctx, &thisCast->nodeID) )
      return false;

   // ackID
   if(!Serialization_deserializeStr(ctx, &thisCast->ackIDLen, &thisCast->ackID) )
      return false;

   return true;
}

bool __MapTargetsMsgEx_processIncoming(NetMessage* this, struct App* app,
   struct sockaddr_in6* fromAddr, struct Socket* sock, char* respBuf, size_t bufLen)
{
   Logger* log = App_getLogger(app);
   const char* logContext = "MapTargetsMsg incoming";

   MapTargetsMsgEx* thisCast = (MapTargetsMsgEx*)this;
   InternodeSyncer* internodeSyncer = App_getInternodeSyncer(app);

   LOG_DEBUG_FORMATTED(log, Log_DEBUG, logContext, "Received a MapTargetsMsg from: %s; Node: %hu",
         Socket_formatAddrOrPeername(fromAddr, sock), MapTargetsMsgEx_getNodeID(thisCast).value);

   IGNORE_UNUSED_VARIABLE(log);
   IGNORE_UNUSED_VARIABLE(logContext);

   if (internodeSyncer)
      InternodeSyncer_setForceNodesSync(internodeSyncer);

   // send ack
   MsgHelperAck_respondToAckRequest(app, MapTargetsMsgEx_getAckID(thisCast), fromAddr, sock,
      respBuf, bufLen);

   return true;
}

