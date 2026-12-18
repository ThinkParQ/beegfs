#ifndef UNLINKFILERESPMSG_H_
#define UNLINKFILERESPMSG_H_

#include <common/net/message/PostOpIntMsg.h>


struct UnlinkFileRespMsg;
typedef struct UnlinkFileRespMsg UnlinkFileRespMsg;

static inline void UnlinkFileRespMsg_init(UnlinkFileRespMsg* this);

// getters & setters
static inline int UnlinkFileRespMsg_getValue(UnlinkFileRespMsg* this);

struct UnlinkFileRespMsg
{
   PostOpIntMsg postOpIntMsg;
};


void UnlinkFileRespMsg_init(UnlinkFileRespMsg* this)
{
   PostOpIntMsg_init( (PostOpIntMsg*)this, NETMSGTYPE_UnlinkFileResp);
}

int UnlinkFileRespMsg_getValue(UnlinkFileRespMsg* this)
{
   return PostOpIntMsg_getValue( (PostOpIntMsg*)this);
}



#endif /*UNLINKFILERESPMSG_H_*/
