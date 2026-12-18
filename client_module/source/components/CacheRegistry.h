#ifndef COMPONENTS_CACHEREGISTRY_H_
#define COMPONENTS_CACHEREGISTRY_H_

#include <linux/rhashtable.h>
#include <common/storage/CacheId.h>
#include <common/nodes/NumNodeID.h>
#include "CacheObject.h"

typedef struct InvalReader InvalReader;

/*
 * Per-meta-node registry mapping CacheId -> CacheObject*.
 *
 * One instance per InvalReaderPerMeta (mirrors BeeCacheHub scoping). The
 * registry stores weak pointers via the rhashtable's rhash_head linkage; it
 * does not own the CacheObjects — the kind object (FhgfsInode, dentry, ...)
 * that installed the CacheObject is responsible for freeing it on its own
 * eviction, after first calling CacheRegistry_remove().
 *
 * Concurrency:
 *   Lookup       - lock-free, RCU-protected. Caller must hold rcu_read_lock().
 *   Insert/remove/rekey - per-bucket write lock via rhashtable primitives;
 *                  safe against concurrent lookups.
 *   Destroy      - final teardown; caller guarantees no concurrent access.
 *
 * See proposal-generic-cache-invalidation.md §5.2.
 */
typedef struct CacheRegistry CacheRegistry;
struct CacheRegistry
{
   struct rhashtable table;
   bool initialized;
};

/*
 * Initialise the registry. Returns true on success; false on OOM or
 * rhashtable-init failure.
 */
bool CacheRegistry_init(CacheRegistry* this);

/*
 * Destroy the registry. Caller guarantees no in-flight lookups and no
 * remaining CacheObjects in the table (they must have been removed by their
 * owner during eviction). Safe to call on an uninitialised registry.
 */
void CacheRegistry_destroy(CacheRegistry* this);

/*
 * Insert `co` under co->cacheId. Fails with -EEXIST if a CacheObject with
 * this key is already registered — callers should treat that as a bug.
 * On success, `co` is discoverable via CacheRegistry_lookup until removed.
 */
int CacheRegistry_insert(CacheRegistry* this, CacheObject* co);

/*
 * Remove `co` from the registry by pointer. Uses RCU-safe removal so a
 * concurrent lookup either sees the CacheObject or misses cleanly. The
 * caller must not free `co` until after an RCU grace period (kfree_rcu or
 * synchronize_rcu).
 * Returns 0 on success, -ENOENT if `co` was already removed.
 */
int CacheRegistry_remove(CacheRegistry* this, CacheObject* co);

/*
 * Look up by CacheId. Returns NULL if not present. Caller must be inside
 * an rcu_read_lock() critical section for the pointer to remain valid.
 */
CacheObject* CacheRegistry_lookup(CacheRegistry* this, CacheId cid);

/*
 * Re-key `co` to `newCid`. Used when the meta LRU-evicted its
 * CacheTarget and a subsequent subscribing RPC returned a fresh CacheId
 * for the same underlying kind object. Atomic remove-under-old-key +
 * update co->cacheId + insert-under-new-key.
 * Returns 0 on success, -EEXIST if newCid already collides (bug),
 * -ENOENT if `co` wasn't in the registry to begin with.
 */
int CacheRegistry_rekey(CacheRegistry* this, CacheObject* co, CacheId newCid);


/*
 * Convenience: get the CacheRegistry for the given meta node ID, or NULL
 * if no InvalReaderPerMeta exists for it. Mirrors the shape of
 * BeeCacheSession_getForNode.
 */
CacheRegistry* CacheRegistry_getForNode(InvalReader* inval, NumNodeID nodeID);

#endif /* COMPONENTS_CACHEREGISTRY_H_ */
