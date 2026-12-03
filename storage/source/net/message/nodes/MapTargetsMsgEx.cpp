#include <common/net/message/nodes/MapTargetsRespMsg.h>
#include <program/Program.h>
#include "MapTargetsMsgEx.h"


bool MapTargetsMsgEx::processIncoming(ResponseContext& ctx)
{
   InternodeSyncer* internodeSyncer = Program::getApp()->getInternodeSyncer();

   LOG_DBG(GENERAL, DEBUG, "MapTargets received.", ("from", ctx.peerName()),
         ("nodeID", getNodeID()));

   if (internodeSyncer)
      internodeSyncer->setForceNodesSync();

   if (!acknowledge(ctx))
   {
      std::map<uint16_t, FhgfsOpsErr> results;

      for (const auto& mapping : getTargets())
         results[mapping.first] = FhgfsOpsErr_SUCCESS;

      ctx.sendResponse(MapTargetsRespMsg(results));
   }

   return true;
}
