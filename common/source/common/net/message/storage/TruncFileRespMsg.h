#pragma once

#include <common/net/message/PostOpIntMsg.h>


class TruncFileRespMsg : public PostOpIntMsg
{
   public:
      TruncFileRespMsg(int result) : PostOpIntMsg(NETMSGTYPE_TruncFileResp, result)
      {
      }

      TruncFileRespMsg() : PostOpIntMsg(NETMSGTYPE_TruncFileResp)
      {
      }
};

