#include <linux/delay.h>
#include <linux/ktime.h>
#include <linux/ratelimit.h>
#include <app/App.h>
#include <net/filesystem/FhgfsOpsRemoting.h>
#include <common/nodes/MirrorBuddyGroupMapper.h>
#include <common/toolkit/MessagingTk.h>
#include <common/toolkit/NodesTk.h>
#include <common/storage/Metadata.h> // META_ROOTDIR_ID_STR
#include <common/net/message/channel/WriteChannelMsg.h>
#include <common/net/message/channel/ReadChannelMsg.h>
#include <common/threading/BeeChannel.h>
#include <linux/workqueue.h>
#include "CacheRegistry.h"
#include "InvalReader.h"

typedef enum BeeInvalState BeeInvalState;
enum BeeInvalState
{
   BeeInvalState_Init,
   BeeInvalState_OK,
   BeeInvalState_Disabled,
   BeeInvalState_Unavail,
   BeeInvalState_NotSupp, // Note, currently unused
   BeeInvalState_CommErr,
   BeeInvalState_UnknownErr,
};

static const char *const invalstate_string[] = {
   [BeeInvalState_Init] = "Init",
   [BeeInvalState_OK] = "OK",
   [BeeInvalState_Disabled] = "Disabled",
   [BeeInvalState_Unavail] = "Unavail",
   [BeeInvalState_NotSupp] = "NotSupp",
   [BeeInvalState_CommErr] = "CommErr",
   [BeeInvalState_UnknownErr] = "UnknownErr",
};

static const LogLevel invalstate_loglevel[] = {
   [BeeInvalState_Init] = Log_NOTICE,
   [BeeInvalState_OK] = Log_NOTICE,
   [BeeInvalState_Disabled] = Log_WARNING,
   [BeeInvalState_Unavail] = Log_WARNING,
   [BeeInvalState_NotSupp] = Log_WARNING,
   [BeeInvalState_CommErr] = Log_ERR,
   [BeeInvalState_UnknownErr] = Log_ERR,
};

#define BEECACHE_CHANNEL_BUF_SIZE (64u * 1024u)
#define BEECACHE_SUB_MAX_ATTEMPTS 3
#define BEECACHE_SUB_RECORD_MAX 64
// Minimum spacing of WriteChannel messages: bounds messages and wakeups to 2000/s per meta node
// and delays a subscription by at most 500 us. With full windows that still allows 8M/s.
#define BEECACHE_SUB_MIN_INTERVAL_US 500
// power of two for BeeChannel; kmalloc rounded the old 524224 up to this anyway
#define BEECACHE_RECV_CHANNEL_SIZE (512u * 1024u)

typedef struct BeeCacheHub BeeCacheHub;
struct BeeCacheHub
{
   struct kref refcount;
   rwlock_t lock;         // protects (read session field + reference) against concurrent destruction
   BeeCacheSession *session; // most recent session for this meta node; reference held even after session invalidated
   bool terminated;  // internal flag: protected by 'lock', protects against concurrent changes
   // flag observed by external readers
   bool valid;
   // CacheId -> CacheObject for this meta node. On the hub, not the im: inodes keep
   // CacheObjects alive across im replacement, and the hub is what outlives the im.
   CacheRegistry cacheRegistry;
};

struct BeeCacheSession
{
   struct kref refcount;
   BeeCacheHub *hub;      // reference held; outlives InvalReaderPerMeta
   uint32_t readpos;
   bool valid;
   uint64_t epoch;        // from beeCacheSessionEpoch at creation, never changes
   App *app;
   BeeChannel sendChannel;
   BeeChannel recvChannel;
   struct work_struct recvWork;
   struct rcu_head rcu;   // CacheObject readers deref co->session under RCU
};

// Monotonic across all sessions of all metas, see BeeCacheSession_currentEpoch()
static atomic64_t beeCacheSessionEpoch = ATOMIC64_INIT(0);

typedef struct MsgLimiter MsgLimiter;
struct MsgLimiter
{
   struct ratelimit_state ratelimit;
   bool suppressing;
};

typedef struct InvalWorker InvalWorker;
struct InvalWorker
{
   // Thread context
   InvalReaderPerMeta *im;

   // signalled from thread
   bool terminated;

   // managing
   bool joined;
   char name[BEEGFS_TASK_COMM_LEN];
   ThreadRoutine threadRoutine;
   Thread thread;
};

struct InvalReaderPerMeta
{
   // Two threads only because the messaging is synchronous:
   // we can have only a single message in flight per thread.
   InvalWorker reader;
   InvalWorker writer;
   // Object metadata
   NumNodeID metaID;
   // Thread private state
   App *app;
   Logger *log;
   Config *cfg;
   InvalReader *inval;
   uint64_t subWindow;
   ktime_t lastSendTime;
   BeeCacheHub *hub;          // reference held; ref-counted proxy replacing invalidSession + sessionLock
   MsgLimiter msglimiter_overflow;
   BeeInvalState invalstate;
   bool resync;
   int delay_ms;

   // Thread communication data
   Mutex im_mutex;
   struct list_head im_signal_link;  // to notify main thread of state changes
   struct list_head im_list_link;  // main thread keeps all im's in here.
   bool should_terminate; // Externally triggered, signal to worker threads.

