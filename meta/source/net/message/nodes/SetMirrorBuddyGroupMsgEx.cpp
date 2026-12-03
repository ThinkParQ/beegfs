#include <common/net/message/nodes/SetMirrorBuddyGroupRespMsg.h>
#include <program/Program.h>

#include "SetMirrorBuddyGroupMsgEx.h"


bool SetMirrorBuddyGroupMsgEx::processIncoming(ResponseContext& ctx)
{
   InternodeSyncer* internodeSyncer = Program::getApp()->getInternodeSyncer();
   NodeType nodeType = getNodeType();

   LOG_DBG(MIRRORING, DEBUG, "SetMirrorBuddyGroup received.", ("from", ctx.peerName()),
         ("nodeType", nodeType), ("buddyGroupID", getBuddyGroupID()));

   if (nodeType != NODETYPE_Storage && nodeType != NODETYPE_Meta)
   {
      LOG(MIRRORING, ERR, "Node type mismatch.", nodeType);
      return false;
   }

   if (internodeSyncer)
   {
      internodeSyncer->setForceTargetStatesUpdate();

      if (nodeType == NODETYPE_Meta)
         internodeSyncer->setForcePoolsUpdate();
   }

   if (!acknowledge(ctx))
      ctx.sendResponse(SetMirrorBuddyGroupRespMsg(FhgfsOpsErr_SUCCESS, getBuddyGroupID()));

   return true;
}
