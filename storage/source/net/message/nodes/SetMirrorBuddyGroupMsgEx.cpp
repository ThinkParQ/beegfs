#include <common/net/message/nodes/SetMirrorBuddyGroupRespMsg.h>
#include <program/Program.h>

#include "SetMirrorBuddyGroupMsgEx.h"


bool SetMirrorBuddyGroupMsgEx::processIncoming(ResponseContext& ctx)
{
   InternodeSyncer* internodeSyncer = Program::getApp()->getInternodeSyncer();

   LOG_DBG(MIRRORING, DEBUG, "SetMirrorBuddyGroup received.", ("from", ctx.peerName()),
         ("nodeType", getNodeType()), ("buddyGroupID", getBuddyGroupID()));

   if (internodeSyncer && getNodeType() == NODETYPE_Storage)
      internodeSyncer->setForceTargetStatesUpdate();

   if (!acknowledge(ctx))
      ctx.sendResponse(SetMirrorBuddyGroupRespMsg(FhgfsOpsErr_SUCCESS, getBuddyGroupID()));

   return true;
}
