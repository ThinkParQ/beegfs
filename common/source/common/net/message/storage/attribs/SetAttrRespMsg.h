#pragma once

#include <common/net/message/PostOpIntMsg.h>

class SetAttrRespMsg : public PostOpIntMsg
{
   public:
      SetAttrRespMsg(int result) : PostOpIntMsg(NETMSGTYPE_SetAttrResp, result)
      {
      }

      SetAttrRespMsg() : PostOpIntMsg(NETMSGTYPE_SetAttrResp)
      {
      }
};

