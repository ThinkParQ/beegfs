#include <common/net/message/nodes/RemoveNodeRespMsg.h>
#include <program/Program.h>
#include "RemoveNodeMsgEx.h"


bool RemoveNodeMsgEx::processIncoming(ResponseContext& ctx)
{
   App* app = Program::getApp();
   InternodeSyncer* internodeSyncer = app->getInternodeSyncer();

   LOG_DBG(GENERAL, DEBUG, "RemoveNode received.", ("from", ctx.peerName()),
         ("nodeID", getNodeNumID()), ("nodeType", getNodeType()));

   if (internodeSyncer && getNodeType() == NODETYPE_Storage)
      internodeSyncer->setForceNodesSync();

   if (!acknowledge(ctx))
      ctx.sendResponse(RemoveNodeRespMsg(0));

   app->getNodeOpStats()->updateNodeOp(ctx.getSocket()->getPeerIP(), StorageOpCounter_REMOVENODE,
      getMsgHeaderUserID() );

   return true;
}
