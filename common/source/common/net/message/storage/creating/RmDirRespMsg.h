#pragma once

#include <common/net/message/PostOpIntMsg.h>

class RmDirRespMsg : public PostOpIntMsg
{
   public:
      RmDirRespMsg(int result) : PostOpIntMsg(NETMSGTYPE_RmDirResp, result)
      {
      }

      RmDirRespMsg() : PostOpIntMsg(NETMSGTYPE_RmDirResp)
      {
      }
};

