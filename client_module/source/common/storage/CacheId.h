#ifndef COMMON_STORAGE_CACHEID_H_
#define COMMON_STORAGE_CACHEID_H_

#include <linux/types.h>

// Opaque cache-invalidation handle minted by the meta and echoed on the
// invalidation stream. Wire-compatible mirror of the meta-side CacheId
// declared in meta/source/components/InvalWatch.h; the 4-bit kind partition
// and 60-bit sub-ID layout must stay in sync.
//
// Value 0 is reserved as "no subscription" — a response's cacheId is 0
// when the meta refused the subscription (cap hit, allocation failure,
// unknown watcher, or watcher didn't negotiate v2 in the handshake).
typedef uint64_t CacheId;

#define CACHE_ID_NONE ((CacheId)0)

/**
 * Mirror TargetKinds from meta's InvalWatch.h
 * This must kept in sync manually and is for sure a code smell.
 * We should do better e.g place this kind of definition at a central place under common/
 */
#define CACHE_ID_KIND_SHIFT   60
#define CACHE_ID_KIND_NONE    0x0
#define CACHE_ID_KIND_INODE   0x1
#define CACHE_ID_KIND_DENTRY  0x2
/* 0x3 = DIRLIST (future); 0x4..0xF reserved. */

static inline unsigned CacheId_getKind(CacheId id)
{
   return (unsigned) ((id >> CACHE_ID_KIND_SHIFT) & 0xFULL);
}

#endif /* COMMON_STORAGE_CACHEID_H_ */
