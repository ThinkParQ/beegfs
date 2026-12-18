#include <common/net/message/channel/ReadChannelRespMsg.h>
#include <common/app/log/LogContext.h>
#include <common/toolkit/StringTk.h>
#include <components/BeeChannel.h>
#include <components/InvalWatch.h>

#include "ReadChannelMsgEx.h"

bool ReadChannelMsgEx::processIncoming(ResponseContext& ctx)
{
   const ReadChannelRequest req = this->readChannelRequest;
   // NOTE: watcher may be NULL if handshake failed or client didn't do it.
   Watcher* watcher = (Watcher*) ctx.getSocket()->commContext;
   if (req.sessionId)
   {
      LogContext("ReadChannel").log(Log_WARNING,
         "Read for unknown session " + StringTk::uint64ToStr(req.sessionId) );
      watcher = NULL;
   }
   else if (req.channelId != BeeChannel_Invalidations)
   {
      LogContext("ReadChannel").log(Log_WARNING,
         "Read from unknown channel " + StringTk::uintToStr(req.channelId) );
      watcher = NULL;
   }
   ctx.sendResponse(ReadChannelRespMsg(watcher, req));
   return true;
}
