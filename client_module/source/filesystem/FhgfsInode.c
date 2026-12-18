#include <app/log/Logger.h>
#include <common/nodes/MirrorBuddyGroupMapper.h>
#include <common/toolkit/StringTk.h>
#include <common/storage/PathInfo.h>
#include <filesystem/FhgfsOpsHelper.h>
#include <filesystem/FhgfsOpsInode.h>
#include <components/CacheRegistry.h>
#include <components/InvalReader.h>
#include "FhgfsOpsSuper.h"
#include "FhgfsInode.h"
#include "filesystem/BeeGFSNFS4Acl.h"
#include <linux/rcupdate.h>


/**
 * Called once for initialization of new inodes (and not again if they are recycled) when they
 * are pre-alloced by the mem cache.
 *
 * Note: Initializes only the FhGFS part of the inode, not the general VFS part.
 */
void FhgfsInode_initOnce(FhgfsInode* fhgfsInode)
{
   RWLock_init(&fhgfsInode->entryInfoLock);
   Mutex_init(&fhgfsInode->fileHandlesMutex);
   Mutex_init(&fhgfsInode->rangeLockPIDsMutex);
   AtomicInt_init(&fhgfsInode->numRangeLockPIDs, 0);
   IntMap_init(&fhgfsInode->rangeLockPIDs);
   Mutex_init(&fhgfsInode->appendMutex);
   AtomicInt_init(&fhgfsInode->appendFDsOpen, 0);
   RWLock_init(&fhgfsInode->fileCacheLock);
   FhgfsInode_setNumDirtyPages(fhgfsInode, 0);

   fhgfsInode->nfs4_acl_cache = NULL;
}

/**
 * Called each time an inode is alloced from the mem cache.
 *
 * Note: Initializes only the FhGFS part of the inode, not the general VFS part.
 */
void FhgfsInode_allocInit(FhgfsInode* fhgfsInode)
{
   /* note: keep in mind that we don't only do first-time init here, but also reset everything that
      might have been left over after re-cycling */

   int i;

   memset(&fhgfsInode->entryInfo, 0, sizeof(fhgfsInode->entryInfo) );

   fhgfsInode->parentNodeID = (NumNodeID){0};

   memset(&fhgfsInode->pathInfo, 0, sizeof(fhgfsInode->pathInfo) );

   Time_init(&fhgfsInode->dataCacheTime);

   memset(&fhgfsInode->fileHandles, 0, sizeof(fhgfsInode->fileHandles) );

   for(i=0; i < BEEGFS_INODE_FILEHANDLES_NUM; i++)
   {
      fhgfsInode->fileHandles[i].needsAppendLockCleanup = false;

      AtomicInt_set(&(fhgfsInode->fileHandles[i].maxUsedTargetIndex), -1);

      // not zeroed at this place, referenceHandle() will zero the BitStore
      BitStore_init(&(fhgfsInode->fileHandles[i].firstWriteDone), false);
   }

   fhgfsInode->pattern = NULL;

   AtomicInt_set(&fhgfsInode->numRangeLockPIDs, 0);

   fhgfsInode->fileCacheBuffer.buf = NULL;
   fhgfsInode->fileCacheBuffer.bufType = FileBufferType_NONE;

   FhgfsInode_setNumDirtyPages(fhgfsInode, 0);

   AtomicInt_set(&fhgfsInode->writeBackCounter, 0);
   AtomicInt_set(&fhgfsInode->noRemoteIsizeDecrease, 0);
   AtomicInt64_set(&fhgfsInode->lastWriteBackEndOrIsizeWriteTime, 0);

   fhgfsInode->flags = 0;
   fhgfsInode->fileVersion = 0;
   fhgfsInode->metaVersion = 0;
   atomic_set(&fhgfsInode->modified, 0);
   atomic_set(&fhgfsInode->coRWInProg, 0);
   fhgfsInode->co = NULL;
   fhgfsInode->nfs4_acl_cache = NULL;
   fhgfsInode->pagesMTime = 0;
   fhgfsInode->pagesSize = 0;
}

/**
 * Called each time an inode is returned to the mem cache.
 *
 * Note: Destroys only the FhGFS part of the inode, not the general VFS part.
 */
