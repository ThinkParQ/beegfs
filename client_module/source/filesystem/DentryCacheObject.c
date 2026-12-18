#include <linux/rcupdate.h>
#include <linux/atomic.h>
#include <common/Common.h>
#include <common/nodes/MirrorBuddyGroupMapper.h>
#include <components/CacheRegistry.h>
#include <components/CacheObject.h>
#include <components/InvalReader.h>
#include "FhgfsInode.h"
#include "FhgfsOpsSuper.h"
#include "DentryCacheObject.h"

/*
 * Resolve the owning meta node for a dentry's (parent, name) binding — the
 * NumNodeID of the parent inode's owning meta.  Returns false on:
 *  - dentry has no parent inode (root or dangling),
 *  - buddy-mirror primary lookup fails.
 * Callers use the resolved metaNodeID to fetch the CacheRegistry and current
 * session for that meta.
 */
static bool __resolveDentryMetaNodeID(struct dentry* dentry, App* app,
   NumNodeID* outMetaNodeID)
{
   struct dentry* parent;
   struct inode* parentInode;
   FhgfsInode* parentFhgfsInode;
   const EntryInfo* entryInfo;

   /* d_parent is always non-NULL for hashed dentries; root's d_parent
    * points at itself, which is the case we want to bail on (no parent
    * dentry watch makes sense for the root). */
   parent = dentry->d_parent;
   if (!parent || parent == dentry)
      return false;

   parentInode = parent->d_inode;
   if (!parentInode)
      return false;

   parentFhgfsInode = BEEGFS_INODE(parentInode);

   FhgfsInode_entryInfoReadLock(parentFhgfsInode);
   entryInfo = FhgfsInode_getEntryInfo(parentFhgfsInode);

   if (entryInfo->owner.isGroup)
   {
      MirrorBuddyGroupMapper* mapper = app->metaBuddyGroupMapper;
      uint16_t primary = mapper
         ? MirrorBuddyGroupMapper_getPrimaryTargetID(mapper, entryInfo->owner.group)
         : 0;
      FhgfsInode_entryInfoReadUnlock(parentFhgfsInode);
      if (!primary)
         return false;
      *outMetaNodeID = (NumNodeID){ primary };
   }
   else
   {
      *outMetaNodeID = entryInfo->owner.node;
      FhgfsInode_entryInfoReadUnlock(parentFhgfsInode);
   }

   return true;
}

/*
 * Why not use CacheObject_subscribe directly: that helper takes a
 * CacheObject* and dereferences it after dropping rcu_read_lock, which
 * would UAF on concurrent detach's kfree_rcu'd teardown. Sampling and
 * pinning the session here under RCU + stateLock decouples the sleepable
 * subscribe from co's lifetime.
 *
 * Version semantics match CacheObject_subscribe: if newVersion!=0, send
 * newVersion to meta; otherwise send co->version (what we actually hold).
 *
 * Failure handling: if BeeCacheSession_subscribe returns false,
 * the caller has already set co->valid=true but
 * meta never armed a watch. Readers would serve stale data on the next
 * mutation. Null the attached co's session so readers see invalid via
 * co->session==NULL. Only nuke if the attached co + session are STILL the
 * ones we subscribed on — a concurrent detach or re-install may have
 * moved on, in which case their teardown already handled the ref.
 */
static void __subscribeAttachedDentry(struct dentry* dentry, uint64_t newVersion)
{
   CacheObject *sampledCo = NULL;
   BeeCacheSession *subSession = NULL;
   CacheId subCid = CACHE_ID_NONE;
   uint64_t subVer = 0;
   bool subscribed;

   rcu_read_lock();
   sampledCo = (CacheObject*) READ_ONCE(dentry->d_fsdata);
   if (sampledCo)
   {
      spin_lock(&sampledCo->stateLock);
      subSession = sampledCo->session;
      if (subSession)
         BeeCacheSession_get(subSession);
      subCid = sampledCo->cacheId;
      subVer = newVersion ? newVersion : (uint64_t) atomic64_read(&sampledCo->version);
      spin_unlock(&sampledCo->stateLock);
   }
   rcu_read_unlock();

   if (!subSession)
      return;

   subscribed = BeeCacheSession_subscribe(subSession, subCid, subVer);

   // subscription failed -> nuke the session
   if (!subscribed)
   {
      BeeCacheSession *nuke = NULL;
      /* Re-enter RCU so attached is kept alive while we deref it.
       * If attached matches sampledCo AND attached->session is still subSession,
       * we're still the current subscription state and must nuke the session. */
      rcu_read_lock();
      {
         CacheObject *attached = (CacheObject*) READ_ONCE(dentry->d_fsdata);
         if (attached && attached == sampledCo)
         {
            spin_lock(&attached->stateLock);
            if (attached->session == subSession)
            {
               nuke = attached->session;
               attached->session = NULL;
            }
            spin_unlock(&attached->stateLock);
         }
      }
      rcu_read_unlock();
      if (nuke)
         BeeCacheSession_put(nuke);
   }

   if (subSession)
      BeeCacheSession_put(subSession);
}