   // Inval-Reader main thread data. Protected by inval->mutex
   // restart_after_join is only valid if should_terminate;
   // it's a note for main thread to restart after the workers have terminated and the
   // object has been destroyed.
   bool restart_after_join;
};

struct InvalReader
{
   Thread thread;
   App *app;
   Config *cfg;
   Logger *log;
   Mutex mutex;  // protects fields below
   Condition cond;
   struct list_head im_list;
   struct list_head signalled_ims;
   bool terminating;
   bool fallback;
};

#define im_msgf(im, level, fmt, ...) \
      Logger_printk((im)->log, level, "InvalRd%d: " fmt, \
            (im)->metaID.value, ##__VA_ARGS__)
#ifdef LOG_DEBUG_MESSAGES
#define im_msgf_debug(...) im_msgf(__VA_ARGS__)
#else
#define im_msgf_debug(...)
#endif

static void __BeeCacheSession_applyInvalidations(struct work_struct *work)
{
   BeeCacheSession *bcs = container_of(work, BeeCacheSession, recvWork);
   App *app = bcs->app;
   CacheRegistry *registry = &bcs->hub->cacheRegistry;
   for (;;)
   {
      uint32_t inodeCount = 0;
      uint32_t dentryCount = 0;
      unsigned count = 0;
      unsigned off;
      void *buf1;
      void *buf2;
      uint32_t len1;
      uint32_t len2;
      uint32_t len;
      len = BeeChannel_peekReadable(&bcs->recvChannel, &buf1, &buf2, &len1, &len2);
      len -= len % READCHANNEL_INVAL_RECORD_SIZE;  // leave a partial record for the next round
      if (! len)
         break;
      for (off = 0; off < len; off += READCHANNEL_INVAL_RECORD_SIZE)
      {
         char straddle[READCHANNEL_INVAL_RECORD_SIZE];
         const char *rec;
         CacheId cid;
         __le64 versionLE;
         uint64_t version;
         CacheObject *co;
         if (off + READCHANNEL_INVAL_RECORD_SIZE <= len1)
            rec = (const char *) buf1 + off;
         else if (off >= len1)
            rec = (const char *) buf2 + (off - len1);
         else
         {  // record split across the wrap
            uint32_t head = len1 - off;
            memcpy(straddle, (const char *) buf1 + off, head);
            memcpy(straddle + head, buf2, READCHANNEL_INVAL_RECORD_SIZE - head);
            rec = straddle;
         }
         memcpy(&cid, rec, sizeof cid);
         memcpy(&versionLE, rec + sizeof cid, sizeof versionLE);  // may be unaligned
         version = le64_to_cpu(versionLE);
         rcu_read_lock();
         co = CacheRegistry_lookup(registry, cid);
         if (co)
            CacheObject_invalidate(co, version);
         rcu_read_unlock();
         switch (CacheId_getKind(cid) )
         {
            case CACHE_ID_KIND_INODE:  inodeCount++;  break;
            case CACHE_ID_KIND_DENTRY: dentryCount++; break;
            default: break;
         }
         count++;
      }
      LOG_DEBUG_FORMATTED(App_getLogger(app), Log_DEBUG, __func__,
            "applied %u invalidations (%u inode, %u dentry)", count, inodeCount, dentryCount);
      atomic64_fetch_add(count, &app->numRemoteInvals);
      if (inodeCount)
         atomic64_fetch_add(inodeCount, &app->numInvalsInode);
      if (dentryCount)
         atomic64_fetch_add(dentryCount, &app->numInvalsDentry);
      BeeChannel_consume(&bcs->recvChannel, len);
   }
}

static void __BeeCacheSession_notifyRecv(void *context)
{
   BeeCacheSession *bcs = (BeeCacheSession *) context;
   schedule_work(&bcs->recvWork);
}

static BeeCacheSession *BeeCacheHub_getSession(BeeCacheHub *hub)
{
   BeeCacheSession *bcs;
   read_lock(&hub->lock);
   bcs = hub->session;
   if (bcs)
      kref_get(&bcs->refcount);
   read_unlock(&hub->lock);
   return bcs;
}

static void BeeCacheHub_terminate(BeeCacheHub *hub)
{
   // terminate hub first to prevent concurrent session change
   write_lock(&hub->lock);
   hub->terminated = true;
   write_unlock(&hub->lock);

   // terminate the session too
   {
      BeeCacheSession *bcs = BeeCacheHub_getSession(hub);
      if (bcs)
      {
         BeeChannel_terminate(&bcs->sendChannel);
         BeeCacheSession_put(bcs);
      }
   }
}

static void __BeeCacheHub_unreferenced(struct kref *refcount)
{
   BeeCacheHub *hub = container_of(refcount, BeeCacheHub, refcount);
   if (hub->session)
      BeeCacheSession_put(hub->session);
   CacheRegistry_destroy(&hub->cacheRegistry);
   kfree(hub);
}

static BeeCacheHub *BeeCacheHub_create(void)
{
   BeeCacheHub *hub = beegfs_kmalloc(BeeCacheHub, GFP_KERNEL);
   if (!hub)
      return NULL;
   kref_init(&hub->refcount);
   rwlock_init(&hub->lock);
   hub->session = NULL;
   hub->terminated = false;
   hub->valid = true;
   if (!CacheRegistry_init(&hub->cacheRegistry))
   {
      kfree(hub);
      return NULL;
   }
   return hub;
}

static void BeeCacheHub_put(BeeCacheHub *hub)
{
   kref_put(&hub->refcount, __BeeCacheHub_unreferenced);
}

static void BeeCacheHub_invalidate(BeeCacheHub *hub)
{
   smp_store_release(&hub->valid, false);
}

static void __BeeCacheSession_unreferenced(struct kref *refcount)
{
   BeeCacheSession *bcs = container_of(refcount, BeeCacheSession, refcount);
   BeeCacheHub *hub = bcs->hub;
   cancel_work_sync(&bcs->recvWork);
   BeeChannel_uninit(&bcs->recvChannel);
   kfree(bcs->recvChannel.buffer);
   BeeChannel_uninit(&bcs->sendChannel);
   kfree(bcs->sendChannel.buffer);
   // deferred: CacheObject readers deref co->session for its epoch under RCU
   kfree_rcu(bcs, rcu);
   BeeCacheHub_put(hub);
}

void BeeCacheSession_get(BeeCacheSession *bcs)
{
   kref_get(&bcs->refcount);
}

void BeeCacheSession_put(BeeCacheSession *bcs)
{
   kref_put(&bcs->refcount, __BeeCacheSession_unreferenced);
}

bool BeeCacheSession_checkValid(BeeCacheSession *bcs)
{
   return smp_load_acquire(&bcs->valid);
}

bool BeeCacheSession_hubIsValid(BeeCacheSession *bcs)
{
   return smp_load_acquire(&bcs->hub->valid);
}

uint64_t BeeCacheSession_getEpoch(BeeCacheSession *bcs)
{
   return bcs->epoch;
}

uint64_t BeeCacheSession_currentEpoch(void)
{
   return atomic64_read(&beeCacheSessionEpoch);
}

BeeCacheSession *BeeCacheSession_getNewerSession(BeeCacheSession *bcs)
{
   BeeCacheHub *hub = bcs->hub;
   BeeCacheSession *newer;
   read_lock(&hub->lock);
   newer = hub->session;
   if (newer && newer != bcs)
      kref_get(&newer->refcount);
   else
      newer = NULL;
   read_unlock(&hub->lock);
   return newer;
}

BeeCacheSession *InvalReader_getCurrentSession(InvalReaderPerMeta *im)
{
   return BeeCacheHub_getSession(im->hub);
}

bool BeeCacheSession_subscribe(BeeCacheSession *bcs, CacheId cacheId, uint64_t version)
{
   char record[BEECACHE_SUB_RECORD_MAX];
   SerializeCtx ctx = { record, 0 };
   bool queued = false;
   Serialization_serializeUInt64(&ctx, cacheId);
   Serialization_serializeUInt64(&ctx, version);
   if (bcs == smp_load_acquire(&bcs->hub->session) && bcs->valid)
      queued = BeeChannel_trywrite(&bcs->sendChannel, record, ctx.length);
   printk_fhgfs_debug(KERN_DEBUG, "%s: 0x%llx queued=%d\n", __func__,
         (unsigned long long) cacheId, (int) queued);
   return queued;
}

static void im_invalidate_session(InvalReaderPerMeta *im, BeeCacheSession *bcs)
{
   // reader and writer may race here: only the one that flips valid reports it
   if (bcs && xchg(&bcs->valid, false))
   {
      struct ratelimit_state *rl = &im->msglimiter_overflow.ratelimit;
#ifdef KERNEL_HAS_RATELIMIT_STATE_GET_MISS
      int missed = ratelimit_state_get_miss(rl);
#else  // before ratelimit_state_get_miss() was added, the missed field was int
      int missed = READ_ONCE(rl->missed);
#endif
      atomic64_inc(&im->app->numSessionFlips);
      im_msgf(im, Log_NOTICE, "Cache session invalidated.");
      if (missed)
      {
         im_msgf(im, Log_WARNING,
               "%d queue overflow warnings have been suppressed\n", missed);
      }
      im->msglimiter_overflow.suppressing = false;
   }
}


static bool im_new_session(InvalReaderPerMeta *im, bool valid, uint32_t readpos)
{
   bool terminated;
   BeeCacheSession *dropSession = NULL;
   BeeCacheHub *hub = im->hub;
   BeeCacheSession *bcs = beegfs_kmalloc(BeeCacheSession, GFP_KERNEL);
   char *sendBuf = beegfs_kmalloc_array(char, BEECACHE_CHANNEL_BUF_SIZE, GFP_KERNEL);
   char *recvBuf = beegfs_kmalloc_array(char, BEECACHE_RECV_CHANNEL_SIZE, GFP_KERNEL);
   if (!bcs || !sendBuf || !recvBuf)
   {
      kfree(bcs);
      kfree(sendBuf);
      kfree(recvBuf);
      return false;
   }
   kref_get(&hub->refcount);
   kref_init(&bcs->refcount);
   bcs->hub = hub;
   bcs->readpos = readpos;
   bcs->epoch = atomic64_inc_return(&beeCacheSessionEpoch);
   bcs->app = im->app;
   INIT_WORK(&bcs->recvWork, __BeeCacheSession_applyInvalidations);
   BeeChannel_init(&bcs->sendChannel, NULL, NULL, sendBuf, BEECACHE_CHANNEL_BUF_SIZE);
   BeeChannel_init(&bcs->recvChannel, __BeeCacheSession_notifyRecv, bcs,
      recvBuf, BEECACHE_RECV_CHANNEL_SIZE);
   smp_store_release(&bcs->valid, valid);

   write_lock(&hub->lock);
   terminated = hub->terminated;
   // There can be concurrent termination. We must not install a new session or
   // the termination signal can be lost by concurrent reader of the session's
   // queue.
   if (! terminated)
   {
      dropSession = hub->session;
      hub->session = bcs;
   }
   write_unlock(&hub->lock);

   if (dropSession)
   {
      BeeChannel_terminate(&dropSession->sendChannel);  // unpark the writer
      BeeCacheSession_put(dropSession);
   }

   if (terminated)
      BeeCacheSession_put(bcs);

   return ! terminated;
}

static void im_delay_next_request(InvalReaderPerMeta *im, int milliseconds)
{
   if (im->delay_ms < milliseconds)
      im->delay_ms = milliseconds;
}

static void im_signal_unlocked(InvalReaderPerMeta *im)
{
   InvalReader *inval = im->inval;
   if (list_empty(&im->im_signal_link))
   {
      list_add_tail(&im->im_signal_link, &inval->signalled_ims);
      Condition_signal(&inval->cond);
   }
}

static void im_bug_fallback(InvalReaderPerMeta *im, const char *reason)
{
   im_msgf(im, Log_ERR, "BUG: %s; falling back to timeout based caching.", reason);

   // Signal main inval thread
   App_setInvalWatchFallback(im->app);
   Mutex_lock(&im->inval->mutex);
   im_signal_unlocked(im);
   Mutex_unlock(&im->inval->mutex);

   // We want to shutdown in a controlled manner, that's why we don't terminate
   // ourselves but wait for the shutdown signal from main inval thread (following
   // Fallback signal). Maybe we could go to a degraded state until the shutdown
   // signal arrives but for now we just delay for 1 sec...
   im_delay_next_request(im, 1000);
}

static void im_invals_request(InvalReaderPerMeta *im, BeeCacheSession *bcs)
{
   App *app = im->app;
   bool resync = ! BeeCacheSession_checkValid(bcs);
   uint32_t readpos = resync ? 0 : bcs->readpos;
   ReadChannelData reply = {0};
   bool invalidate = false;
   FhgfsOpsErr rpcres;
   BeeInvalState invalstate;
   BeeChannel *recvChannel = &bcs->recvChannel;
   uint32_t readSize = BeeChannel_bytesWriteable(recvChannel);

   if (readSize < 1024)
   {
      // prevent spinning without reading anything, or reading very small
      // chunks from the server.
      // The delay of 50 ms is quite arbitrary. We should actually have a
      // callback for the writer in the BeeChannel too, to properly pace it.
      im_delay_next_request(im, 10);
      return;
   }

   if (resync && !im->resync)
   {
      im_msgf(im, Log_NOTICE, "Request new cache session with meta node.");
   }
   im->resync = resync;

   im_msgf_debug(im, Log_SPAM, "send RPC: ReadChannelMsg(readpos=%u, resync=%d)",
         readpos, resync);

   rpcres = FhgfsOpsRemoting_readChannel(app, im->metaID, 0, BeeChannel_Invalidations,
         readpos, readSize, resync, recvChannel, &reply);

   im_msgf_debug(im, Log_SPAM,
         "ReadChannel result: rpcres=%d errflags=0x%x invals=%u readpos=%u",
         rpcres, reply.errorFlags, reply.bytesRead, reply.readPos);

   if (reply.errorFlags & ReadChannel_InvalidReadPos)
   {
      im_bug_fallback(im, "Meta node signals invalid readpos");
      return;
   }

   if (rpcres == FhgfsOpsErr_COMMTIMEDOUT)
   {
      invalstate = BeeInvalState_CommErr;
   }
   else if (rpcres == FhgfsOpsErr_COMMUNICATION)
   {
      // FhgfsOpsErr_COMMUNICATION _could_ come from an older meta
      // that doesn't know the ReadChannel RPC.
      // Unfortunately with older metas, it's not possible to differentiate
      // between this and legitimate network level errors.
      invalstate = BeeInvalState_CommErr;
   }
   else if (rpcres != FhgfsOpsErr_SUCCESS)
   {
      invalstate = BeeInvalState_UnknownErr;
   }
   else if (reply.errorFlags & ReadChannel_Disabled)
   {
      invalstate = BeeInvalState_Disabled;
   }
   else if (reply.errorFlags & ReadChannel_Unavailable)
   {
      invalstate = BeeInvalState_Unavail;
   }
   else
   {
      invalstate = BeeInvalState_OK;
   }

   if (im->invalstate != invalstate)
   {
      // We are experiencing that at least after mount, the first
      // contact with meta results in CommErr. The reason why is not
      // entirely clear. To avoid spurious error log message, we suppress
      // a log message for the first error.
      if (! (im->invalstate == BeeInvalState_Init &&
             invalstate == BeeInvalState_CommErr))
      {
         LogLevel loglevel = invalstate_loglevel[invalstate];
         const char *state_string = invalstate_string[invalstate];
         im_msgf(im, loglevel, "cache state => %s", state_string);
      }
      im->invalstate = invalstate;
   }
   else if (invalstate == BeeInvalState_CommErr)
   {
      // Repeated CommErr => invalidate cache
      // This is a simple scheme to be a little robust against spurious network blips.
      // Note, we should at some point replace this by invalidating the cache
      // not after a count of errors but after we failed to get updates from
      // meta for a certain time, like N seconds. (We could also think about a
      // system based on sequence number to guarantee a partial order of
      // operations, but that would be very ambitious).
      invalidate = true;
   }

   if (rpcres != FhgfsOpsErr_SUCCESS)
   {
      im_delay_next_request(im, 1000);
   }

   if (reply.errorFlags & ReadChannel_ResyncNeeded)
   {
      im_msgf(im, Log_WARNING, "Cache synchronization lost (likely meta node restarted).");
      invalidate = true;
      im_delay_next_request(im, 500);
   }

   if (reply.errorFlags & ReadChannel_Disabled)
   {
      invalidate = true;
      im_delay_next_request(im, 3000);
   }

   if (reply.errorFlags & ReadChannel_Unavailable)
   {
      invalidate = true;
      im_delay_next_request(im, 3000);
   }

   if (reply.errorFlags & ReadChannel_QueueOverflow)
   {
      MsgLimiter *ml = &im->msglimiter_overflow;
      if (__ratelimit(&ml->ratelimit))
      {
         im_msgf(im, Log_WARNING, "Invalidation queue overflow event.");
         ml->suppressing = false;
      }
      else if (! ml->suppressing)
      {
         ml->suppressing = true;
         im_msgf(im, Log_WARNING, "Queue overflow follow-up warnings rate-limited.");
      }
      invalidate = true;
      im_delay_next_request(im, 1000);
   }

   if (invalidate)
   {
      im_invalidate_session(im, bcs);
   }
   else if (rpcres == FhgfsOpsErr_SUCCESS)
   {
      if (resync)
      {
         if (! im_new_session(im, true, reply.readPos)) // OOM?
         {
            im_delay_next_request(im, 1000);
         }
         else
         {
            im_msgf(im, Log_NOTICE, "New cache session with meta node created.");
         }
      }
      else
      {
         bcs->readpos = reply.readPos;  // acknowledge
      }
   }
}

// im must not be locked
// im->inval must be locked (this keeps im alive)
static void __im_reader_threadfunc(Thread *thread)
{
   InvalWorker *worker = container_of(thread, InvalWorker, thread);
   InvalReaderPerMeta *im = worker->im;
   for (;;)
   {
      bool should_terminate;
      Mutex_lock(&im->im_mutex);
      should_terminate = im->should_terminate;
      Mutex_unlock(&im->im_mutex);

      if (should_terminate)
      {
         break;
      }

      if (im->delay_ms)
      {
         int ms = 200;
         if (ms > im->delay_ms)
            ms = im->delay_ms;
         Thread_sleep(ms);
         im->delay_ms -= ms;
      }
      else
      {
         BeeCacheSession *bcs = BeeCacheHub_getSession(im->hub);
         if (bcs)
         {
            // should only happen on concurrent terminate
            im_invals_request(im, bcs);
            BeeCacheSession_put(bcs);
         }
      }
   }

   im_msgf(im, Log_NOTICE, "terminating.");

   Mutex_lock(&im->inval->mutex);
   Mutex_lock(&im->im_mutex);
   worker->terminated = true;
   Mutex_unlock(&im->im_mutex);
   im_signal_unlocked(im);
   Mutex_unlock(&im->inval->mutex);
   // NOTE: we must not lock im->inval->mutex or im->im_mutex from here on: the inval thread might already be waiting to join us.
}

static void __im_writer_threadfunc(Thread *thread)
{
   InvalWorker *worker = container_of(thread, InvalWorker, thread);
   InvalReaderPerMeta *im = worker->im;
   BeeCacheHub *hub = im->hub;
   unsigned attempts = 0;
   for (;;)
   {
      BeeCacheSession *bcs;
      uint32_t avail;
      void *buf1, *buf2;
      uint32_t len1, len2;
      unsigned sendLen;
      uint64_t window = 0;
      s64 waitUs;
      FhgfsOpsErr res;
      bool should_terminate;
      Mutex_lock(&im->im_mutex);
      should_terminate = im->should_terminate;
      Mutex_unlock(&im->im_mutex);
      if (should_terminate)
         break;
      bcs = BeeCacheHub_getSession(hub);
      if (! bcs)
      {
         Thread_sleep(1000);
         continue;
      }
      avail = BeeChannel_waitReadable(&bcs->sendChannel, &buf1, &buf2, &len1, &len2);
      Mutex_lock(&im->im_mutex);
      should_terminate = im->should_terminate;
      Mutex_unlock(&im->im_mutex);
      if (should_terminate)
      {
         BeeCacheSession_put(bcs);
         break;
      }
      if (! avail)
      {
         // Channel terminated.
         // (Since ! should_terminate, this must mean new session.)
         BeeCacheSession_put(bcs);
         continue;
      }
      waitUs = BEECACHE_SUB_MIN_INTERVAL_US - ktime_us_delta(ktime_get(), im->lastSendTime);
      if (waitUs > 0)
      {
         usleep_range(waitUs, waitUs + 50);
         avail = BeeChannel_peekReadable(&bcs->sendChannel, &buf1, &buf2, &len1, &len2);
      }
      // ignoring buf2/len2 currently (in case of wraparound). Only sending one slice at a time
      sendLen = (unsigned) (len1 < im->subWindow ? len1 : im->subWindow);
      im_msgf_debug(im, Log_SPAM, "WriteChannel: sending %u of %llu bytes, window %llu",
            sendLen, (unsigned long long) avail, (unsigned long long) im->subWindow);
      res = FhgfsOpsRemoting_writeChannel(im->app, im->metaID, 0, BeeChannel_Subscriptions,
            buf1, sendLen, &window);
      im->lastSendTime = ktime_get();
      im_msgf_debug(im, Log_SPAM, "WriteChannel: sent %u bytes, result %d, new window %llu",
            sendLen, (int) res, (unsigned long long) window);
      im->subWindow = window;
      if (res == FhgfsOpsErr_SUCCESS)
      {
         attempts = 0;
         BeeChannel_consume(&bcs->sendChannel, sendLen);
      }
      else
      {
         if (++attempts >= BEECACHE_SUB_MAX_ATTEMPTS)
         {
            im_msgf(im, Log_WARNING,
                  "Could not send %u subscription bytes; invalidating cache session.", sendLen);
            im_invalidate_session(im, bcs);
            attempts = 0;
         }
         Thread_sleep(1000);
      }
      BeeCacheSession_put(bcs);
   }

   im_msgf(im, Log_NOTICE, "terminating.");
   Mutex_lock(&im->inval->mutex);
   Mutex_lock(&im->im_mutex);
   worker->terminated = true;
   Mutex_unlock(&im->im_mutex);
   im_signal_unlocked(im);
   Mutex_unlock(&im->inval->mutex);
   // NOTE: we must not lock im->inval->mutex or im->im_mutex from here on: the inval thread might already be waiting to join us.
}

static void __InvalReader_terminate_im_unlocked(InvalReaderPerMeta *im)
{
   Mutex_lock(&im->im_mutex);
   im->should_terminate = true;
   Mutex_unlock(&im->im_mutex);
   BeeCacheHub_terminate(im->hub);
   im->restart_after_join = false;
}

static void __InvalReader_terminate_all_unlocked(InvalReader *inval)
{
   InvalReaderPerMeta *im;
   list_for_each_entry(im, &inval->im_list, im_list_link)
   {
      __InvalReader_terminate_im_unlocked(im);
   }
}

static void __InvalReader_init_and_start_worker_unlocked(InvalWorker *worker)
{
   InvalReaderPerMeta *im = worker->im;
   InvalReader *inval = im->inval;
   Thread_init(&worker->thread, worker->name, worker->threadRoutine);
   if (! Thread_start(&worker->thread))
   {
      Logger_logFormatted(inval->log, Log_ERR, __func__, "Failed to start %s", worker->name);
      // im must be terminated. This is correct even when the thread could not be started.
      // Another attempt will be made when receiving the next startMetaThread signal.
      // We need to manually mark the worker as terminated.
      __InvalReader_terminate_im_unlocked(im);
      worker->terminated = true;
      worker->joined = true;
      Thread_uninit(&worker->thread);
   }
}

static void __InvalReader_update_worker(InvalWorker *worker)
{
   if (worker->terminated)
   {
      if (! worker->joined)
      {
         Thread_join(&worker->thread);
         Thread_uninit(&worker->thread);
         worker->joined = true;
      }
   }
}

static void __InvalReader_init_worker(InvalReaderPerMeta *im, InvalWorker *worker,
   ThreadRoutine threadRoutine)
{
   worker->im = im;
   worker->threadRoutine = threadRoutine;
   worker->terminated = false;
   worker->joined = false;
}

static void __InvalReader_destroy_im_unlocked(InvalReaderPerMeta *im)
{
   BeeCacheSession *bcs;
   BeeCacheHub *hub = im->hub;
   if (! list_empty(&im->im_list_link))
      list_del_init(&im->im_list_link);
   write_lock(&hub->lock);
   bcs = hub->session;
   hub->session = NULL;
   write_unlock(&hub->lock);
   if (bcs)
   {
      im_invalidate_session(im, bcs);
      BeeCacheSession_put(bcs);
   }
   BeeCacheHub_invalidate(im->hub);
   atomic64_inc(&im->app->numHubDeaths);
   BeeCacheHub_put(im->hub);
   Mutex_uninit(&im->im_mutex);
   kfree(im);
}

static InvalReaderPerMeta *__InvalReader_create_im_unlocked(InvalReader *inval, NumNodeID nodeID)
{
   InvalReaderPerMeta *im = beegfs_kmalloc(InvalReaderPerMeta, GFP_KERNEL);
   BeeCacheHub *hub = BeeCacheHub_create();
   if (!im || !hub)
   {
      kfree(im);
      if (hub)
         BeeCacheHub_put(hub);
      goto error;
   }

   Mutex_init(&im->im_mutex);
   snprintf(im->reader.name, sizeof im->reader.name, BEEGFS_THREAD_NAME_PREFIX_STR "InvR%u", nodeID.value);
   snprintf(im->writer.name, sizeof im->writer.name, BEEGFS_THREAD_NAME_PREFIX_STR "InvW%u", nodeID.value);
   __InvalReader_init_worker(im, &im->reader, __im_reader_threadfunc);
   __InvalReader_init_worker(im, &im->writer, __im_writer_threadfunc);
   INIT_LIST_HEAD(&im->im_signal_link);
   INIT_LIST_HEAD(&im->im_list_link);
   im->metaID = nodeID;
   im->app = inval->app;
   im->log = inval->log;
   im->cfg = inval->cfg;
   im->inval = inval;
   im->subWindow = 0;
   im->lastSendTime = 0;
   im->hub = hub;
   ratelimit_state_init(&im->msglimiter_overflow.ratelimit, 20 * HZ, 2);  // 2 warnings per 20 seconds
   im->msglimiter_overflow.suppressing = false;
   im->invalstate = BeeInvalState_Init;
   im->resync = false;
   im->delay_ms = 0;
   im->should_terminate = false;
   im->restart_after_join = false;

   if (!im_new_session(im, false, 0))
   {
      __InvalReader_destroy_im_unlocked(im);
      goto error;
   }
   list_add_tail(&im->im_list_link, &inval->im_list);
   __InvalReader_init_and_start_worker_unlocked(&im->reader);
   __InvalReader_init_and_start_worker_unlocked(&im->writer);
   im_signal_unlocked(im);
   return im;
error:
   Logger_logFormatted(inval->log, Log_ERR, __func__,
         "Failed to create beegfs_Inval%u", nodeID.value);
   return NULL;
}

static bool is_primary_or_unmirrored_unlocked(InvalReader *inval, NumNodeID nodeID)
{
   MirrorBuddyGroupMapper *groups = App_getMetaBuddyGroupMapper(inval->app);
   uint16_t groupID;
   uint16_t primaryID;

   if (!groups)
      return true;

   groupID = MirrorBuddyGroupMapper_getBuddyGroupID(groups, nodeID.value);

   if (!groupID)
      return true; // not mirrored

   primaryID = MirrorBuddyGroupMapper_getPrimaryTargetID(groups, groupID);

   return primaryID == nodeID.value;
}

static void __InvalReader_process_signalled_ims_unlocked(InvalReader *inval)
{
   while (! list_empty(&inval->signalled_ims))
   {
      InvalReaderPerMeta *im = list_first_entry(&inval->signalled_ims, InvalReaderPerMeta, im_signal_link);
      NumNodeID nodeID = im->metaID;
      bool destroy = false;
      list_del_init(&im->im_signal_link);
      Mutex_lock(&im->im_mutex);
      __InvalReader_update_worker(&im->reader);
      __InvalReader_update_worker(&im->writer);
      if (im->reader.joined && im->writer.joined)
      {
         list_del_init(&im->im_list_link);
         destroy = true;
      }
      Mutex_unlock(&im->im_mutex);

      if (destroy)
      {
         bool restart = im->restart_after_join;
         __InvalReader_destroy_im_unlocked(im);
         if (restart)
         {
            __InvalReader_create_im_unlocked(inval, nodeID);
         }
      }
   }
}

static void __InvalReader_main_thread_work_unlocked(InvalReader *inval)
{
      if (list_empty(&inval->signalled_ims))
         Condition_waitKillable(&inval->cond, &inval->mutex);
      __InvalReader_process_signalled_ims_unlocked(inval);
}

static void __InvalReader_main_threadfunc(Thread *thread)
{
   InvalReader *inval = (InvalReader*) thread;
   Logger_logFormatted(inval->log, Log_NOTICE, __func__, "InvalReader main thread running");
   Mutex_lock(&inval->mutex);
   while (! inval->terminating && ! App_getInvalWatchFallback(inval->app))
   {
      __InvalReader_main_thread_work_unlocked(inval);
   }
   if (! inval->terminating)
   {
      // fallback caching: nothing left to do, but the component stays up
      // until its owner terminates it
      inval->fallback = true;
      Logger_logFormatted(inval->log, Log_NOTICE, __func__,
            "fallback caching: stopping all per-meta threads");
      __InvalReader_terminate_all_unlocked(inval);
      while (! inval->terminating)
      {
         __InvalReader_main_thread_work_unlocked(inval);
      }
   }
   Logger_logFormatted(inval->log, Log_NOTICE, __func__, "terminate all per-meta threads");
   __InvalReader_terminate_all_unlocked(inval);
   while (! list_empty(&inval->im_list))
   {
      __InvalReader_main_thread_work_unlocked(inval);
   }
   __InvalReader_process_signalled_ims_unlocked(inval);
   Mutex_unlock(&inval->mutex);
}

static InvalReaderPerMeta *__InvalReader_find_unlocked(InvalReader *inval, NumNodeID id)
{
   InvalReaderPerMeta *im;
   list_for_each_entry(im, &inval->im_list, im_list_link)
   {
      if (im->metaID.value == id.value)
      {
         return im;
      }
   }
   return NULL;
}

BeeCacheSession *BeeCacheSession_getForNode(InvalReader *inval, NumNodeID nodeID)
{
   InvalReaderPerMeta *im;
   BeeCacheSession *bcs = NULL;
   Mutex_lock(&inval->mutex);
   im = __InvalReader_find_unlocked(inval, nodeID);
   if (im)
   {
      bcs = InvalReader_getCurrentSession(im);
   }
   Mutex_unlock(&inval->mutex);
   return bcs;
}

CacheRegistry *InvalReader_getCacheRegistryForNode(InvalReader *inval, NumNodeID nodeID)
{
   InvalReaderPerMeta *im;
   CacheRegistry *reg = NULL;
   Mutex_lock(&inval->mutex);
   im = __InvalReader_find_unlocked(inval, nodeID);
   if (im)
      reg = &im->hub->cacheRegistry;
   Mutex_unlock(&inval->mutex);
   return reg;
}

void InvalReader_terminate(InvalReader *inval)
{
   Thread_selfTerminate(&inval->thread);
   Mutex_lock(&inval->mutex);
   inval->terminating = true;
   Condition_signal(&inval->cond);
   Mutex_unlock(&inval->mutex);
}

void InvalReader_startMetaThread(InvalReader *inval, NumNodeID nodeID)
{
   InvalReaderPerMeta *im = NULL;
   int refuse;

   Logger_logFormatted(inval->log, Log_NOTICE, __func__, "called (meta=%u)", nodeID.value);
   Mutex_lock(&inval->mutex);
   refuse = inval->terminating || inval->fallback
      || ! is_primary_or_unmirrored_unlocked(inval, nodeID);
   if (! refuse)
   {
      im = __InvalReader_find_unlocked(inval, nodeID);
      if (im)
      {
         if (im->should_terminate)
         {
            im->restart_after_join = true;
         }
      }
      if (! im)
      {
         __InvalReader_create_im_unlocked(inval, nodeID);
      }
   }
   Mutex_unlock(&inval->mutex);
}

void InvalReader_stopMetaThread(InvalReader *inval, NumNodeID nodeID)
{
   InvalReaderPerMeta *im;
   Logger_logFormatted(inval->log, Log_NOTICE, __func__, "called (meta=%u)", nodeID.value);
   Mutex_lock(&inval->mutex);
   im = __InvalReader_find_unlocked(inval, nodeID);
   if (im)
   {
      __InvalReader_terminate_im_unlocked(im);
   }
   Mutex_unlock(&inval->mutex);
}

void InvalReader_updateMetaNodes(InvalReader *inval,
   NumNodeIDList *added, NumNodeIDList *removed)
{
   NumNodeIDListIter iter;

   Logger_logFormatted(inval->log, Log_NOTICE, __func__, "called.");

   for (NumNodeIDListIter_init(&iter, added);
        ! NumNodeIDListIter_end(&iter);
        NumNodeIDListIter_next(&iter))
   {
      NumNodeID nodeID = NumNodeIDListIter_value(&iter);
      InvalReader_startMetaThread(inval, nodeID);
   }
   
   for (NumNodeIDListIter_init(&iter, removed);
        ! NumNodeIDListIter_end(&iter);
        NumNodeIDListIter_next(&iter))
   {
      NumNodeID nodeID = NumNodeIDListIter_value(&iter);
      InvalReader_stopMetaThread(inval, nodeID);
   }
}

void InvalReader_destruct(InvalReader *inval)
{
   Logger_logFormatted(inval->log, Log_NOTICE, __func__, "called.");
   Thread_uninit(&inval->thread);
   Mutex_uninit(&inval->mutex);
   kfree(inval);
}

void InvalReader_construct(App *app)
{
   InvalReader *inval;
   Config *cfg = App_getConfig(app);
   Logger *log = App_getLogger(app);
   NodeStoreEx *nodes = App_getMetaNodes(app);

   if (!nodes)
   {
      Logger_logFormatted(log, Log_WARNING, __func__, "nodes is NULL");
      return;
   }

   inval = beegfs_kmalloc(InvalReader, GFP_KERNEL);
   if(! inval)
      return;

   Thread_init(&inval->thread, BEEGFS_THREAD_NAME_PREFIX_STR "InvalMain", __InvalReader_main_threadfunc);
   inval->app = app;
   inval->cfg = cfg;
   inval->log = log;
   Mutex_init(&inval->mutex);
   Condition_init(&inval->cond);
   INIT_LIST_HEAD(&inval->im_list);
   INIT_LIST_HEAD(&inval->signalled_ims);
   inval->terminating = false;
   inval->fallback = false;
   Logger_logFormatted(log, Log_NOTICE, __func__, "InvalReader started");
   app->invalReader = inval;
}