void FhgfsInode_destroyUninit(FhgfsInode* fhgfsInode)
{
   /* note: keep in mind that we shouldn't reset everything here because we don't know whether this
      inode will ever be recycled. but we definitely need to free all alloc'ed stuff here. */
   int i;

   /* Drop NFS4 ACL cache (safe: inode going away) */
   {
      struct BeeGFSNFS4AclCache *old_cache;
      /* Atomically swap cache pointer to NULL. */
      old_cache = xchg((struct BeeGFSNFS4AclCache **)&fhgfsInode->nfs4_acl_cache, NULL);
      if (old_cache)
      {
#ifdef LOG_DEBUG_MESSAGES
         App* app = FhgfsOps_getApp(fhgfsInode->vfs_inode.i_sb);
         Logger* log = App_getLogger(app);
         const char* logContext = __func__;

         LOG_DEBUG_FORMATTED(log, Log_DEBUG, logContext,
            "nfs4acl_cache: destroy ino=%lu drop cache=%p",
            fhgfsInode->vfs_inode.i_ino, old_cache);
#endif
         /* Defer the free to an RCU callback instead of blocking this teardown
          * (which can run in reclaim context) on a full grace period. The cache
          * pointer was already xchg'd to NULL above, so no new readers arrive. */
         call_rcu(&old_cache->rcu, BeeGFSNFS4Acl_freeCacheRcu);
      }
   }

   EntryInfo_uninit(&fhgfsInode->entryInfo);

   PathInfo_uninit(&fhgfsInode->pathInfo);

   SAFE_DESTRUCT_NOSET(fhgfsInode->pattern, StripePattern_virtualDestruct);

   /* Tear down the CacheObject, if one was ever installed. Ordering:
    *  1. Remove from the CacheRegistry so no new InvalReader dispatch
    *     finds it after this point.
    *  2. Drop the parent BeeCacheSession reference held by the CacheObject.
    *  3. Defer the free via kfree_rcu so any in-flight rhashtable lookup
    *     that started before the remove can safely dereference the entry.
    */
   if (fhgfsInode->co)
   {
      App *app = FhgfsOps_getApp(fhgfsInode->vfs_inode.i_sb);
      CacheObject *co = fhgfsInode->co;
      BeeCacheSession *oldSession;
      fhgfsInode->co = NULL;
      spin_lock(&co->stateLock);
      oldSession = co->session;
      co->session = NULL;
      spin_unlock(&co->stateLock);
      if (co->registry)
         CacheRegistry_remove(co->registry, co);
      if (oldSession)
         BeeCacheSession_put(oldSession);
      kfree_rcu(co, rcuHead);
      if (app)
         atomic64_dec(&app->numSubscribedInodes);
   }

   IntMap_clear(&fhgfsInode->rangeLockPIDs);

   for(i=0; i < BEEGFS_INODE_FILEHANDLES_NUM; i++)
   {
      BitStore_uninit(&fhgfsInode->fileHandles[i].firstWriteDone);
   }

}

/*
 * Apply a CacheId minted for this inode by a subscribing RPC response.
 *
 *  - newCid == CACHE_ID_NONE: no-op. Any existing CacheObject stays as-is.
 *  - newCid != NONE and no CacheObject yet: allocate one, register in the
 *    owning meta's CacheRegistry, attach to this FhgfsInode.
 *  - newCid == existing CacheObject's id: mark valid again (re-subscribe).
 *  - newCid != existing CacheObject's id: re-key the CacheObject (meta had
 *    LRU-evicted its target and minted a fresh CacheId).
 *
 * The owning meta is derived from the inode's entryInfo.ownerNodeID. If the
 * meta's InvalReaderPerMeta doesn't yet exist (client hasn't connected),
 * the update is silently skipped — the next subscribing RPC will retry.
 *
 * Callers may pass a NULL fhgfsInode (helper is then a no-op); this keeps
 * FhgfsOpsRemoting call sites where no FhgfsInode is at hand identical.
 *
 * @param metaWatches true if watch is already armed on meta after postOpStat: 
 *    This means we should not subscribe unless this call fails to install the CacheObject or resets 
 *    session, registry or cacheID.
 */