/*
 * Allocate a fresh CacheObject bound to (dentry, cid, reg, session). The
 * session reference is transferred into co->session on success. Returns
 * NULL on allocation or registry-insert failure; on failure the caller
 * still owns the session ref and must drop it.
 */
static CacheObject* __buildDentryCacheObject(struct dentry* dentry,
   CacheRegistry* reg, CacheId cid, BeeCacheSession* session, uint64_t version)
{
   CacheObject* co = beegfs_kmalloc(CacheObject, GFP_KERNEL);
   if (!co)
      return NULL;
   memset(co, 0, sizeof(*co));
   spin_lock_init(&co->stateLock);
   co->cacheId = cid;
   co->registry = reg;
   atomic64_set(&co->version, version);
   co->kindObj  = dentry;
   co->session  = session; /* ref transferred; NULL is fine (isValid treats as invalid) */
   smp_store_release(&co->valid, true);

   if (CacheRegistry_insert(reg, co))
   {
      /* -EEXIST: the CacheId is still held, by a concurrent install on this
       * dentry or by an unhashed dentry of the same (parent, name). Or a meta bug.  -ENOMEM is possible under memory pressure.
       * Either way, drop the half-built CacheObject and let the caller keep
       * the session ref. */
      co->session = NULL; /* don't consume the caller's ref */
      kfree(co);
      return NULL;
   }
   return co;
}

