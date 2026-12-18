#pragma once

#include <common/net/message/storage/quota/GetQuotaInfoMsg.h>

class GetQuotaInfoMsgEx : public GetQuotaInfoMsg
{
   public:
      virtual bool processIncoming(ResponseContext& ctx);
};