void FhgfsInode_doUpdateCacheObjectFromRPC(FhgfsInode* this, App* app,
   CacheId newCid, uint64_t newVersion, uint64_t sessionEpoch, bool metaWatches)
{
   InvalReader *inval;
   CacheRegistry *reg;
   NumNodeID metaNodeID;
   CacheObject *co;
   BeeCacheSession *newSession = NULL;
   BeeCacheSession *staleSession = NULL;
   bool doSubscribe = false;
   bool CacheIDError = false; // new session, registry or CacheId in this call

   if (!this)
      return;
   if (newCid == CACHE_ID_NONE)
      return;  // fallback to 8.4 behaviour, or subscription refused — leave existing state.
   if (!app)
      return;

   inval = app->invalReader;
   if (!inval)
      return;

   RWLock_writeLock(&this->entryInfoLock);

   /* Determine the owning meta from the inode's entryInfo. Buddy-mirrored
    * entries carry a group ID that resolves to a primary meta node; plain
    * entries carry the meta NumNodeID directly. */
   if (this->entryInfo.owner.isGroup)
   {
      MirrorBuddyGroupMapper *mapper = app->metaBuddyGroupMapper;
      uint16_t primary = mapper
         ? MirrorBuddyGroupMapper_getPrimaryTargetID(mapper, this->entryInfo.owner.group)
         : 0;
      if (!primary) {
         // before we go out, we need to nuke the session.
         if (this->co) {
            spin_lock(&this->co->stateLock);
            staleSession = this->co->session;
            this->co->session = NULL;
            spin_unlock(&this->co->stateLock);
         }
         goto out_unlock;
      }
      metaNodeID = (NumNodeID){ primary };
   }
   else
   {
      metaNodeID = this->entryInfo.owner.node;
   }

   reg = InvalReader_getCacheRegistryForNode(inval, metaNodeID);
   if (!reg) {
      // before we go out, we need to nuke the session.
      if (this->co) {
         spin_lock(&this->co->stateLock);
         staleSession = this->co->session;
         this->co->session = NULL;
         spin_unlock(&this->co->stateLock);
      }
      goto out_unlock;  /* meta thread not started; next RPC will retry. */
   }

   /* Grab the current session for the owning meta. Held with a
    * reference; we either transfer it to co->session below or drop it
    * in the cleanup. NULL means the per-meta thread has not produced a
    * session yet; nothing is committed then. Same lock ordering as InvalReader_getCacheRegistryForNode
    * above (entryInfoLock → inval->mutex). */
   newSession = BeeCacheSession_getForNode(inval, metaNodeID);

   // The session was replaced while the RPC was in flight: its subscription and version belong to
   // the old one, so commit nothing.
   if (!newSession || BeeCacheSession_getEpoch(newSession) > sessionEpoch)
      goto out_unlock;

   co = this->co;

   if (!co)
   {
      /* First subscription for this inode: allocate + register. */
      co = beegfs_kmalloc(CacheObject, GFP_KERNEL);
      if (!co)
         goto out_unlock;
      memset(co, 0, sizeof(*co));
      spin_lock_init(&co->stateLock);
      co->cacheId = newCid;
      co->registry = reg;
      atomic64_set(&co->version, newVersion);
      co->session = newSession;
      co->kindObj  = this;
      smp_store_release(&co->valid, true);
      if (CacheRegistry_insert(reg, co))
      {
         /* -EEXIST would mean a CacheId collision (bug); -ENOMEM is
          * possible under memory pressure. Either way, drop the
          * half-built CacheObject and let the next RPC retry. */
         kfree(co);
         goto out_unlock;
      }
      newSession = NULL;
      smp_store_release(&this->co, co); // lock-free readers (CacheObject_isStampCurrent) see it initialised
      atomic64_inc(&app->numSubscribedInodes);
      doSubscribe = true;
      goto out_unlock;
   }

   /* Adopt the current session, dropping the old ref.
    *
    * Lock ordering: entryInfoWriteLock (outer, already held) → stateLock
    * (inner). stateLock is the authoritative lock for co->session; even
    * though entryInfoWriteLock already serializes inode-side writers, taking
    * stateLock keeps the mutation discipline uniform with the dentry path
    * and lets FhgfsInode_destroyUninit extract session under the same lock
    * without having to take entryInfoLock during inode teardown. */
   spin_lock(&co->stateLock);
   if (co->session != newSession)
   {
      staleSession = co->session;
      co->session = newSession;
      newSession = NULL;
      atomic64_set(&co->version, 0);
      smp_store_release(&co->valid, false);
      CacheIDError = true;
   }
   spin_unlock(&co->stateLock);

   if (co->registry != reg)
   {
      CacheIDError = true;

      /* Owning meta changed since the last subscribe — buddy-mirror
       * primary flip or manual migration. Fresh target identity on a
       * different meta: any version/data we had was in the old meta's
       * sequence space and is incomparable. Reset state and leave valid=false
       * so the next access refetches. _tryApplyStatData will commit the real
       * version when fresh stat data lands. The reset holds on both outcomes
       * of the insert below. */

      spin_lock(&co->stateLock);
      atomic64_set(&co->version, 0);
      smp_store_release(&co->valid, false);
      spin_unlock(&co->stateLock);

      if (co->registry)
         CacheRegistry_remove(co->registry, co);
      co->cacheId = newCid;
      co->registry = reg;
      if (CacheRegistry_insert(reg, co) != 0)
      {
         /* OOM or CacheId collision: co is now unregistered. Null the
          * registry back-pointer, the next subscribing RPC on this inode re-enters this branch
          * (co->registry != reg stays true because registry==NULL) and retries the insert. */
         // If registry is wrong, nuke the session!
         co->registry = NULL;
         spin_lock(&co->stateLock);
         staleSession = co->session;
         co->session = NULL;
         spin_unlock(&co->stateLock);
         goto out_unlock;
      }
   }
   else if (co->cacheId == newCid)
   {
      /* Same CacheId — meta re-used its CacheTarget (target not evicted
       * between subscriptions). Don't touch co->version or co->valid here:
       * on the inode path, both are tied to actual stat-data application and
       * get written by _tryApplyStatData under stateLock. Writing them here
       * would commit a version whose matching stat data hasn't necessarily
       * been applied (e.g. tryApply rejected, or the caller never ran it). */
   }
   else
   {
      /* Meta had LRU-evicted its CacheTarget and minted a fresh CacheId.
       * Rekey under the new CacheId. Fresh target identity: same reset as the
       * registry-switch case above — _tryApplyStatData commits the real
       * version when fresh stat data lands. */
      CacheIDError = true;
      spin_lock(&co->stateLock);
      atomic64_set(&co->version, 0);
      smp_store_release(&co->valid, false);
      spin_unlock(&co->stateLock);

      if (CacheRegistry_rekey(reg, co, newCid) != 0)
      {
         // rekey failed, what means either the oldCid was re-installed or we end up orphaned.
         // Remove co from registry and NULL registry back-pointer and nuke the session.
         // On next RPC, try to re-register.
         if (co->registry)
            CacheRegistry_remove(co->registry, co);

         co->registry = NULL;
         spin_lock(&co->stateLock);
         staleSession = co->session;
         co->session = NULL;
         spin_unlock(&co->stateLock);
         goto out_unlock;
      }
   }

   doSubscribe = !metaWatches || CacheIDError;

out_unlock:
   /* The RPC either only minted the cacheID or already subscribed (metaWatches).
    * Send the version we are caching so meta can invalidate straight away if
    * the target moved on in between. */
   if (doSubscribe)
       CacheObject_subscribe(this->co, newVersion);

   RWLock_writeUnlock(&this->entryInfoLock);
   if (newSession) // same session as before, or nothing committed
      BeeCacheSession_put(newSession);
   if (staleSession)
      BeeCacheSession_put(staleSession);
}

