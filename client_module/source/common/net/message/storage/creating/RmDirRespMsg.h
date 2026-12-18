#ifndef RMDIRRESPMSG_H_
#define RMDIRRESPMSG_H_

#include <common/net/message/PostOpIntMsg.h>


struct RmDirRespMsg;
typedef struct RmDirRespMsg RmDirRespMsg;

static inline void RmDirRespMsg_init(RmDirRespMsg* this);

// getters & setters
static inline int RmDirRespMsg_getValue(RmDirRespMsg* this);

struct RmDirRespMsg
{
   PostOpIntMsg postOpIntMsg;
};


void RmDirRespMsg_init(RmDirRespMsg* this)
{
   PostOpIntMsg_init( (PostOpIntMsg*)this, NETMSGTYPE_RmDirResp);
}

int RmDirRespMsg_getValue(RmDirRespMsg* this)
{
   return PostOpIntMsg_getValue( (PostOpIntMsg*)this);
}



#endif /*RMDIRRESPMSG_H_*/
