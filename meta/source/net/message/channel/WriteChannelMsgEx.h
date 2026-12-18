#pragma once

#include <common/net/message/channel/WriteChannelMsg.h>

class WriteChannelMsgEx : public WriteChannelMsg
{
   public:
      virtual bool processIncoming(ResponseContext& ctx);
};