void Dentry_updateCacheObjectFromRPC(struct dentry* dentry, App* app,
   CacheId newCid, uint64_t newVersion, uint64_t sessionEpoch)
{
   InvalReader* inval;
   CacheRegistry* reg;
   BeeCacheSession* newSession = NULL;
   NumNodeID metaNodeID;
   CacheObject* existing;
   CacheObject* newCo;
   CacheObject* raced;

   if (!dentry)
      return;
   if (newCid == CACHE_ID_NONE)
      return;
   if (!app)
      return;
   inval = app->invalReader;
   if (!inval)
      return;

   if (!__resolveDentryMetaNodeID(dentry, app, &metaNodeID))
      return;

   reg = InvalReader_getCacheRegistryForNode(inval, metaNodeID);
   if (!reg)
      return;

   /* Grab the current session for the owning meta. Held with a
    * reference; either transferred into co->session below or dropped
    * before returning. */
   newSession = BeeCacheSession_getForNode(inval, metaNodeID);

   // session replaced while the RPC was in flight, see FhgfsInode_updateCacheObjectFromRPC()
   if (!newSession || BeeCacheSession_getEpoch(newSession) > sessionEpoch)
   {
      if (newSession)
         BeeCacheSession_put(newSession);
      return;
   }

   /* Fast path: existing subscription matches. Re-flag valid and adopt
    * the current session if it changed. No registry churn, no allocation.
    *
    * rcu_read_lock protects `existing` from being freed under us by a
    * concurrent Dentry_releaseCacheObject (called e.g. from .unlink/.rename
    * via Dentry_detachCacheObjectForMutation on a sibling path with no
    * serialising lock against our .d_revalidate). Detach kfree_rcu's co.
    *
    * tryApply discipline: if a stream invalidation already bumped the stored
    * version past this RPC's version, the RPC response is stale — leave
    * valid=false (and don't advance the version) so the next access
    * refetches. Mirrors __FhgfsOps_tryApplyStatData on the inode side.
    */
   rcu_read_lock();
   existing = (CacheObject*) READ_ONCE(dentry->d_fsdata);
   if (existing && existing->registry == reg && existing->cacheId == newCid)
   {
      BeeCacheSession* staleSession = NULL;
      bool doSubscribe = false;
      spin_lock(&existing->stateLock);
      if (READ_ONCE(dentry->d_fsdata) != existing)
      {
         /* Concurrent detach swapped d_fsdata out (now NULL or a newer co).
          * existing is on its way to free; leave it alone. */
         spin_unlock(&existing->stateLock);
      }
      else
      {
         uint64_t storedVersion;

         if (existing->session != newSession)
         {
            staleSession = existing->session;
            existing->session = newSession;
            newSession = NULL;
            atomic64_set(&existing->version, 0);
            smp_store_release(&existing->valid, false);
         }

         storedVersion = (uint64_t) atomic64_read(&existing->version);
         if (newVersion != 0 && newVersion < storedVersion)
         {
            /* Stale response — stream invalidation won the race. Don't revive
             * valid, don't rewind the version. */
            spin_unlock(&existing->stateLock);
         }
         else
         {
            /* Monotonic version: only overwrite if the incoming version is
             * strictly higher. An unversioned (0) RPC leaves the stored
             * version untouched; the valid bit still flips. */
            // version 0: see __FhgfsOps_tryApplyStatData()
            if (newVersion > storedVersion)
               atomic64_set(&existing->version, newVersion);
            smp_store_release(&existing->valid, true);
            spin_unlock(&existing->stateLock);
         }
         doSubscribe = true;
     }
      rcu_read_unlock();

      if (staleSession)
         BeeCacheSession_put(staleSession);
      if (newSession)
         BeeCacheSession_put(newSession);
      if (doSubscribe)
         __subscribeAttachedDentry(dentry, newVersion);

      return;
   }
   rcu_read_unlock();

   /* Slow path: build a fresh CacheObject and publish it into d_fsdata via
    * cmpxchg. Any previously-attached CacheObject (from an earlier
    * subscribing RPC on this dentry) gets removed from its registry and
    * released after we take over. */
   newCo = __buildDentryCacheObject(dentry, reg, newCid, newSession, newVersion);
   if (!newCo)
   {
      /* Session ref was not consumed by the allocation. */
      if (newSession)
         BeeCacheSession_put(newSession);
      return;
   }
   /* newSession's ref is now owned by newCo->session. */

   raced = (CacheObject*) cmpxchg(&dentry->d_fsdata, (void*)existing, (void*)newCo);
   if (raced != existing)
   {
      /* Someone else swapped d_fsdata in parallel — drop our just-built
       * CacheObject. kfree_rcu covers the case where a concurrent
       * dispatcher already found newCo through its rhashtable slot before
       * this remove completes. */
      CacheRegistry_remove(reg, newCo);
      /* Session ref is inside newCo — dropped when kfree_rcu delivers,
       * but the ref must survive until then; put it explicitly instead. */
      if (newCo->session)
      {
         BeeCacheSession_put(newCo->session);
         newCo->session = NULL;
      }
      kfree_rcu(newCo, rcuHead);
      return;
   }

   // We won the cmpxchg — newCo is now attached to d_fsdata.
   atomic64_inc(&app->numSubscribedDentries);

   /* Tear down the previous CacheObject, if any. */
   if (existing)
   {
      BeeCacheSession* oldSession;
      spin_lock(&existing->stateLock);
      oldSession = existing->session;
      existing->session = NULL;
      spin_unlock(&existing->stateLock);
      if (existing->registry)
         CacheRegistry_remove(existing->registry, existing);
      if (oldSession)
         BeeCacheSession_put(oldSession);
      kfree_rcu(existing, rcuHead);
      atomic64_dec(&app->numSubscribedDentries);
   }

   // release if concurrently unhashed by d_drop
   if (d_unhashed(dentry) )
   {
      Dentry_releaseCacheObject(dentry);
      return;
   }

   __subscribeAttachedDentry(dentry, newVersion);
}

void Dentry_releaseCacheObject(struct dentry* dentry)
{
   CacheObject* co;
   App* app;
   BeeCacheSession* oldSession;

   if (!dentry)
      return;
   // Atomic swap: serialises against Dentry_updateCacheObjectFromRPC's
   // cmpxchg on d_fsdata so concurrent updaters see a consistent transition.
   co = (CacheObject*) xchg(&dentry->d_fsdata, NULL);
   if (!co)
      return;

   /* Lifetime invariant: VFS eviction of the dentry (which calls .d_release)
    * must run before App_uninit tears down the InvalReader. */
   spin_lock(&co->stateLock);
   oldSession = co->session;
   co->session = NULL;
   spin_unlock(&co->stateLock);
   if (co->registry)
      CacheRegistry_remove(co->registry, co);
   if (oldSession)
      BeeCacheSession_put(oldSession);
   kfree_rcu(co, rcuHead);

   app = FhgfsOps_getApp(dentry->d_sb);
   if (app)
      atomic64_dec(&app->numSubscribedDentries);
}
