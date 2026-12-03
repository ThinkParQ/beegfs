#include <program/Program.h>
#include "HeartbeatMsgEx.h"

#include <boost/lexical_cast.hpp>

bool HeartbeatMsgEx::processIncoming(ResponseContext& ctx)
{
   LogContext log("Heartbeat incoming");

   InternodeSyncer* internodeSyncer = Program::getApp()->getInternodeSyncer();

   log.log(Log_DEBUG, "Heartbeat from " + ctx.peerName() + " for node "
      + getNodeNumID().str() + " (" + boost::lexical_cast<std::string>(getNodeType()) + ")");

   if (internodeSyncer)
   {
      switch (getNodeType())
      {
         case NODETYPE_Meta:
         case NODETYPE_Storage:
            internodeSyncer->setForceNodesSync();
            break;

         case NODETYPE_Client:
            internodeSyncer->setForceClientsSync();
            break;

         default:
            break;
      }
   }

   acknowledge(ctx);

   return true;
}
