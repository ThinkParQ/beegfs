#ifndef COMPONENTS_CACHEOBJECT_H_
#define COMPONENTS_CACHEOBJECT_H_

#include <linux/rcupdate.h>
#include <linux/rhashtable-types.h>
#include <linux/spinlock.h>
#include <common/storage/CacheId.h>
#include <components/InvalReader.h>

typedef struct BeeCacheSession BeeCacheSession;
typedef struct CacheRegistry  CacheRegistry;

/*
 * Per-subscription state on the client side. One CacheObject per subscribed
 * kind object (FhgfsInode, struct dentry, ...). Lifetime is tied to the
 * underlying VFS object, NOT to invalidation events — invalidation only
 * flips `valid`, it does not remove the CacheObject from the CacheRegistry.
 *
 * Fields:
 *   rhtNode  - rhashtable linkage; owned by CacheRegistry.
 *   cacheId - registry key. Mutated only during re-key (see CacheRegistry_rekey), which
 *              is serialised by the registry's per-bucket write lock.
 *   session  - reference held to the parent BeeCacheSession; NULL after
 *              the kind object drops its own reference during teardown.
 *   stateLock - Serialises writers that mutate the mutable per-co state
 *              (session, version, valid). Readers of valid use acquire-load;
 *              readers of version use atomic64_read; readers of session use
 *              READ_ONCE under rcu_read_lock(). CacheObject_invalidate takes
 *              this lock; updateCacheObjectFromRPC's version/valid writes
 *              must also take it. Lock-ordering: outer kind-object lock
 *              (entryInfoWriteLock for inodes, no outer lock for dentries)
 *              is taken before stateLock when both are needed.
 *   valid    - store-release/load-acquire flag, matching the semantics used
 *              by BeeCacheSession.valid. Writes guarded by stateLock.
 *   version  - InvalWatch version of the attrs currently applied; 0 means
 *              unversioned. Only meaningful within the current cache session;
 *              reset to 0 whenever that advances (a stale high number from an
 *              old sequence space would otherwise reject correct fresh data).
 *              atomic64 so readers (e.g. _tryApplyStatData) see tear-free
 *              values; writers hold stateLock to serialise the monotonic
 *              compare-and-set against concurrent invalidations.
 *   kindObj  - weak pointer to the owning FhgfsInode / struct dentry / ....
 *              Not dereferenced by CacheRegistry; used by the kind-specific
 *              lookup path.
 *   registry - Back-pointer to the owning registry. Set at allocation time
 *              so that the kind object's eviction hook can unregister without
 *              having to look up the owning meta separately. NULLed by
 *              CacheRegistry_destroy if the registry is torn
 *              down before the kind object — eviction hooks NULL-check this
 *              and skip CacheRegistry_remove in that case.
 *   rcuHead  - For kfree_rcu-based release: the CacheObject must survive until any
 *              concurrent rhashtable lookup that started before CacheRegistry_remove
 *              completes, i.e. across one RCU grace period.
 */
typedef struct CacheObject CacheObject;
struct CacheObject
{
   struct rhash_head rhtNode;
   CacheId          cacheId;
   BeeCacheSession  *session;
   spinlock_t        stateLock;
   bool              valid;
   atomic64_t       version;
   void             *kindObj;
   CacheRegistry    *registry;
   struct rcu_head   rcuHead;
};

/*
 * NULL-safe. Returns false if `co` is NULL (i.e. no active subscription for
 * this kind object), true if the local `valid` flag is set. Session-level
 * epoch check must be performed separately via BeeCacheSession_checkValid
 * on co->session — kept out of this inline so the caller can order the
 * two checks explicitly.
 */
static inline bool CacheObject_isValid(CacheObject *co)
{
   if (!co)
      return false;
   return smp_load_acquire(&co->valid);
}

/*
 * Snapshot of a CacheObject for data cached apart from the stat data (e.g. an xattr), whose
 * `valid` the CacheObject doesn't cover. 
 */
