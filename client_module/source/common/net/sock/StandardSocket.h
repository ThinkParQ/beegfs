#ifndef OPEN_STANDARDSOCKET_H_
#define OPEN_STANDARDSOCKET_H_

#include <common/toolkit/StringTk.h>
#include <common/toolkit/Time.h>
#include <common/Common.h>
#include <common/net/sock/PooledSocket.h>


struct StandardSocket;
typedef struct StandardSocket StandardSocket;


__must_check bool StandardSocket_init(StandardSocket* this, int domain, int type,
   int protocol);
StandardSocket* StandardSocket_construct(int domain, int type, int protocol);
void _StandardSocket_uninit(Socket* this);

int StandardSocket_getSoRcvBuf(StandardSocket* this);
bool StandardSocket_setSoKeepAlive(StandardSocket* this, bool enable);
bool StandardSocket_setSoBroadcast(StandardSocket* this, bool enable);
bool StandardSocket_setSoRcvBuf(StandardSocket* this, int size);
bool StandardSocket_setTcpNoDelay(StandardSocket* this, bool enable);
bool StandardSocket_setTcpCork(StandardSocket* this, bool enable);

bool _StandardSocket_connectByIP(Socket* this, struct in6_addr ipaddress,
   unsigned short port);
bool _StandardSocket_bindToAddr(Socket* this, struct in6_addr ipaddress,
   unsigned short port);
bool _StandardSocket_listen(Socket* this);
bool _StandardSocket_shutdown(Socket* this);
bool _StandardSocket_shutdownAndRecvDisconnect(Socket* this, int timeoutMS);

ssize_t _StandardSocket_recvT(Socket* this, struct iov_iter* iter, int flags,
   int timeoutMS);
ssize_t _StandardSocket_sendto(Socket* this, struct iov_iter* iter, int flags,
   struct sockaddr_in6 *to);

ssize_t StandardSocket_recvfrom(StandardSocket* this, struct iov_iter* iter,
   int flags, struct sockaddr_in6 *from);
ssize_t StandardSocket_recvfromT(StandardSocket* this, struct iov_iter* iter,
   int flags, struct sockaddr_in6 *from, int timeoutMS);

bool _StandardSocket_initSock(StandardSocket* this, int domain, int type,
   int protocol);
void __StandardSocket_setAllocMode(StandardSocket* this, gfp_t flags);
int _StandardSocket_setsockopt(StandardSocket* this, int level, int optname, char* optval,
   int optlen);

// getters & setters

struct StandardSocket
{
   PooledSocket pooledSocket;
   struct socket* sock;
   int sockDomain;
};


#endif /*OPEN_STANDARDSOCKET_H_*/
