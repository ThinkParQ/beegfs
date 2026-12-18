#include <linux/errno.h>
#include <linux/rhashtable.h>
#include <linux/compiler.h>
#include <asm/bug.h>
#include <common/Common.h>
#include "CacheRegistry.h"
#include "InvalReader.h"

/*
 * rhashtable parameters. Key is the full 8-byte CacheId (top 4 bits are
 * the kind partition — see meta InvalWatch.h §3). Since kind is part of the
 * key, entries from different kinds live in the same table with no
 * ambiguity, per proposal §5.2.
 */
static const struct rhashtable_params CacheRegistry_rhtParams = {
   .head_offset      = offsetof(CacheObject, rhtNode),
   .key_offset       = offsetof(CacheObject, cacheId),
   .key_len          = sizeof(CacheId),
   .automatic_shrinking = true,
};

bool CacheRegistry_init(CacheRegistry* this)
{
   int ret;
   this->initialized = false;
   ret = rhashtable_init(&this->table, &CacheRegistry_rhtParams);
   if (ret)
      return false;
   this->initialized = true;
   return true;
}

/*
 * rhashtable_free_and_destroy walk callback. Orphans each surviving
 * CacheObject by NULLing its registry back-pointer, so the kind object's
 * eventual .d_release / destroyUninit skips CacheRegistry_remove on this
 * about-to-be-freed table.
 *
 * We do NOT free co here — it stays owned by its kind object and is
 * released via kfree_rcu when the kind object itself is destroyed. Under
 * correct shutdown ordering (VFS eviction runs before InvalReader
 * teardown) this callback is never invoked; WARN_ON_ONCE fires the first
 * time it is, so an ordering regression shows up in dmesg.
 */
static void __CacheRegistry_orphanEntry(void *ptr, void *arg)
{
   CacheObject *co = (CacheObject *) ptr;
   IGNORE_UNUSED_VARIABLE(arg);
   WARN_ON_ONCE(1);
   WRITE_ONCE(co->registry, NULL);
}

void CacheRegistry_destroy(CacheRegistry* this)
{
   if (!this->initialized)
      return;
   /* Fail-safe: any CacheObject still registered when the registry is torn
    * down gets its back-pointer NULLed so the kind object's later
    * teardown doesn't touch freed memory. Under the documented lifetime
    * invariant (all kind objects evict before the InvalReader is destroyed)
    * no entries remain here — the WARN_ON_ONCE inside the callback fires
    * if that invariant is ever violated. */
   rhashtable_free_and_destroy(&this->table, __CacheRegistry_orphanEntry, NULL);
   this->initialized = false;
}

int CacheRegistry_insert(CacheRegistry* this, CacheObject* co)
{
   return rhashtable_lookup_insert_fast(&this->table, &co->rhtNode,
      CacheRegistry_rhtParams);
}

int CacheRegistry_remove(CacheRegistry* this, CacheObject* co)
{
   return rhashtable_remove_fast(&this->table, &co->rhtNode,
      CacheRegistry_rhtParams);
}

CacheObject* CacheRegistry_lookup(CacheRegistry* this, CacheId cid)
{
   return rhashtable_lookup_fast(&this->table, &cid,
      CacheRegistry_rhtParams);
}

/*
 * Re-key an already-registered CacheObject under a new CacheId. Used when the
 * meta LRU-evicted its CacheTarget between subscribes and minted a fresh
 * CacheId for the same (kind, natural-key).
 *
 * Race window: rhashtable stores each entry via one embedded rhash_head, so
 * co cannot be indexed under two keys at once — remove-then-insert is the
 * only shape available. During that window an invalidation for either the
 * old or new key that arrives on the InvalReader stream will miss the
 * registry lookup. Correctness against that race relies on the version-number
 * handshake carried on subscribing RPC responses (dispatched by a separate
 * layer, not here).
 *
 * Return codes:
 *   0        success (co is now registered under newCid)
 *  -ENOENT   co was not in this registry to begin with (caller bug)
 *  -EEXIST   newCid collides with another registered co (meta bug — CacheId
 *            is supposed to be globally unique within its meta process).
 *            co is restored under its original key.
 *  other <0  allocation failure during rehash. Best-effort rollback attempts
 *            to restore co under its old key; if that also fails co is
 *            orphaned from the registry and the returned error reflects the
 *            original insert failure. co is still owned by its kind object,
 *            which will free it via CacheRegistry_remove at teardown even if
 *            the remove returns -ENOENT there.
 */
int CacheRegistry_rekey(CacheRegistry* this, CacheObject* co, CacheId newCid)
{
   CacheId oldCid;
   int insertRes;
   int removeRes;

   /* Fast path: nothing to do. */
   if (co->cacheId == newCid)
      return 0;

   oldCid = co->cacheId;

   removeRes = rhashtable_remove_fast(&this->table, &co->rhtNode, CacheRegistry_rhtParams);
   if (removeRes)
      return removeRes;

   co->cacheId = newCid;

   insertRes = rhashtable_lookup_insert_fast(&this->table, &co->rhtNode,
      CacheRegistry_rhtParams);
   if (insertRes == 0)
      return 0;

   /* Insert under newCid failed. Restore co->cacheId to the old key so the
    * registry state stays consistent with what CacheRegistry_lookup would
    * find (or, on rollback failure, so teardown at least tries the right
    * bucket). */
   co->cacheId = oldCid;
   if (rhashtable_lookup_insert_fast(&this->table, &co->rhtNode,
         CacheRegistry_rhtParams) == 0)
   {
      /* Rollback succeeded — surface the original error so the caller
       * knows the rekey didn't take effect. */
      return insertRes;
   }

   /* Rollback failed too. co is now orphaned from the registry but still
    * owned by its kind object. Invalidations will silently miss until
    * teardown; the kind object's destroy path will call CacheRegistry_remove
    * and get -ENOENT, which is expected and safe here. */
   return insertRes;
}

CacheRegistry* CacheRegistry_getForNode(InvalReader* inval, NumNodeID nodeID)
{
   return InvalReader_getCacheRegistryForNode(inval, nodeID);
}
