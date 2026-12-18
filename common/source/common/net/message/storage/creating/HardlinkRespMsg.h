#pragma once

#include <common/net/message/PostOpIntMsg.h>

class HardlinkRespMsg : public PostOpIntMsg
{
   public:
      HardlinkRespMsg(int result) : PostOpIntMsg(NETMSGTYPE_HardlinkResp, result)
      {
      }

      HardlinkRespMsg() : PostOpIntMsg(NETMSGTYPE_HardlinkResp)
      {
      }

      // getters & setters
      FhgfsOpsErr getResult()
      {
         return (FhgfsOpsErr)getValue();
      }
};


