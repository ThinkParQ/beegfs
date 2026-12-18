#ifndef HANDSHAKEMSG_H_
#define HANDSHAKEMSG_H_

#include <common/net/message/NetMessage.h>
#include <common/nodes/NumNodeID.h>

// Compat feature flags carried in the NetMessage header (msgCompatFeatureFlags).
// Unknown flags are silently ignored by older peers.
//
// CLIENT_SUPPORTS_INVAL_V2: client speaks the 8-byte CacheId invalidation
// protocol (kind-partitioned handles; dentry watches). A v2-capable meta acks
// via HANDSHAKERESPMSG_COMPATFLAG_SERVER_SUPPORTS_INVAL_V2.
#define HANDSHAKEMSG_COMPATFLAG_CLIENT_SUPPORTS_INVAL_V2     0x01

typedef struct HandshakeMsg HandshakeMsg;
struct HandshakeMsg
{
   NetMessage netMessage;
   NumNodeID clientID; // clientID to identify ourselves
};

void HandshakeMsg_serializePayload(NetMessage* this, SerializeCtx* ctx);
void HandshakeMsg_initFromClientID(HandshakeMsg* this, NumNodeID clientID);

#endif /*HANDSHAKEMSG_H_*/
