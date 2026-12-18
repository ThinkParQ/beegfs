#pragma once

#include <common/storage/CacheId.h>

// A cached object's identity and version (client meta caching). They always go together: the
// version is only comparable within the target the CacheId names.
struct CacheObjectMetadata
{
   CacheId cacheId = CACHE_ID_NONE;
   uint64_t version = 0;

   template<typename This, typename Ctx>
   static void serialize(This obj, Ctx& ctx)
   {
      ctx
         % obj->cacheId
         % obj->version;
   }
};