typedef struct CacheStamp
{
   CacheId cacheId;       // co->cacheId when taken
   uint64_t version;      // co->version when taken
   uint64_t sessionEpoch; // co->session epoch when taken
} CacheStamp;

/*
 * Snapshot co (cacheId, version, session epoch) before fetching the ACL;
 * CacheObject_isStampCurrent() compares against it later.
 *
 * Lock-free (not stateLock): runs on the permission hot path, where a per-inode lock would
 * serialize every check on a busy dir. rcu_read_lock() only keeps co->session (kfree_rcu'd) alive
 * while we read its epoch - a writer may still swap co->session; we just read the pointer once. We
 * can't hold rcu across the (sleeping) fetch, so snapshot now, compare later.
 * Stores the session's own epoch, not the global one, so the compare matches.
 */
static inline void CacheObject_takeStamp(CacheObject *co, CacheStamp *outStamp)
{
   BeeCacheSession *session;

   outStamp->cacheId = co ? READ_ONCE(co->cacheId) : CACHE_ID_NONE;
   outStamp->version = co ? (uint64_t) atomic64_read(&co->version) : 0;

   rcu_read_lock();
   session = co ? READ_ONCE(co->session) : NULL;
   outStamp->sessionEpoch = session ? BeeCacheSession_getEpoch(session) : 0;
   rcu_read_unlock();
}

/*
 * True if co still matches the stamp: same session (by epoch), same cacheId, version not advanced.
 *
 * Lock-free; caller holds rcu_read_lock() so co->session is safe to deref. A concurrent session
 * swap is still caught: the old session fails BeeCacheSession_checkValid(), the new one fails the
 * BeeCacheSession_getEpoch() <= stamp->sessionEpoch check. && short-circuits before version, so a
 * swap can't look fresh; version is read atomically (racing bump seen at worst one lookup late).
 */
static inline bool CacheObject_isStampCurrent(CacheObject *co, const CacheStamp *stamp)
{
   BeeCacheSession *session;

   if (!co)
      return false;

   session = READ_ONCE(co->session);
   return session && BeeCacheSession_checkValid(session)
      && BeeCacheSession_getEpoch(session) <= stamp->sessionEpoch
      && READ_ONCE(co->cacheId) == stamp->cacheId
      && stamp->version >= (uint64_t) atomic64_read(&co->version);
}

/*
 * NULL-safe. Store-release semantics matching BeeCacheSession.valid. Called
 * from InvalReader dispatch (stream events) and from local self-mutations
 * (FhgfsInode_invalidateCache). Both the version-advance and the valid-flip
 * happen under stateLock, so the compound op is atomic w.r.t. concurrent
 * updateCacheObjectFromRPC writers (which also take stateLock around their
 * version/valid writes). Without that, two interleaving writers could
 * leave the pair in an inconsistent "stale version + valid=true" state.
 *
 * Advances co->version to the invalidation's version (when strictly newer),
 * so a slow in-flight RPC response carrying the pre-invalidation version is
 * rejected by updateCacheObjectFromRPC's tryApply check instead of reviving
 * the valid flag. version == 0 means unversioned — invalidate unconditionally
 * without touching the stored version.
 */
static inline void CacheObject_invalidate(CacheObject *co, uint64_t version)
{
   if (!co)
      return;

   spin_lock(&co->stateLock);
   if (version == 0)
   {
      /* Unconditional invalidate; don't touch version. */
      smp_store_release(&co->valid, false);
   }
   else
   {
      uint64_t stored = (uint64_t) atomic64_read(&co->version);
      if (version > stored)
      {
         atomic64_set(&co->version, version);
         smp_store_release(&co->valid, false);
      }
   }
   spin_unlock(&co->stateLock);
}


/*
 * Subscribe a CacheObject's cacheId and version to its BeeCacheSession.
 * Returns false if subscription fails or is not possible.
 */
bool CacheObject_subscribe(CacheObject *co, uint64_t version);

#endif /* COMPONENTS_CACHEOBJECT_H_ */
