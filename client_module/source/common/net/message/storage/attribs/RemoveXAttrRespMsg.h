#ifndef  REMOVEXATTRRESPMSG_H_
#define  REMOVEXATTRRESPMSG_H_

#include <common/net/message/PostOpIntMsg.h>

struct RemoveXAttrRespMsg;
typedef struct RemoveXAttrRespMsg RemoveXAttrRespMsg;

static inline void RemoveXAttrRespMsg_init(RemoveXAttrRespMsg* this);

struct RemoveXAttrRespMsg
{
   PostOpIntMsg postOpIntMsg;
};

void RemoveXAttrRespMsg_init(RemoveXAttrRespMsg* this)
{
   PostOpIntMsg_init( (PostOpIntMsg*)this, NETMSGTYPE_RemoveXAttrResp);
}

// getters & setters
static inline int RemoveXAttrRespMsg_getValue(RemoveXAttrRespMsg* this)
{
   return PostOpIntMsg_getValue( (PostOpIntMsg*)this);
}

#endif /*REMOVEXATTRRESPMSG_H_*/
