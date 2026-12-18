#include <common/net/message/channel/WriteChannelRespMsg.h>
#include <common/app/log/LogContext.h>
#include <components/BeeChannel.h>
#include <components/InvalWatch.h>

#include "WriteChannelMsgEx.h"

enum { WRITECHANNEL_WAIT_MS = 1000 };

static WriteChannelResponse process_write_channel(const WriteChannelRequest *req,
   Watcher *watcher)
{
   WriteChannelResponse resp = { FhgfsOpsErr_INVAL, 0 };
   if (! watcher)
   {
      LogContext("WriteChannel").log(Log_WARNING, "Write without a preceding handshake");
      return resp;
   }
   if (req->sessionId)
   {
      LogContext("WriteChannel").log(Log_WARNING,
         "Write for unknown session " + StringTk::uint64ToStr(req->sessionId) );
      return resp;
   }
   BeeChannel *chan = watcher_channel(watcher, req->channelId);
   if (! chan)
   {
      LogContext("WriteChannel").log(Log_WARNING,
         "Write to unknown channel " + StringTk::uintToStr(req->channelId) );
      return resp;
   }
   resp.result = BeeChannel_write(chan, req->payload, req->payloadLen, WRITECHANNEL_WAIT_MS,
      &resp.windowLen) ? FhgfsOpsErr_SUCCESS : FhgfsOpsErr_TOOBIG;
   return resp;
}

bool WriteChannelMsgEx::processIncoming(ResponseContext& ctx)
{
   Watcher *watcher = (Watcher *) ctx.getSocket()->commContext;
   ctx.sendResponse(WriteChannelRespMsg(
      process_write_channel(&this->writeChannelRequest, watcher) ) );
   return true;
}
