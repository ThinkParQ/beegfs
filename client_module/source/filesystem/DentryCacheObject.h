#ifndef DENTRYCACHEOBJECT_H_
#define DENTRYCACHEOBJECT_H_

#include <linux/dcache.h>
#include <linux/compiler.h>
#include <linux/rcupdate.h>
#include <app/App.h>
#include <common/storage/CacheId.h>
#include <components/CacheObject.h>
#include <components/InvalReader.h>

/*
 * Dentry-side for the generic CacheObject.
 * `dentry->d_fsdata` stores a pointer to the (DENTRY-kind) CacheObject that
 * watches the (parent, name) binding. NULL means no subscription — either the
 * meta doesn't support v2 dentry watches or the subscribing RPC hasn't been
 * issued for this dentry yet.
 */

/*
 * Apply a CacheId minted for this dentry by a subscribing RPC response
 * (currently LookupIntent SUCCESS). Handles:
 *
 *  - newCid == CACHE_ID_NONE: no-op. Any existing CacheObject stays as-is.
 *  - d_fsdata == NULL: allocate a CacheObject, register in the parent
 *    inode's owning meta's CacheRegistry, install via cmpxchg on d_fsdata.
 *  - d_fsdata->cacheId == newCid, same registry: mark valid (re-subscribe).
 *  - Any other case (different CacheId or different registry — LRU
 *    re-mint on the same meta, or buddy-mirror primary flip): replace with
 *    a fresh CacheObject and kfree_rcu the old one.
 *
 * Owning meta is derived from the parent dentry's inode.entryInfo.owner. If
 * the parent isn't reachable (root dentry) or the meta thread hasn't
 * started, the update is silently skipped — the next subscribing RPC
 * will retry.
 *
 * Safe to call with dentry == NULL (no-op); mirrors the FhgfsInode helper
 * so caller sites stay symmetric.
 */
void Dentry_updateCacheObjectFromRPC(struct dentry* dentry, App* app,
   CacheId newCid, uint64_t newVersion, uint64_t sessionEpoch);

/*
 * Called from .d_release. Detach and free the CacheObject held on d_fsdata.
 * Safe on NULL d_fsdata.
 */
void Dentry_releaseCacheObject(struct dentry* dentry);

/*
 * Detach and free the CacheObject bound to `dentry`, if any, before a local
 * mutation (rename/unlink/rmdir) rebinds or removes the (parent, name)
 * binding it was minted for. Prevents:
 *   - self-invalidation: the client's own mutation triggers a meta
 *     invalidation that comes back on its own stream — without detach, the
 *     valid bit on the just-renamed dentry's CacheObject would flip.
 *   - wrong-object invalidation: if the old CacheId is later delivered
 *     because another client re-created the old binding, the naive
 *     dispatch would clear the valid bit on the moved dentry.
 * See proposal §9. Idempotent; safe on NULL dentry or NULL d_fsdata.
 */
static inline void Dentry_detachCacheObjectForMutation(struct dentry* dentry)
{
   if (dentry)
      Dentry_releaseCacheObject(dentry);
}

/*
 * Check if a dentry cache object is valid.
 * Returns:
 *   - true  if the CacheObject is present AND `valid` is set AND
 *           co->session is valid.
 *   - false otherwise
 */
static inline bool Dentry_cacheObjectSaysValid(struct dentry* dentry)
{
   CacheObject* co;
   BeeCacheSession* session;
   bool valid;
   if (!dentry)
      return false;
   rcu_read_lock();
   co = (CacheObject*) READ_ONCE(dentry->d_fsdata);
   if (!co)
   {
      rcu_read_unlock();
      return false;
   }
   if (!smp_load_acquire(&co->valid))
   {
      rcu_read_unlock();
      return false;
   }
   session = READ_ONCE(co->session);
   if (!session)
   {
      rcu_read_unlock();
      return false;
   }
   valid = BeeCacheSession_checkValid(session);
   rcu_read_unlock();
   return valid;
}

#endif /* DENTRYCACHEOBJECT_H_ */
