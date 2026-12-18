#pragma once

#include <common/net/message/PostOpIntMsg.h>

class RemoveXAttrRespMsg : public PostOpIntMsg
{
   public:
      RemoveXAttrRespMsg(int result) : PostOpIntMsg(NETMSGTYPE_RemoveXAttrResp, result) {}

      RemoveXAttrRespMsg() : PostOpIntMsg(NETMSGTYPE_RemoveXAttrResp) {}
};

