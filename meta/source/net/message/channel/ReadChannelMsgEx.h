#pragma once

#include <common/net/message/channel/ReadChannelMsg.h>

class ReadChannelMsgEx : public ReadChannelMsg
{
   public:
      virtual bool processIncoming(ResponseContext& ctx);
};

