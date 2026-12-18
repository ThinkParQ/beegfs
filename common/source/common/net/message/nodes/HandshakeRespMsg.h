#pragma once

#include <common/net/message/NetMessage.h>
#include <common/toolkit/serialization/Serialization.h>
#include <common/storage/StorageErrors.h>

// Compat feature flags carried in the NetMessage header (msgCompatFeatureFlags).
// See HandshakeMsg.h for the paired client-side flag.
//
// SERVER_SUPPORTS_INVAL_V2: meta acks that it will serve the 8-byte CacheId
// invalidation protocol to this client. Only set when the client advertised
// CLIENT_SUPPORTS_INVAL_V2 AND meta supports v2 in its build.
#define HANDSHAKERESPMSG_COMPATFLAG_SERVER_SUPPORTS_INVAL_V2 0x01

class HandshakeRespMsg : public NetMessageSerdes<HandshakeRespMsg>
{
   public:
      HandshakeRespMsg(FhgfsOpsErr result) :
         BaseType(NETMSGTYPE_HandshakeResp), result(result) {}

      HandshakeRespMsg() : BaseType(NETMSGTYPE_HandshakeResp) {}

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx % obj->result;
      }

   private:
      FhgfsOpsErr result{FhgfsOpsErr_INTERNAL};

   public:
      FhgfsOpsErr getResult() const { return result; }
};
