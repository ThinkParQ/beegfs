#pragma once

#include <common/net/message/PostOpIntMsg.h>

class CloseFileRespMsg : public PostOpIntMsg
{
   public:
      CloseFileRespMsg(int result) : PostOpIntMsg(NETMSGTYPE_CloseFileResp, result)
      {
      }

      CloseFileRespMsg() : PostOpIntMsg(NETMSGTYPE_CloseFileResp)
      {
      }
};

