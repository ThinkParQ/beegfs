#pragma once

#include <common/net/message/PostOpIntMsg.h>

class UnlinkFileRespMsg : public PostOpIntMsg
{
   public:
      UnlinkFileRespMsg(int result) : PostOpIntMsg(NETMSGTYPE_UnlinkFileResp, result)
      {
      }

      UnlinkFileRespMsg() : PostOpIntMsg(NETMSGTYPE_UnlinkFileResp)
      {
      }
};

