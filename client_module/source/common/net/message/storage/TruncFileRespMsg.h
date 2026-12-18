#ifndef TRUNCFILERESPMSG_H_
#define TRUNCFILERESPMSG_H_

#include <common/net/message/PostOpIntMsg.h>


struct TruncFileRespMsg;
typedef struct TruncFileRespMsg TruncFileRespMsg;

static inline void TruncFileRespMsg_init(TruncFileRespMsg* this);

// getters & setters
static inline int TruncFileRespMsg_getValue(TruncFileRespMsg* this);

struct TruncFileRespMsg
{
   PostOpIntMsg postOpIntMsg;
};


void TruncFileRespMsg_init(TruncFileRespMsg* this)
{
   PostOpIntMsg_init( (PostOpIntMsg*)this, NETMSGTYPE_TruncFileResp);
}

int TruncFileRespMsg_getValue(TruncFileRespMsg* this)
{
   return PostOpIntMsg_getValue( (PostOpIntMsg*)this);
}



#endif /*TRUNCFILERESPMSG_H_*/
