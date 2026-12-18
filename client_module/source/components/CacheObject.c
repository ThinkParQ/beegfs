#include <linux/spinlock.h>
#include <common/Common.h>
#include "CacheObject.h"
#include "InvalReader.h"

bool CacheObject_subscribe(CacheObject *co, uint64_t version)
{
   BeeCacheSession *bcs;
   CacheId cid;
   uint64_t ver;
   bool ret = false;

   if (!co)
      return false;

   spin_lock(&co->stateLock);
   bcs = co->session;
   if (bcs)
      BeeCacheSession_get(bcs);
   cid = co->cacheId;
   ver = version ? version : (uint64_t) atomic64_read(&co->version);
   spin_unlock(&co->stateLock);

   if (!bcs)
      return false;

   /* Sleep-safe: no spinlock held. */
   ret = BeeCacheSession_subscribe(bcs, cid, ver);

   if (!ret) // subscription failed, nuke session
   {
      BeeCacheSession *oldSession = NULL;
      spin_lock(&co->stateLock);
      if (co->session == bcs)
      {
         oldSession = co->session;
         co->session = NULL;
      }
      spin_unlock(&co->stateLock);
      if (oldSession)
         BeeCacheSession_put(oldSession);
   }

   BeeCacheSession_put(bcs);
   return ret;
}
