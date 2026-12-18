#ifndef SETXATTRRESPMSG_H_
#define SETXATTRRESPMSG_H_

#include <common/net/message/PostOpIntMsg.h>

struct SetXAttrRespMsg;
typedef struct SetXAttrRespMsg SetXAttrRespMsg;

static inline void SetXAttrRespMsg_init(SetXAttrRespMsg* this);

struct SetXAttrRespMsg
{
   PostOpIntMsg postOpIntMsg;
};

void SetXAttrRespMsg_init(SetXAttrRespMsg* this)
{
   PostOpIntMsg_init( (PostOpIntMsg*)this, NETMSGTYPE_SetXAttrResp);
}

// getters & setters
static inline int SetXAttrRespMsg_getValue(SetXAttrRespMsg* this)
{
   return PostOpIntMsg_getValue( (PostOpIntMsg*)this);
}

#endif /*SETXATTRRESPMSG_H_*/
