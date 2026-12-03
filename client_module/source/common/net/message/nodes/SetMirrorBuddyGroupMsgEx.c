#include <common/net/msghelpers/MsgHelperAck.h>
#include <common/toolkit/SocketTk.h>
#include <components/InternodeSyncer.h>
#include <app/App.h>

#include "SetMirrorBuddyGroupMsgEx.h"

const struct NetMessageOps SetMirrorBuddyGroupMsgEx_Ops = {
   .serializePayload = _NetMessage_serializeDummy,
   .deserializePayload = SetMirrorBuddyGroupMsgEx_deserializePayload,
   .processIncoming = __SetMirrorBuddyGroupMsgEx_processIncoming,
   .getSupportedHeaderFeatureFlagsMask = NetMessage_getSupportedHeaderFeatureFlagsMask,
};

bool SetMirrorBuddyGroupMsgEx_deserializePayload(NetMessage* this, DeserializeCtx* ctx)
{
   SetMirrorBuddyGroupMsgEx* thisCast = (SetMirrorBuddyGroupMsgEx*)this;

   // nodeType
   if (!Serialization_deserializeInt(ctx, &thisCast->nodeType) )
      return false;

   // primaryTargetID
   if (!Serialization_deserializeUShort(ctx, &thisCast->primaryTargetID) )
      return false;

   // secondaryTargetID
   if (!Serialization_deserializeUShort(ctx, &thisCast->secondaryTargetID) )
      return false;

   // buddyGroupID
   if (!Serialization_deserializeUShort(ctx, &thisCast->buddyGroupID) )
      return false;

   // allowUpdate
   if (!Serialization_deserializeBool(ctx, &thisCast->allowUpdate) )
      return false;

   // ackID
   if (!Serialization_deserializeStr(ctx, &thisCast->ackIDLen, &thisCast->ackID) )
      return false;

   return true;
}

bool __SetMirrorBuddyGroupMsgEx_processIncoming(NetMessage* this, struct App* app,
   struct sockaddr_in6* fromAddr, struct Socket* sock, char* respBuf, size_t bufLen)
{
   Logger* log = App_getLogger(app);
   const char* logContext = "SetMirrorBuddyGroupMsg Incoming";

   SetMirrorBuddyGroupMsgEx* thisCast = (SetMirrorBuddyGroupMsgEx*)this;
   InternodeSyncer* internodeSyncer = App_getInternodeSyncer(app);

   NodeType nodeType = SetMirrorBuddyGroupMsgEx_getNodeType(thisCast);

   LOG_DEBUG_FORMATTED(log, Log_DEBUG, logContext,
      "Received a SetMirrorBuddyGroupMsg from: %s; Node type: %s; Group ID: %hu",
      Socket_formatAddrOrPeername(fromAddr, sock), Node_nodeTypeToStr(nodeType),
      SetMirrorBuddyGroupMsgEx_getBuddyGroupID(thisCast) );

   if (nodeType != NODETYPE_Storage && nodeType != NODETYPE_Meta)
   {
      Logger_logErr(log, logContext, "Node type mismatch");
      return false;
   }

   if (internodeSyncer)
      InternodeSyncer_setForceTargetStatesUpdate(internodeSyncer);

   // send Ack
   MsgHelperAck_respondToAckRequest(app, SetMirrorBuddyGroupMsgEx_getAckID(thisCast), fromAddr,
      sock, respBuf, bufLen);

   return true;
}