/**
 * @param openFlags OPENFILE_ACCESS_... flags
 * @param allowRWHandle true if you specified read or write flags and would also accept
 * a rw handle to save the overhead for open/close (only appropriate for writepage etc., use
 * _handleTypeToOpenFlags() in this case when you get the RemoteIOInfo).
 * @param handleType pass this to releaseHandle()
 * @param lookupInfo NULL if this is 'normal' open, non-NULL if the file was already remotely opened
 *    by lookup-intent or atomic_open
 * @param outFileHandleID caller may not free or modify (it's not alloced for the caller!)
 */
FhgfsOpsErr FhgfsInode_referenceHandle(FhgfsInode* this, struct dentry* dentry, int openFlags,
   bool allowRWHandle, LookupIntentInfoOut* lookupInfo, FileHandleType* outHandleType,
   uint32_t* outVersion)
{
   App* app = FhgfsOps_getApp(this->vfs_inode.i_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = "FhgfsInode_referenceHandle";

   FhgfsOpsErr retVal = FhgfsOpsErr_SUCCESS;
   FhgfsInodeFileHandle* desiredHandle;
   FhgfsInodeFileHandle* rwHandle = &this->fileHandles[FileHandleType_RW];

   *outHandleType = __FhgfsInode_openFlagsToHandleType(openFlags);
   desiredHandle = &this->fileHandles[*outHandleType];

   if(unlikely(Logger_getLogLevel(log) >= Log_SPAM) )
      FhgfsOpsHelper_logOpMsg(Log_SPAM, app, NULL, &this->vfs_inode, logContext, "handle-type: %d",
         *outHandleType);

   Mutex_lock(&this->fileHandlesMutex); // L O C K

   if(desiredHandle->refCount)
   { // desired handle exists => return it
      retVal = __FhgfsInode_referenceTrunc(this, app, openFlags, dentry);
      if (retVal == FhgfsOpsErr_SUCCESS && outVersion)
      {
         /* Snapshot entryInfo under entryInfoReadLock before the remote call.
          * GetFileVersionMsg stores a bare pointer to entryInfo. A concurrent cross-directory
          * hardlink (or rename) can update entryInfo->fileName via entryInfoWriteLock while
          * we hold only fileHandlesMutex. If fileName changes between the dry-run inside
          * NetMessage_getMsgLength and the actual serialization in NetMessage_serialize, the
          * two passes compute different byte counts. Socket_send_kernel then sends the stale
          * (shorter) length, delivering a truncated message to meta that fails deserialization.
          * A stable copy avoids the race without holding any lock over network I/O. */
         EntryInfo entryInfoCopy;
         FhgfsInode_entryInfoReadLock(this);
         EntryInfo_dup(&this->entryInfo, &entryInfoCopy);
         FhgfsInode_entryInfoReadUnlock(this);
         retVal = FhgfsOpsRemoting_getFileVersion(app, &entryInfoCopy, outVersion);
         EntryInfo_uninit(&entryInfoCopy);
      }
      if(retVal != FhgfsOpsErr_SUCCESS)
         goto err_unlock;

      desiredHandle->refCount++;
      //*outFileHandleID = desiredHandle->fileHandleID;
   }
   else
   if(allowRWHandle && rwHandle->refCount)
   { // rw handle allowed and exists => return it
      retVal = __FhgfsInode_referenceTrunc(this, app, openFlags, dentry);
      if (retVal == FhgfsOpsErr_SUCCESS && outVersion)
      {
         /* Same race fix as above - see comment in desiredHandle branch. */
         EntryInfo entryInfoCopy;
         FhgfsInode_entryInfoReadLock(this);
         EntryInfo_dup(&this->entryInfo, &entryInfoCopy);
         FhgfsInode_entryInfoReadUnlock(this);
         retVal = FhgfsOpsRemoting_getFileVersion(app, &entryInfoCopy, outVersion);
         EntryInfo_uninit(&entryInfoCopy);
      }
      if(retVal != FhgfsOpsErr_SUCCESS)
         goto err_unlock;

      rwHandle->refCount++;
      //*outFileHandleID = rwHandle->fileHandleID;
      *outHandleType = FileHandleType_RW;
   }
   else
   { // no matching handle yet => open file to create a new handle

      RemotingIOInfo ioInfo;
      const EntryInfo* entryInfo;
      PathInfo* pathInfo = FhgfsInode_getPathInfo(this);

      if (lookupInfo)
      {  // file already open by lookup/atomic_open
         entryInfo            = lookupInfo->entryInfoPtr;
         ioInfo.fileHandleID  = lookupInfo->fileHandleID;
         ioInfo.pattern       = lookupInfo->stripePattern;
         PathInfo_update(pathInfo, &lookupInfo->pathInfo);

         retVal = FhgfsOpsErr_SUCCESS;
      }
      else
      {  // file yet opened by lookup or atomic open
         struct FileEvent event = FILEEVENT_EMPTY;
         const struct FileEvent* eventSent = NULL;
         __FhgfsInode_initOpenIOInfo(this, desiredHandle, openFlags, pathInfo, &ioInfo);

         if (FhgfsInode_isStripePatternStale(this)) //check if pattern is stale (due to internal metadata changes)
         //protected by fileHandlesMutex against races here
         {
            ioInfo.pattern = NULL;
         }

         FhgfsInode_entryInfoReadLock(this); // LOCK EntryInfo

         // Prioritize the evaluation of read-write flags to determine the appropriate event type.
         // The order of assessment is critical as only one event will be dispatched for a
         // file's open() operation, contingent upon the supplied read-write flags.

         // The sequence for evaluating read-write flags is as follows:
         // 1. Read and Write
         // 2. Write Only
         // 3. Read Only
         if ((openFlags & OPENFILE_ACCESS_READWRITE) &&
            (app->cfg->eventLogMask & EventLogMask_OPEN_READ_WRITE))
         {
            FileEvent_init(&event, FileEventType_OPEN_READ_WRITE, dentry);
            eventSent = &event;
         }
         else if ((openFlags & OPENFILE_ACCESS_WRITE) &&
            (app->cfg->eventLogMask & EventLogMask_OPEN_WRITE))
         {
            FileEvent_init(&event, FileEventType_OPEN_WRITE, dentry);
            eventSent = &event;
         }
         else if ((openFlags & OPENFILE_ACCESS_READ) &&
            (app->cfg->eventLogMask & EventLogMask_OPEN_READ))
         {
            FileEvent_init(&event, FileEventType_OPEN_READ, dentry);
            eventSent = &event;
         }

         if ((openFlags & OPENFILE_ACCESS_TRUNC) && (app->cfg->eventLogMask & EventLogMask_TRUNC))
         {
            FileEvent_init(&event, FileEventType_TRUNCATE, dentry);
            eventSent = &event;
         }

         entryInfo = FhgfsInode_getEntryInfo(this);

         retVal = FhgfsOpsRemoting_openfile(entryInfo, &ioInfo, outVersion, eventSent);

         FileEvent_uninit(&event);

         FhgfsInode_entryInfoReadUnlock(this); // UNLOCK EntryInfo
      }


      if(retVal == FhgfsOpsErr_SUCCESS)
      {
         unsigned stripeCount;

         desiredHandle->fileHandleID = ioInfo.fileHandleID;
         // Free memory allocated to stale stripe pattern
         // WARNING: this could memory leak if atomic_open is ever re-enabled
         if (FhgfsInode_isStripePatternStale(this) && this->pattern != NULL)
         {
            StripePattern_virtualDestruct(this->pattern);
         }
         this->pattern = ioInfo.pattern;

         if (FhgfsInode_isStripePatternStale(this))
         {
            FhgfsInode_clearStripePatternStaleFlag(this); // clear stale pattern flag
         }

         stripeCount = FhgfsInode_getStripeCount(this);
         BitStore_setSize(&desiredHandle->firstWriteDone, stripeCount);
         BitStore_clearBits(&desiredHandle->firstWriteDone);

         desiredHandle->refCount++;
         //*outFileHandleID = ioInfo.fileHandleID;
      }

   }


err_unlock:

   // clean up

   Mutex_unlock(&this->fileHandlesMutex); // U N L O C K

   return retVal;
}

/**
 * Note: even if this results in a (remote) error, the ref count will be decreased and the caller
 * may no longer access the corresponding ressources.
 *
 * @param handleType what you got back from _referenceHandle()
 */
FhgfsOpsErr FhgfsInode_releaseHandle(FhgfsInode* this, FileHandleType handleType,
   struct dentry* dentry)
{
   App* app = FhgfsOps_getApp(this->vfs_inode.i_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = "FhgfsInode_releaseHandle";

   FhgfsOpsErr retVal = FhgfsOpsErr_SUCCESS;
   FhgfsInodeFileHandle* handle = &this->fileHandles[handleType];
   CacheObjectMetadata postOpCacheMeta = { .cacheId = CACHE_ID_NONE };
   fhgfs_stat postOpStat;
   FhgfsIsizeHints iSizeHints;

   if(unlikely(Logger_getLogLevel(log) >= 5) )
      FhgfsOpsHelper_logOp(Log_SPAM, app, NULL, &this->vfs_inode, logContext);

   Mutex_lock(&this->fileHandlesMutex); // L O C K

   if(unlikely(!handle->refCount) )
      BEEGFS_BUG_ON(true, "refCount already 0"); // refcount already zero => bug
   else
   { // positive refCount
      handle->refCount--;

      if(!handle->refCount)
      { // we dropped the last reference => close remote
         int openFlags = FhgfsInode_handleTypeToOpenFlags(handleType);
         RemotingIOInfo ioInfo;
         const EntryInfo* entryInfo;
         PathInfo* pathInfo = NULL; // not required here
         struct FileEvent event = FILEEVENT_EMPTY;
         struct FileEvent* eventSent = NULL;
         // after our own writes, take the post-op attributes instead of refetching. Only on an
         // application's close (dentry set), not when writeback drops the last reference.
         bool wantPostOp = dentry && handleType != FileHandleType_READ;

         __FhgfsInode_initOpenIOInfo(this, handle, openFlags, pathInfo, &ioInfo);

         FhgfsInode_entryInfoReadLock(this); // LOCK EntryInfo

         entryInfo = FhgfsInode_getEntryInfo(this);

         if (handleType != FileHandleType_READ && (app->cfg->eventLogMask & EventLogMask_CLOSE))
         {
            FileEvent_init(&event, FileEventType_CLOSE_WRITE, dentry);
            eventSent = &event;
         }

         FhgfsInode_initIsizeHints(this, &iSizeHints);

         // &event is destroyed by callee
         retVal = FhgfsOpsHelper_closefileWithAsyncRetry(entryInfo, &ioInfo, eventSent,
            wantPostOp ? &postOpCacheMeta : NULL, &postOpStat);

         FhgfsInode_entryInfoReadUnlock(this); // UNLOCK EntryInfo

         LOG_DEBUG_FORMATTED(log, Log_DEBUG, logContext,
            "handleID: %s remoting complete. result: %s", handle->fileHandleID,
            FhgfsOpsErr_toErrString(retVal) );

         // clean up
         kfree(handle->fileHandleID);
         handle->needsAppendLockCleanup = false;
         AtomicInt_set(&handle->maxUsedTargetIndex, -1);
         BitStore_setSize(&handle->firstWriteDone, 0); // free extra mem from very high stripe count
      }
   }

   Mutex_unlock(&this->fileHandlesMutex); // U N L O C K

   if (postOpCacheMeta.cacheId != CACHE_ID_NONE)
      FhgfsOps_applyPostOpStat(app, &this->vfs_inode, &postOpCacheMeta, &postOpStat, &iSizeHints);

   return retVal;
}


bool FhgfsInode_hasWriteHandle(FhgfsInode* this)
{
   bool retVal = false;
   FileHandleType handleType;
   FhgfsInodeFileHandle* handle;

   Mutex_lock(&this->fileHandlesMutex); // L O C K

   handleType = FileHandleType_WRITE;
   handle = &this->fileHandles[handleType];
   if (handle->refCount)
   {
      retVal = true;
      goto out;
   }

   handleType = FileHandleType_RW;
   handle = &this->fileHandles[handleType];
   if (handle->refCount)
   {
      retVal = true;
      goto out;
   }

out:
   Mutex_unlock(&this->fileHandlesMutex); // U N L O C K

   return retVal;
}

/**
 * Remove a pid (if it existed) and decrease the numRangeLockPIDs counter.
 *
 * @return true if the pid was found (i.e. was previously added via _addRangeLockPID() ).
 */
bool FhgfsInode_removeRangeLockPID(FhgfsInode* this, int pid)
{
   bool pidExisted;

   Mutex_lock(&this->rangeLockPIDsMutex); // L O C K

   pidExisted = IntMap_erase(&this->rangeLockPIDs, pid);

   if(pidExisted)
      AtomicInt_dec(&this->numRangeLockPIDs);

   Mutex_unlock(&this->rangeLockPIDsMutex); // U N L O C K

   return pidExisted;
}

/**
 * Add a new pid (if it didn't exist already) and increased the numRangeLockPIDs counter.
 */
void FhgfsInode_addRangeLockPID(FhgfsInode* this, int pid)
{
   bool pidInserted;

   Mutex_lock(&this->rangeLockPIDsMutex); // L O C K

   pidInserted = IntMap_insert(&this->rangeLockPIDs, pid, NULL);

   if(pidInserted)
      AtomicInt_inc(&this->numRangeLockPIDs);

   Mutex_unlock(&this->rangeLockPIDsMutex); // U N L O C K
}


/**
 * Converts OPENFILE_ACCESS_... fhgfs flags to FileHandleType
 */
FileHandleType __FhgfsInode_openFlagsToHandleType(int openFlags)
{
   switch(openFlags & OPENFILE_ACCESS_MASK_RW)
   {
      case OPENFILE_ACCESS_WRITE:
      {
         return FileHandleType_WRITE;
      } break;

      case OPENFILE_ACCESS_READWRITE:
      {
         return FileHandleType_RW;
      } break;

      default:
      {
         return FileHandleType_READ;
      } break;
   }
}

/**
 * Truncates the file if OPENFILE_ACCESS_TRUNC has been specified in openFlags.
 */
FhgfsOpsErr __FhgfsInode_referenceTrunc(FhgfsInode* this, App* app, int openFlags,
      struct dentry* dentry)
{
   FhgfsOpsErr retVal = FhgfsOpsErr_SUCCESS;

   if(openFlags & OPENFILE_ACCESS_TRUNC)
   {
      struct FileEvent event = FILEEVENT_EMPTY;
      const struct FileEvent* eventSent = NULL;
      const EntryInfo* entryInfo;

      FhgfsInode_entryInfoReadLock(this); // LOCK EntryInfo

      entryInfo = FhgfsInode_getEntryInfo(this);

      if (app->cfg->eventLogMask & EventLogMask_TRUNC)
      {
         FileEvent_init(&event, FileEventType_TRUNCATE, dentry);
         eventSent = &event;
      }

      retVal = FhgfsOpsRemoting_truncfile(app, entryInfo, 0, eventSent, NULL, NULL);

      FileEvent_uninit(&event);

      FhgfsInode_entryInfoReadUnlock(this); // UNLOCK EntryInfo
   }

   return retVal;
}

/**
 * Init minimal ioInfo for mds open/close (referenceHandle/releaseHandle), so without the values
 * that are e.g. only required for read/write etc.
 */
void __FhgfsInode_initOpenIOInfo(FhgfsInode* this, FhgfsInodeFileHandle* fileHandle,
   unsigned accessFlags, PathInfo* pathInfo, RemotingIOInfo* outIOInfo)
{
   outIOInfo->app = FhgfsOps_getApp(this->vfs_inode.i_sb);

   outIOInfo->fileHandleID = fileHandle->fileHandleID;
   outIOInfo->pattern = this->pattern;

   outIOInfo->pathInfo = pathInfo;
   outIOInfo->accessFlags = accessFlags;

   outIOInfo->needsAppendLockCleanup = &fileHandle->needsAppendLockCleanup;
   outIOInfo->maxUsedTargetIndex = &fileHandle->maxUsedTargetIndex;
   outIOInfo->firstWriteDone = NULL;

   outIOInfo->userID  = i_uid_read(&this->vfs_inode);
   outIOInfo->groupID = i_gid_read(&this->vfs_inode);
#ifdef BEEGFS_NVFS
   outIOInfo->nvfs = false;
#endif
}

/**
 * Retrieve IO information for a file which was previously referenced (i.e. opened).
 *
 * Note: This may only be used by callers that have aqcuired a reference, either explicitly by
 * calling _referenceHandle() or implicitly via open (=> struct file::FsFileInfo).
 *
 * @param outIOInfo the IO info will be stored in this out-arg; no buffers will be allocated, so
 * there is no need to cleanup anything afterwards; but be sure to only use this while your
 * reference is valid.
 */
void FhgfsInode_getRefIOInfo(FhgfsInode* this, FileHandleType handleType,
   unsigned accessFlags, RemotingIOInfo* outIOInfo)
{
   FhgfsInodeFileHandle* fileHandle = &this->fileHandles[handleType];

   __FhgfsInode_initOpenIOInfo(this, fileHandle, accessFlags, &this->pathInfo, outIOInfo);

   // remaining values, which are not assigned by initOpenIOInfo()...

   outIOInfo->firstWriteDone = &fileHandle->firstWriteDone;
}

/**
 * Acquire the internal file cache lock.
 *
 * Note: remember to call the corresponding unlock method!!
 */
void FhgfsInode_fileCacheSharedLock(FhgfsInode* this)
{
   RWLock_readLock(&this->fileCacheLock);
}

void FhgfsInode_fileCacheSharedUnlock(FhgfsInode* this)
{
   RWLock_readUnlock(&this->fileCacheLock);
}

/**
 * Acquire the internal file cache lock.
 *
 * Note: remember to call the corresponding unlock method!!
 */
void FhgfsInode_fileCacheExclusiveLock(FhgfsInode* this)
{
   RWLock_writeLock(&this->fileCacheLock);
}

/**
 * Acquire the internal file cache lock if it is available immediately.
 *
 * Note: remember to call the corresponding unlock method (if the lock has been acquired)!!
 *
 * @return 1 if lock acquired, 0 if contention
 */
int FhgfsInode_fileCacheExclusiveTryLock(FhgfsInode* this)
{
   return RWLock_writeTryLock(&this->fileCacheLock);
}

void FhgfsInode_fileCacheExclusiveUnlock(FhgfsInode* this)
{
   RWLock_writeUnlock(&this->fileCacheLock);
}

/**
 * Get the current attached file cache entry.
 * Caller must hold the fileCache lock to work with this cache entry!
 */
struct CacheBuffer* Fhgfsinode_getFileCacheBuffer(FhgfsInode* this)
{
   return &this->fileCacheBuffer;
}

/**
 * Generate IDs suitable for i_ino.
 *
 * @param entryID zero-terminated string
 * @param entryIDLen entryID length without terminating zero
 */
uint64_t FhgfsInode_generateInodeID(struct super_block* sb, const char* entryID, int entryIDLen)
{
   App* app = FhgfsOps_getApp(sb);
   Config* cfg = App_getConfig(app);
   InodeIDStyle inodeIDStyle = Config_getSysInodeIDStyleNum(cfg);
   size_t hashBits; // 32 or 64 bit

   if(sizeof(ino_t) >= sizeof(uint64_t) )
      hashBits = 64;
   else
      hashBits = 32;

   /* note: iunique() or something else, which doesn't generate reproducible results isn't
      allowed here, because we need a reproducible i_ino/hashval for
      iget5_locked/__FhgfsOps_compareInodeID. */


   switch(inodeIDStyle)
   {
      case INODEIDSTYLE_Hash64HSieh:
      {
         uint64_t hashRes = HashTk_hash(HASHTK_HSIEHHASH32, hashBits, entryID, entryIDLen);

         // add terminating zero to hash buffer if resultig ID is too low
         if(unlikely(hashRes <= BEEGFS_INODE_MAXRESERVED_INO) )
            hashRes = HashTk_hash(HASHTK_HSIEHHASH32, hashBits, entryID, entryIDLen+1);

         return hashRes;

      } break;

      case INODEIDSTYLE_Hash64MD4:
      {
         uint64_t hashRes = HashTk_hash(HASHTK_HALFMD4, hashBits, entryID, entryIDLen);

         // add terminating zero to hash buffer if resultig ID is too low
         if(unlikely(hashRes <= BEEGFS_INODE_MAXRESERVED_INO) )
            hashRes = HashTk_hash(HASHTK_HALFMD4, hashBits, entryID, entryIDLen+1);

         return hashRes;
      } break;

      case INODEIDSTYLE_Hash32MD4:
      { // generate 32bit hash of fhgfs entryID string

         uint64_t hashRes = HashTk_hash32(HASHTK_HALFMD4, entryID, entryIDLen);

         // add terminating zero to hash buffer if resultig ID is too low
         if(unlikely(hashRes <= BEEGFS_INODE_MAXRESERVED_INO) )
            hashRes = HashTk_hash32(HASHTK_HALFMD4, entryID, entryIDLen+1);

         return hashRes;

      } // fall through to hsieh32bit hash on 32bit systems...

      default:
      { // generate 32bit hash of fhgfs entryID string
         uint32_t hashRes = HashTk_hash32(HASHTK_HSIEHHASH32, entryID, entryIDLen);

         // add terminating zero to hash buffer if resultig ID is too low
         if(unlikely(hashRes <= BEEGFS_INODE_MAXRESERVED_INO) )
            hashRes = HashTk_hash32(HASHTK_HSIEHHASH32, entryID, entryIDLen+1);

         return hashRes;
      }

   }
}

unsigned FhgfsInode_getCacheValidityMS(umode_t i_mode, Config* cfg)
{
   if(S_ISDIR(i_mode) )
      return Config_getTuneDirSubentryCacheValidityMS(cfg); // defaults to 1s

   return Config_getTuneFileSubentryCacheValidityMS(cfg); // defaults to 0
}
bool FhgfsInode_isCacheValid(FhgfsInode* this, umode_t i_mode, Config* cfg)
{
   unsigned cacheValidityMS;
   unsigned cacheElapsedMS;
   bool cacheValid;
   BeeCacheSession *cacheSession = NULL;
   BeeCacheSession *newSession = NULL;
   bool hasCacheObject = false;
   App* app = FhgfsOps_getApp(this->vfs_inode.i_sb);
   if (Config_getSysRemoteInvalEnabled(cfg) && !App_getInvalWatchFallback(app))
   {
      FhgfsInode_entryInfoReadLock(this);
      if (this->co)
      {
         hasCacheObject = true;
         cacheValid = CacheObject_isValid(this->co);
         rcu_read_lock();
         cacheSession = READ_ONCE(this->co->session);
         if (!cacheSession)
            cacheValid = false; // no session yet: don't cache
         else if (cacheValid)
         {
            cacheValid = BeeCacheSession_checkValid(cacheSession);
            if (!cacheValid)
               newSession = BeeCacheSession_getNewerSession(cacheSession); // safe: read lock held
         }
         rcu_read_unlock();
      }
      else
      {
         // No CacheObject → no invalidation stream for this inode → cannot
         // trust any cached state. Force a refetch.
         cacheValid = false;
      }
      FhgfsInode_entryInfoReadUnlock(this);

      if (!cacheValid && this->co && cacheSession)
      {
         // Cache not valid: invalidate the CacheObject and advance co->session
         // to the current session.
         FhgfsInode_entryInfoWriteLock(this);
         CacheObject_invalidate(this->co, 0);
         if (newSession)
         {
            BeeCacheSession* staleSession = NULL;
            spin_lock(&this->co->stateLock);
            staleSession = this->co->session;
            this->co->session = newSession;
            // New session, new meta-side sequence: the old version is not
            // comparable with it. Done under stateLock so a concurrent
            // CacheObject_invalidate can't advance the version between the
            // session swap and the reset.
            // TODO: this reset version to zero can lose an invalidation raise that landed during an RPC in flight.
            // Should be fixed by the subscription channel's version check
            atomic64_set(&this->co->version, 0);
            spin_unlock(&this->co->stateLock);
            newSession = NULL;
            if (staleSession)
               BeeCacheSession_put(staleSession);
         }
         FhgfsInode_entryInfoWriteUnlock(this);
      }
      if (newSession)
         BeeCacheSession_put(newSession);

      // without a CacheObject the inode is not cached at all, which is neither a hit nor a miss
      if (hasCacheObject)
         atomic64_inc(cacheValid ? &app->inodeCacheHits : &app->inodeCacheMisses);

      #ifdef BEEGFS_DEBUG
      if (!cacheValid)
      {
         LOG_DEBUG_FORMATTED(app->logger, Log_DEBUG, __func__, "Found invalidated inode %s", this->entryInfo.entryID);
      }
      #endif
      return cacheValid;
   }
   // Fallback to default timeout mechanism for cache invalidation.
   cacheValidityMS = FhgfsInode_getCacheValidityMS(i_mode, cfg);


   if(!cacheValidityMS) // caching disabled
      cacheValid = false;
   else
   {
      cacheElapsedMS = Time_elapsedMS(&this->dataCacheTime);
      cacheValid = cacheValidityMS > cacheElapsedMS;
   }

   return cacheValid;
}

void FhgfsInode_setParentInfo(FhgfsInode* this, NumNodeID parentNodeID)
{
   FhgfsInode_entryInfoWriteLock(this);
   FhgfsInode_setParentNodeIDUnlocked(this, parentNodeID);
   FhgfsInode_entryInfoWriteUnlock(this);
}
