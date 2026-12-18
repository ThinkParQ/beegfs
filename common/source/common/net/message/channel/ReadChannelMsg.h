#pragma once

#include <common/net/message/NetMessage.h>
#include <common/toolkit/serialization/Serialization.h>

struct ReadChannelRequest
{
   uint64_t sessionId;
   uint32_t channelId;
   uint32_t readPos;
   uint32_t readSize;
   bool resync; // true if the reader is asking meta to resync (first contact or after desync)
};

class ReadChannelMsg :  public NetMessageSerdes<ReadChannelMsg>
{
   public:
      ReadChannelRequest readChannelRequest;

      ReadChannelMsg() : BaseType(NETMSGTYPE_ReadChannel),
         readChannelRequest{0, 0, 0, 0, false}
      {
      }

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         auto req = &obj->readChannelRequest;

         ctx
            % req->sessionId
            % req->channelId
            % req->readPos
            % req->readSize
            % req->resync;
      }
};
