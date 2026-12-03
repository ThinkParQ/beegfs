#include <common/net/message/nodes/RemoveNodeRespMsg.h>
#include <program/Program.h>
#include "RemoveNodeMsgEx.h"


bool RemoveNodeMsgEx::processIncoming(ResponseContext& ctx)
{
   InternodeSyncer* internodeSyncer = Program::getApp()->getInternodeSyncer();

   LOG_DBG(GENERAL, DEBUG, "RemoveNode received.", ("from", ctx.peerName()),
         ("nodeID", getNodeNumID()), ("nodeType", getNodeType()));

   if (internodeSyncer
         && (getNodeType() == NODETYPE_Meta || getNodeType() == NODETYPE_Storage))
      internodeSyncer->setForceNodesSync();

   if (!acknowledge(ctx))
      ctx.sendResponse(RemoveNodeRespMsg(0));

   return true;
}
