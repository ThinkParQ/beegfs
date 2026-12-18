#ifndef NETMESSAGEFACTORY_H_
#define NETMESSAGEFACTORY_H_

#include <common/Common.h>
#include <common/net/message/NetMessage.h>

NetMessage* NetMessageFactory_createFromBuf(App* app, char* recvBuf, size_t bufLen);
bool NetMessageFactory_deserializeFromBuf(App* app, char* recvBuf, size_t bufLen,
   NetMessage* outMsg, unsigned short expectedMsgType);
NetMessage* NetMessageFactory_createFromMsgType(unsigned short msgType);

#endif /*NETMESSAGEFACTORY_H_*/
