#ifndef HANDSHAKERESPMSG_H_
#define HANDSHAKERESPMSG_H_

#include <common/net/message/NetMessage.h>

// Compat feature flags carried in the NetMessage header (msgCompatFeatureFlags).
// See HandshakeMsg.h for the paired client-side flag.
//
// SERVER_SUPPORTS_INVAL_V2: meta acks that it will serve the 8-byte CacheId
// invalidation protocol to this client. Only set when the client advertised
// CLIENT_SUPPORTS_INVAL_V2 AND meta supports v2 in its build.
#define HANDSHAKERESPMSG_COMPATFLAG_SERVER_SUPPORTS_INVAL_V2 0x01

typedef struct HandshakeRespMsg HandshakeRespMsg;
struct HandshakeRespMsg
{
   NetMessage netMessage;
   int result;
};

extern const struct NetMessageOps HandshakeRespMsg_Ops;

static inline void HandshakeRespMsg_init(HandshakeRespMsg* this)
{
   NetMessage_init(&this->netMessage, NETMSGTYPE_HandshakeResp, &HandshakeRespMsg_Ops);
}

static inline int HandshakeRespMsg_getResult(HandshakeRespMsg* this)
{
   return this->result;
}

#endif /*HANDSHAKERESPMSG_H_*/
