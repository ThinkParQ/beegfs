#include <common/net/message/nodes/HandshakeMsg.h>
#include <common/net/message/nodes/HandshakeRespMsg.h>
#include <common/app/log/LogContext.h>
#include <program/Program.h>
#include <components/InvalWatch.h>
#include "HandshakeMsgEx.h"

static void cleanup_watcher(void *commContext)
{
   Watcher *watcher = (Watcher *) commContext;
   if (watcher)
   {
      put_watcher(watcher);
   }
}

bool HandshakeMsgEx::processIncoming(ResponseContext& ctx)
{
    const char* logContext = "HandshakeMsg";
    LogContext(logContext).log(Log_DEBUG, "ClientID: " + StringTk::uintToStr(this->getClientID()));
    FhgfsOpsErr handshakeRes = FhgfsOpsErr_INTERNAL;
    bool clientWantsInvalV2 = this->isMsgHeaderCompatFeatureFlagSet(
       HANDSHAKEMSG_COMPATFLAG_CLIENT_SUPPORTS_INVAL_V2);
    Socket* sock = ctx.getSocket();
    if (sock->commContext)
    {
        // Already registered. Client shouldn't do that
        handshakeRes = FhgfsOpsErr_INVAL;
    }
    else if (! Program::getApp()->getConfig()->getSysRemoteInvalEnabled() || !clientWantsInvalV2)
    {
         handshakeRes = FhgfsOpsErr_NOTSUPP;
    }
    else
    {
        uint32_t clientID = this->getClientID();
        Watcher* watcher = lookup_watcher(clientID);
        if (watcher)
        {
           sock->commContext = watcher;
           sock->commContextCleanupFunc = &cleanup_watcher;
           handshakeRes = FhgfsOpsErr_SUCCESS;
        }
        else
        {
            handshakeRes = FhgfsOpsErr_INTERNAL;
        }
    }
    HandshakeRespMsg resp(handshakeRes);
    if (handshakeRes == FhgfsOpsErr_SUCCESS)
    {
       resp.addMsgHeaderCompatFeatureFlag(
          HANDSHAKERESPMSG_COMPATFLAG_SERVER_SUPPORTS_INVAL_V2);
    }
    ctx.sendResponse(resp);
    return true;
}
