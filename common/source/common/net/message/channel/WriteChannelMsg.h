#pragma once

#include <common/net/message/NetMessage.h>
#include <common/toolkit/serialization/Serialization.h>

struct WriteChannelRequest
{
   uint64_t sessionId;
   uint32_t channelId;
   uint32_t payloadLen;
   const char* payload;
};

class WriteChannelMsg : public NetMessageSerdes<WriteChannelMsg>
{
   public:
      WriteChannelRequest writeChannelRequest;

      WriteChannelMsg() : BaseType(NETMSGTYPE_WriteChannel),
         writeChannelRequest{0, 0, 0, NULL}
      {
      }

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         auto req = &obj->writeChannelRequest;

         ctx
            % req->sessionId
            % req->channelId
            % req->payloadLen
            % serdes::rawBlock(req->payload, req->payloadLen);
      }
};
