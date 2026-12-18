#ifndef CLOSEFILERESPMSG_H_
#define CLOSEFILERESPMSG_H_

#include <common/net/message/PostOpIntMsg.h>


struct CloseFileRespMsg;
typedef struct CloseFileRespMsg CloseFileRespMsg;

static inline void CloseFileRespMsg_init(CloseFileRespMsg* this);

// getters & setters
static inline int CloseFileRespMsg_getValue(CloseFileRespMsg* this);

struct CloseFileRespMsg
{
   PostOpIntMsg postOpIntMsg;
};


void CloseFileRespMsg_init(CloseFileRespMsg* this)
{
   PostOpIntMsg_init( (PostOpIntMsg*)this, NETMSGTYPE_CloseFileResp);
}

int CloseFileRespMsg_getValue(CloseFileRespMsg* this)
{
   return PostOpIntMsg_getValue( (PostOpIntMsg*)this);
}


#endif /*CLOSEFILERESPMSG_H_*/
