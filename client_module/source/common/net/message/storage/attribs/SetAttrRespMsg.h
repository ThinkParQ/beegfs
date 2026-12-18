#ifndef SETATTRRESPMSG_H_
#define SETATTRRESPMSG_H_

#include <common/net/message/PostOpIntMsg.h>


struct SetAttrRespMsg;
typedef struct SetAttrRespMsg SetAttrRespMsg;

static inline void SetAttrRespMsg_init(SetAttrRespMsg* this);

// getters & setters
static inline int SetAttrRespMsg_getValue(SetAttrRespMsg* this);

struct SetAttrRespMsg
{
   PostOpIntMsg postOpIntMsg;
};


void SetAttrRespMsg_init(SetAttrRespMsg* this)
{
   PostOpIntMsg_init( (PostOpIntMsg*)this, NETMSGTYPE_SetAttrResp);
}

int SetAttrRespMsg_getValue(SetAttrRespMsg* this)
{
   return PostOpIntMsg_getValue( (PostOpIntMsg*)this);
}

#endif /*SETATTRRESPMSG_H_*/
