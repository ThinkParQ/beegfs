#ifndef COMMON_STORAGE_CACHEOBJECTMETADATA_H_
#define COMMON_STORAGE_CACHEOBJECTMETADATA_H_

#include <common/storage/CacheId.h>
#include <common/toolkit/Serialization.h>

/*
 * A cached object's identity and version as the meta reported them. They always go together: the
 * version is only comparable within the target the CacheId names. Mirrors the meta's
 * CacheObjectMetadata.
 */
typedef struct CacheObjectMetadata
{
   CacheId cacheId; // CACHE_ID_NONE if the response carried none
   uint64_t version;
   uint64_t sessionEpoch; // not on the wire: snapshot taken before the RPC
} CacheObjectMetadata;

static inline bool CacheObjectMetadata_deserialize(DeserializeCtx* ctx,
   CacheObjectMetadata* outThis)
{
   return Serialization_deserializeUInt64(ctx, &outThis->cacheId)
      && Serialization_deserializeUInt64(ctx, &outThis->version);
}

#endif /* COMMON_STORAGE_CACHEOBJECTMETADATA_H_ */
