#pragma once

#include <common/net/message/NetMessage.h>
#include <common/storage/StorageErrors.h>

struct WriteChannelResponse
{
   FhgfsOpsErr result;
   uint64_t windowLen;
};

class WriteChannelRespMsg : public NetMessageSerdes<WriteChannelRespMsg>
{
   public:
      WriteChannelResponse writeChannelResponse;

      WriteChannelRespMsg() : BaseType(NETMSGTYPE_WriteChannelResp),
         writeChannelResponse{FhgfsOpsErr_INTERNAL, 0}
      {
      }

      WriteChannelRespMsg(WriteChannelResponse writeChannelResponse) :
         BaseType(NETMSGTYPE_WriteChannelResp), writeChannelResponse(writeChannelResponse)
      {
      }

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         auto resp = &obj->writeChannelResponse;

         ctx
            % serdes::as<uint32_t>(resp->result)
            % resp->windowLen;
      }
};
