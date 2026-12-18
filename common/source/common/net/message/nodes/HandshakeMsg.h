#pragma once

#include <common/net/message/NetMessage.h>
#include <common/toolkit/serialization/Serialization.h>

// Compat feature flags carried in the NetMessage header (msgCompatFeatureFlags).
// Unknown flags are silently ignored by older peers, so setting these is safe
// against unknown-version metas.
//
// CLIENT_SUPPORTS_INVAL_V2: client speaks the 8-byte CacheId invalidation
// protocol (kind-partitioned handles; dentry watches). A meta that also
// supports v2 acks via HANDSHAKERESPMSG_COMPATFLAG_SERVER_SUPPORTS_INVAL_V2.
#define HANDSHAKEMSG_COMPATFLAG_CLIENT_SUPPORTS_INVAL_V2     0x01

class HandshakeMsg :  public NetMessageSerdes<HandshakeMsg>
{
   public:
      HandshakeMsg(uint32_t clientID) :
         BaseType(NETMSGTYPE_Handshake)
      {
         this->clientID = clientID;
      }

      HandshakeMsg() : BaseType(NETMSGTYPE_Handshake)
      {
      }

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         ctx
            % obj->clientID;
      }

   private:
      uint32_t clientID;

   public:
      uint32_t getClientID() const
      {
         return clientID;
      }

};

