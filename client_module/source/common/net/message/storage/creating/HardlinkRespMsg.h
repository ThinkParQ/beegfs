#ifndef HARDLINKRESPMSG_H_
#define HARDLINKRESPMSG_H_

#include <common/net/message/PostOpIntMsg.h>


struct HardlinkRespMsg;
typedef struct HardlinkRespMsg HardlinkRespMsg;

static inline void HardlinkRespMsg_init(HardlinkRespMsg* this);

// getters & setters
static inline int HardlinkRespMsg_getValue(HardlinkRespMsg* this);

struct HardlinkRespMsg
{
   PostOpIntMsg postOpIntMsg;
};


void HardlinkRespMsg_init(HardlinkRespMsg* this)
{
   PostOpIntMsg_init( (PostOpIntMsg*)this, NETMSGTYPE_HardlinkResp);
}

int HardlinkRespMsg_getValue(HardlinkRespMsg* this)
{
   return PostOpIntMsg_getValue( (PostOpIntMsg*)this);
}


#endif /*HARDLINKRESPMSG_H_*/
