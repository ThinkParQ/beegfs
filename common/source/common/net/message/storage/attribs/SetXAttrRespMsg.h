#pragma once

#include <common/net/message/PostOpIntMsg.h>

class SetXAttrRespMsg : public PostOpIntMsg
{
   public:
      SetXAttrRespMsg(int result) : PostOpIntMsg(NETMSGTYPE_SetXAttrResp, result) {}

      SetXAttrRespMsg() : PostOpIntMsg(NETMSGTYPE_SetXAttrResp) {}
};

