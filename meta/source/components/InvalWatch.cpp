#include "common/storage/CacheId.h"
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <condition_variable>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <pthread.h>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include <common/app/log/LogContext.h>
#include <common/toolkit/serialization/Serialization.h>
#include <common/storage/Metadata.h>
#include <components/BeeChannel.h>
#include <components/InvalWatch.h>
#include <program/Program.h>

// 64 bytes is the cache line size on x86-64 and ARM64.
// For portability, std::hardware_destructive_interference_size (C++17) could
// be used, but compilers warn it's implementation-defined.
static constexpr size_t BEEGFS_CACHELINE_SIZE = 64;
#define BEEGFS_CACHEALIGN alignas(BEEGFS_CACHELINE_SIZE)

// The number of simultaneously connected clients won't exceed 2^16 for the
// time being. So we can do a local mapping of the 32-bit client ids commonly
// used elsewhere in the codebase (NumNodeID), to 16-bit ids that we use
// locally only in this module.
struct Id16
{
   uint16_t index;
};

// Configurable via tuneInvalWatchQueueSize;
// default is the hardcoded 4 MB.
static std::atomic<uint32_t> invalwatch_max_queue_bytes{ (uint32_t) 1 << 22 };

static constexpr uint32_t IVQ_MIN_CAPACITY = 4096;
// An emptied queue frees a larger buffer.
static constexpr uint32_t IVQ_RETAIN_CAPACITY = 64 * 1024;

// invalidation queue (per-watcher / per-session)
struct InvalQueue  // NOLINT(clang-analyzer-optin.performance.Padding)
{
   // Ring buffer holding the bytes [read_pos, write_pos), indexed by cursor & (capacity - 1).
   // capacity is 0 or a power of two, so the indexing survives the cursors wrapping around.
   std::unique_ptr<char[]> buffer;
   uint32_t capacity = 0;
   uint32_t read_pos = 0;
   uint32_t write_pos = 0;
   bool queue_overflow = false;
   bool synced = false;
   BEEGFS_CACHEALIGN std::mutex mutex;  // serializes (read or write) accesses to the buffer.
   std::condition_variable writecond;
   // A waiting reader is only woken once write_pos reaches wake_pos, not on every insert.
   bool reader_waiting = false;
   uint32_t wake_pos = 0;
   bool terminate = false;
};

static void ring_write(char *ring, uint32_t capacity, uint32_t pos, const char *src, uint32_t len)
{
   if (! len)
      return;
   uint32_t off = pos & (capacity - 1);
   uint32_t first = std::min(len, capacity - off);
   memcpy(ring + off, src, first);
   memcpy(ring, src + first, len - first);
}

static void ring_read(const char *ring, uint32_t capacity, uint32_t pos, char *dst, uint32_t len)
{
   if (! len)
      return;
   uint32_t off = pos & (capacity - 1);
   uint32_t first = std::min(len, capacity - off);
   memcpy(dst, ring + off, first);
   memcpy(dst + first, ring, len - first);
}

// Make room for size more bytes. Returns false if the buffer can't grow.
static bool ivq_reserve(InvalQueue *ivq, uint32_t size)
{
   uint32_t used = ivq->write_pos - ivq->read_pos;
   if (used + size <= ivq->capacity)
      return true;
   uint64_t capacity = ivq->capacity ? ivq->capacity : IVQ_MIN_CAPACITY;
   while (capacity < (uint64_t) used + size)
      capacity *= 2;
   if (capacity > (uint64_t{1} << 31))
      return false;
   char *buffer = new (std::nothrow) char[capacity];
   if (! buffer)
      return false;
   if (used)
   {
      uint32_t off = ivq->read_pos & (ivq->capacity - 1);
      uint32_t first = std::min(used, ivq->capacity - off);
      ring_write(buffer, capacity, ivq->read_pos, ivq->buffer.get() + off, first);
      ring_write(buffer, capacity, ivq->read_pos + first, ivq->buffer.get(), used - first);
   }
   ivq->buffer.reset(buffer);
   ivq->capacity = (uint32_t) capacity;
   return true;
}

static void ivq_insert(InvalQueue *ivq, const char *data, size_t size)
{
   std::lock_guard<std::mutex> lock(ivq->mutex);
   if (! ivq->synced || ivq->queue_overflow)
      return;

   uint32_t used = ivq->write_pos - ivq->read_pos;
   if (used + size > invalwatch_max_queue_bytes.load(std::memory_order_relaxed)
         || ! ivq_reserve(ivq, (uint32_t) size))
   {
      ivq->queue_overflow = true;
   }
   else
   {
      ring_write(ivq->buffer.get(), ivq->capacity, ivq->write_pos, data, (uint32_t) size);
      ivq->write_pos += size;
   }

   if (ivq->reader_waiting
         && (ivq->queue_overflow || (int32_t) (ivq->write_pos - ivq->wake_pos) >= 0))
      ivq->writecond.notify_one();
}

static void ivq_terminate(InvalQueue *ivq)
{
   std::lock_guard<std::mutex> lock(ivq->mutex);
   ivq->terminate = true;
   ivq->writecond.notify_one();
}

static void ivq_reset_locked(InvalQueue *ivq)
{
   ivq->buffer.reset();
   ivq->capacity = 0;
   ivq->read_pos = 0;
   ivq->write_pos = 0;
   ivq->queue_overflow = false;
   ivq->synced = false;
   ivq->writecond.notify_one();
   // NOTE: Can we clear 'terminate' too? Maybe not. But anyway this whole
   // 'reset' business is a bit weird -- maybe we should create a new queue
   // object entirely instead.
}

struct Watcher  // NOLINT(clang-analyzer-optin.performance.Padding)
{
   // TODO: if subscriptions ever hold back-references on their watcher, the
   // refcount could reach the number of subscribed InvalTargets (potentially
   // hundreds of millions). Switch to uint64_t at that point.
   std::atomic<uint32_t> refcount = 1;
   uint32_t sessionId;
   Id16 id16;
   // Mutex to ensure only one read request for this watcher is served at any
   // given time.
   // The InvalQueue itself has another mutex to serialize any access
   // (read or write) to the queue data structure.
   // But because of condvar waits (which release the mutex temporarily),
   // we can't use that mutex to protect the entire read transaction.
   // That's why we need this second mutex here.
   BEEGFS_CACHEALIGN std::mutex invalidationReadMutex;

   // on the watcher, not the socket: commContext is only a per-connection reference to this
   // shared object, and writes arrive over whichever pooled connection the client used
   BeeChannel channels[BeeChannel_Count];
};

// Wire bytes per entry. Entries are fixed-size, which is what lets the queue stay a flat byte
// buffer and lets a byte count convert back to a count.
static constexpr size_t entry_bytes_base = sizeof(CacheId);
static constexpr size_t entry_bytes = entry_bytes_base + sizeof(uint64_t);

struct InvalFanout
{
   CacheId id;
   // Position in the node-global sequence of the mutation that triggered this invalidation.
   uint64_t version = 0;
   std::vector<Id16> watchers;
   InvalFanout *next = NULL;
};

struct InvalFanoutQueue
{
   std::mutex queue_mutex;
   std::condition_variable cond;
   InvalFanout *head = NULL;
   InvalFanout *tail = NULL;
   bool terminate = false;
};

struct WatcherStore  // NOLINT(clang-analyzer-optin.performance.Padding)
{
   BEEGFS_CACHEALIGN std::mutex mutex;

   // 32-bit client id => Id16
   BEEGFS_CACHEALIGN std::unordered_map<uint32_t, Id16> id_map;

   // Id16 => Watcher
   BEEGFS_CACHEALIGN Watcher *array[1<<16];

   // keep track of unused slots in array in a fixed size ringbuffer
   BEEGFS_CACHEALIGN uint16_t free_ids[1<<16];
   BEEGFS_CACHEALIGN uint32_t free_ids_writepos;
   BEEGFS_CACHEALIGN uint32_t free_ids_readpos;

   BEEGFS_CACHEALIGN bool terminate;
};

struct InvalTarget
{
   std::mutex mutex;
   std::atomic<uint32_t> refcount = 1;
   CacheId id;                  // stable handle, echoed to clients;
                                 // kind is cache_target_kind(id) (see InvalWatch.h).
   // Identity fields. For INODE targets, only inodeId is meaningful.
   // For DENTRY targets, inodeId holds the parent inode and dentryName
   // holds the child name.
   InodeId inodeId;
   std::string dentryName;
   InvalFanout *fanout = NULL;
   /* Position in the node-global sequence of the most recent mutation to this inode. A new target
    * starts at the current sequence: every earlier mutation took a lower number, also those made
    * while nobody watched. Never 0 once allocated.
    * Protected by `mutex`. */
   uint64_t lastChangeSeq = 0;
   // target gets linked in LRU cache while refcount == 0.
   InvalTarget *lruPrev = NULL;
   InvalTarget *lruNext = NULL;
};

// Reverse-index key for dentries: (parentInode, name). Internal only -- never
// crosses the wire (dentries appear on the wire only as their CacheId).
// Indexed keys view the target's dentryName.
struct DentryKey
{
   InodeId parent;
   std::string_view name;
};

struct InodeIdHasher
{
   size_t operator()(InodeId const& k) const
   {
      auto s = std::string_view((const char *) k.buffer, sizeof k.buffer);
      return std::hash<std::string_view>()(s);
   }
};

struct InodeIdComparator
{
   bool operator()(InodeId const& a, InodeId const& b) const
   {
      return memcmp(a.buffer, b.buffer, sizeof a.buffer) == 0;
   }
};

struct DentryKeyHasher
{
   size_t operator()(DentryKey const& k) const
   {
      // parent-first; hash-combine with the name so that (D, foo) and
      // (E, foo) land in different buckets.
      size_t h = InodeIdHasher{}(k.parent);
      size_t hn = std::hash<std::string_view>()(k.name);
      h ^= hn + 0x9e3779b9 + (h << 6) + (h >> 2);
      return h;
   }
};

struct DentryKeyComparator
{
   bool operator()(DentryKey const& a, DentryKey const& b) const
   {
      // Parent-first: cheaper 12-byte memcmp and more selective than name
      // for cross-directory workloads.
      if (memcmp(a.parent.buffer, b.parent.buffer, sizeof a.parent.buffer) != 0)
         return false;
      return a.name == b.name;
   }
};

using InodeIndex   = std::unordered_map<InodeId,   InvalTarget *, InodeIdHasher,  InodeIdComparator>;
using DentryIndex  = std::unordered_map<DentryKey, InvalTarget *, DentryKeyHasher, DentryKeyComparator>;
using CacheIdIndex = std::unordered_map<CacheId, InvalTarget *>;

/* Eviction pool for InvalTarget objects.
 * This holds un-referenced inodes, which are candidates for eviction.
 * Currently this holds a single linked list of all such inodes.
 * In the future we should group inodes by eviction "score". Highest eviction
 * score objects are the primary candidates for eviction.
 * We should probably also shard the pool to allow for better concurrency.
 */
struct InvalTargetEvictionPool
{
   BEEGFS_CACHEALIGN
   InvalTarget *lruFirst = NULL;
   InvalTarget *lruLast = NULL;
};

static constexpr unsigned INVALTARGET_SHARD_COUNT = 1u << CACHE_ID_SHARD_BITS;

struct InvalTargetShard
{
   BEEGFS_CACHEALIGN std::mutex mutex;
   // Seeded from the clock: clients keep their CacheIds across a meta restart.
   uint64_t idCounter = 0;
   // Reverse indexes: identity -> target. Subscribe and invalidate hit these,
   // one lookup per call (same cost as the pre-CacheId design).
   InodeIndex  inodeTargets;
   DentryIndex dentryTargets;
   // Primary: CacheId -> target. Only touched by the Release path.
   CacheIdIndex byId;
   // set to keep track of inodes open for writing: they get no CacheId, to allow stat to go through
   std::unordered_set<InodeId, InodeIdHasher, InodeIdComparator> writeOpen;

   // LRU cache for unreferenced nodes (refcount == 0)
   InvalTargetEvictionPool evictionPool;
};

struct PerWatcherStats
{
   // written by add_target_watch, read by mon.
   // We currently accept small chance of "tearing" i.e. the variables get read and written independently.
   std::atomic<uint32_t> sessionId;
   std::atomic<uint32_t> watchedTargetCount = 0;     // current watched inodes
   std::atomic<uint64_t> numInvalidations = 0;  // cumulative invalidations sent
};

struct InvalWatchCacheStats
{
   // directly written using atomics, maybe not the most efficient
   BEEGFS_CACHEALIGN std::atomic<uint64_t> currentSubscriptionCount = 0;
   BEEGFS_CACHEALIGN std::atomic<uint32_t> currentWatcherCount = 0;
   BEEGFS_CACHEALIGN std::atomic<uint64_t> currentTargetCount = 0;
   BEEGFS_CACHEALIGN std::atomic<uint64_t> totalInvalidationsCount = 0;
   BEEGFS_CACHEALIGN std::atomic<uint64_t> currentTargetCountInode = 0;
   BEEGFS_CACHEALIGN std::atomic<uint64_t> currentTargetCountDentry = 0;
   BEEGFS_CACHEALIGN std::atomic<uint64_t> totalInvalidationsInode = 0;
   BEEGFS_CACHEALIGN std::atomic<uint64_t> totalInvalidationsDentry = 0;
   BEEGFS_CACHEALIGN std::atomic<uint64_t> currentSubscriptionCountInode = 0;
   BEEGFS_CACHEALIGN std::atomic<uint64_t> currentSubscriptionCountDentry = 0;
};

// Note, the InvalQueue array, and to a lesser degree the watcher_stats array,
// are currently separately stored, and unsynchronized from the watcher array in the watcher_store.
// This allows watchers to be deleted when there are still watch list entries in the inodes,
// and invalidations being broadcast from watch lists to invalidation queues.
// This simplifies watcher deregistration but it currently means that future
// watcher objects can inherit spurious invalidations.
BEEGFS_CACHEALIGN static WatcherStore watcher_store;
BEEGFS_CACHEALIGN static InvalQueue inval_queue_array[1<<16]; // Id16 => InvalQueue
BEEGFS_CACHEALIGN static PerWatcherStats watcher_stats[1<<16]; // Id16 => PerWatcherStats
BEEGFS_CACHEALIGN static InvalTargetShard invaltarget_shards[INVALTARGET_SHARD_COUNT];
BEEGFS_CACHEALIGN static InvalFanoutQueue inval_fanout_queue;
// Not a static object: if never joined, destroying it at exit would call std::terminate().
static std::thread *inval_fanout_thread;

/* Node-global monotonic sequence. Every mutation that triggers an invalidation takes the next
 * value, which becomes both the invalidation's version and the target's lastChangeSeq.
 *
 * Deliberately node-global rather than per-inode: an InvalTarget can be evicted and recreated
 * at any time, and a per-inode counter would restart from zero when that happens.
 *
 * 0 is not a valid sequence value; it is reserved as the "unknown" marker.
 *
 * Seeded per process in initialize_invalwatch(), not started at 0. */
BEEGFS_CACHEALIGN static std::atomic<uint64_t> inval_global_seq{0};

// The next sequence number for a change. Release: a reader that sees it (inval_current_seq) also
// sees the change, which was made before.
static uint64_t take_inval_seq()
{
   return inval_global_seq.fetch_add(1, std::memory_order_acq_rel) + 1;
}

uint64_t inval_current_seq()
{
   return inval_global_seq.load(std::memory_order_acquire);
}

BEEGFS_CACHEALIGN
static std::atomic<bool> invalwatch_enabled;
static std::atomic<uint64_t> invalwatch_max_cached_objects;

BEEGFS_CACHEALIGN static InvalWatchCacheStats inval_watch_cache_stats;

// n may be negative: unsigned wraparound makes the fetch_add a subtraction.
static void stat_add_by_kind(std::atomic<uint64_t>& inode, std::atomic<uint64_t>& dentry,
      TargetKind kind, int64_t n)
{
   switch (kind)
   {
      case TargetKind::INODE:
         inode.fetch_add((uint64_t) n, std::memory_order_relaxed);
         break;
      case TargetKind::DENTRY:
         dentry.fetch_add((uint64_t) n, std::memory_order_relaxed);
         break;
      default: break;
   }
}

static void stat_add_targets(TargetKind kind, int64_t n)
{
   InvalWatchCacheStats& s = inval_watch_cache_stats;
   s.currentTargetCount.fetch_add((uint64_t) n, std::memory_order_relaxed);
   stat_add_by_kind(s.currentTargetCountInode, s.currentTargetCountDentry, kind, n);
}

static void stat_transfer_target(TargetKind from, TargetKind to)
{
   if (from == to)
      return;
   InvalWatchCacheStats& s = inval_watch_cache_stats;
   stat_add_by_kind(s.currentTargetCountInode, s.currentTargetCountDentry, from, -1);
   stat_add_by_kind(s.currentTargetCountInode, s.currentTargetCountDentry, to, 1);
}

static void stat_add_subscriptions(TargetKind kind, int64_t n)
{
   InvalWatchCacheStats& s = inval_watch_cache_stats;
   s.currentSubscriptionCount.fetch_add((uint64_t) n, std::memory_order_relaxed);
   stat_add_by_kind(s.currentSubscriptionCountInode, s.currentSubscriptionCountDentry, kind, n);
}

static void stat_count_invalidation(TargetKind kind)
{
   InvalWatchCacheStats& s = inval_watch_cache_stats;
   s.totalInvalidationsCount.fetch_add(1, std::memory_order_relaxed);
   stat_add_by_kind(s.totalInvalidationsInode, s.totalInvalidationsDentry, kind, 1);
}


static void InvalWatch_logmsgfv(LogLevel logLevel, const char *fmt, va_list ap)
{
   char buf[1024];
   int ret = vsnprintf(buf, sizeof buf, fmt, ap);
   if (ret >= (int) sizeof buf)
      buf[sizeof buf - 1] = 0;
   LogContext("InvalWatch").log(logLevel, buf);
}

__attribute__((format(printf, 2, 3)))
static void InvalWatch_logmsgf(LogLevel logLevel, const char *fmt, ...)  // NOLINT
{
   va_list ap;
   va_start(ap, fmt);
   InvalWatch_logmsgfv(logLevel, fmt, ap);
   va_end(ap);
}

static void watcher_logmsgfv(Watcher *watcher, LogLevel logLevel, const char *fmt, va_list ap)
{
   char buf[1024];
   int ret = snprintf(buf, sizeof buf, "watcher %" PRIu32 "(%" PRIu16 "): ",
         watcher->sessionId, watcher->id16.index);
   if (ret < (int) sizeof buf)
      vsnprintf(buf + ret, sizeof buf - ret, fmt, ap);
   LogContext("InvalWatch").log(logLevel, buf);
}

__attribute__((format(printf, 3, 4)))
static void watcher_logmsgf(Watcher *watcher, LogLevel logLevel, const char *fmt, ...)  // NOLINT
{
   va_list ap;
   va_start(ap, fmt);
   watcher_logmsgfv(watcher, logLevel, fmt, ap);
   va_end(ap);
}

#ifdef BEEGFS_DEBUG
#define InvalWatch_logmsgf_debug(...) InvalWatch_logmsgf(__VA_ARGS__)
#define watcher_logmsgf_debug(...) watcher_logmsgf(__VA_ARGS__)
#else
#define InvalWatch_logmsgf_debug(...)
#define watcher_logmsgf_debug(...)
#endif

// Caller must hold mutex. Mutex remains locked on return.
static std::cv_status condvar_wait_until(
      std::mutex *mutex,
      std::condition_variable *condvar,
      std::chrono::time_point<std::chrono::steady_clock> deadline)
{
   std::unique_lock<std::mutex> lock(*mutex, std::adopt_lock);
   std::cv_status status = condvar->wait_until(lock, deadline);
   lock.release();  // NOTE: does NOT unlock
   return status;
}

// Returns true on timeout; spurious wakeups are possible. Caller holds ivq->mutex.
static bool ivq_wait_locked(InvalQueue *ivq, uint32_t wakePos,
      std::chrono::time_point<std::chrono::steady_clock> deadline)
{
   ivq->reader_waiting = true;
   ivq->wake_pos = wakePos;
   bool timedOut = condvar_wait_until(&ivq->mutex, &ivq->writecond, deadline)
         == std::cv_status::timeout;
   ivq->reader_waiting = false;
   return timedOut;
}

struct Reader
{
   const unsigned char *buffer;
};

struct Writer
{
   unsigned char *buffer;
};

static bool read_char(Reader *reader, char c)
{
   assert(c != 0);
   if ((char) *reader->buffer != c)
      return false;
   ++ reader->buffer;
   return true;
}

static bool read_hex_uint32(Reader *reader, uint32_t *out)
{
   char *buffer = (char *) reader->buffer;
   char *end = NULL;
   errno = 0;
   unsigned long val = std::strtoul(buffer, &end, 16);
   if (errno || end == buffer)
      return false;
   if (val > std::numeric_limits<uint32_t>::max())
      return false;
   reader->buffer = (unsigned char *) end;
   *out = val;
   return true;
}

static void write_uint32_le(Writer *writer, uint32_t val)
{
   *writer->buffer++ = (unsigned char) (val >> 0);
   *writer->buffer++ = (unsigned char) (val >> 8);
   *writer->buffer++ = (unsigned char) (val >> 16);
   *writer->buffer++ = (unsigned char) (val >> 24);
}

bool read_inodeid(std::string const& entryID, InodeId *out)
{

   if (entryID == META_ROOTDIR_ID_STR)
   {
      // root has a non-hex entryID ("root").
      // we map it to the reserved all-zero InodeId
      // matches what is used by the NFS export path
      // (see __FhgfsOpsExport_parseEntryIDForNfsHandle)
      memset(out->buffer, 0, sizeof out->buffer);
      return true;
   }

   uint32_t a, b, c;
   Reader reader = { (unsigned char *) entryID.c_str() };
   if (! read_hex_uint32(&reader, &a))
      return false;
   if (! read_char(&reader, '-'))
      return false;
   if (! read_hex_uint32(&reader, &b))
      return false;
   if (! read_char(&reader, '-'))
      return false;
   if (! read_hex_uint32(&reader, &c))
      return false;
   Writer writer = { (unsigned char *) out->buffer };
   write_uint32_le(&writer, a);
   write_uint32_le(&writer, b);
   write_uint32_le(&writer, c);
   return true;
}

static void __delete_unreferenced_watcher_wstore_unlocked(Watcher *watcher)
{
   assert(watcher->refcount.load() == 0);
   watcher_logmsgf_debug(watcher, Log_DEBUG, "deleting unreferenced watcher");

   // TODO: we need to delete watch list entries (16-bit watcher ids) for this
   // watcher. For now, we keep the entries in the watch lists. Because the
   // whole 16-bit id space will be used before we wrap around, those ids might
   // stay linked in there for a long time. And when that happens, new watchers
   // will inherit old subscriptions. This is currently accepted because getting
   // spurious invalidations is not a correctness problem. But the bigger problem
   // is memory consumption. We will probably need to clean watch lists in a
   // background task periodically.

   Id16 id16 = watcher->id16;
   uint32_t sessionId = watcher->sessionId;

   // Make all changes, including resetting the queue and resetting the
   // monitoring data, under the wstore lock.
   assert(watcher_store.array[id16.index] == watcher);
   watcher_store.array[id16.index] = NULL;
   watcher_store.id_map.erase(sessionId);
   watcher_store.free_ids[(uint16_t) watcher_store.free_ids_writepos ++] = id16.index;
   // reset inval queue.
   {
      InvalQueue *ivq = &inval_queue_array[id16.index];
      ivq->mutex.lock();
      ivq_reset_locked(ivq);
      ivq->mutex.unlock();
   }
   // reset monitoring data
   watcher_stats[id16.index].sessionId.store(0, std::memory_order_relaxed);
   watcher_stats[id16.index].numInvalidations.store(0, std::memory_order_relaxed);
   watcher_stats[id16.index].watchedTargetCount.store(0, std::memory_order_relaxed);
   //
   inval_watch_cache_stats.currentWatcherCount.fetch_sub(1, std::memory_order_relaxed);

   delete watcher;
}

void put_watcher(Watcher *watcher)
{
   uint32_t refcount = watcher->refcount.fetch_sub(1, std::memory_order_acq_rel) - 1;
   watcher_logmsgf_debug(watcher, Log_DEBUG, "put_watcher(): new refcount=%" PRIu32, refcount);
   if (refcount == 0)
   {
      // New concurrent inc-refs could still happen (lookup_watcher())
      // Lock the watcher store and check again.
      watcher_store.mutex.lock();
      if (watcher->refcount.load(std::memory_order_relaxed) == 0)
      {
         __delete_unreferenced_watcher_wstore_unlocked(watcher);
      }
      watcher_store.mutex.unlock();
   }
}

// Force the client to resync. Used when watch registration fails (OOM) —
// the client was never registered for future invalidations, so its cached
// data may become stale without notification.
//
// NOTE: setting synced=false semantically implies a meta restart, which is
// not the actual cause. This is a deliberate approximation — the client's
// response (full resync) is correct even if the reason is imprecise.
// A proper per-cause signal would require a protocol extension. TODO.
//
// NOTE: this does not relieve memory pressure. Watch list entries
// referencing this watcher are not cleaned up; that requires a future
// background cleanup mechanism.
static void force_watcher_resync(Watcher *watcher)
{
   InvalQueue *ivq = &inval_queue_array[watcher->id16.index];
   ivq->mutex.lock();
   ivq_reset_locked(ivq);
   ivq->mutex.unlock();
   watcher_logmsgf(watcher, Log_WARNING, "Forced resync due to OOM in watch registration");
}

uint32_t get_watcher(Watcher *watcher)
{
   uint32_t oldcount = watcher->refcount.fetch_add(1, std::memory_order_relaxed);
   return oldcount + 1;
}

static constexpr size_t subscription_record_bytes = sizeof(CacheId) + sizeof(uint64_t);
static constexpr size_t subscriptions_channel_max_bytes = 64 * 1024;

static void queue_invalidation(Id16 id16, CacheId id, uint64_t version)
{
   InvalQueue *ivq = &inval_queue_array[id16.index];
   char wire[entry_bytes];
   uint64_t versionLE = HOST_TO_LE_64(version);

   memcpy(wire, (const char *) &id, entry_bytes_base);
   memcpy(wire + entry_bytes_base, &versionLE, sizeof versionLE);

   ivq_insert(ivq, wire, entry_bytes);
}

// BeeChannel notify callback, runs synchronously in the WriteChannel handler.
static void subscriptions_drain(void *context)
{
   Watcher *watcher = (Watcher *) context;
   BeeChannel *chan = &watcher->channels[BeeChannel_Subscriptions];
   for (;;)
   {
      const char *data = chan->buffer.data();
      unsigned taken;
      {
         std::lock_guard<std::mutex> lock(chan->mutex);
         unsigned len = chan->buffer.size();
         taken = len - len % subscription_record_bytes;
         if (! taken)
         {  // clearing under the same lock the writer appends under: no lost wakeup
            chan->draining = false;
            break;
         }
      }
      watcher_logmsgf_debug(watcher, Log_DEBUG, "%u subscriptions",
            taken / (unsigned) subscription_record_bytes);
      for (unsigned off = 0; off < taken; off += subscription_record_bytes)
      {
         CacheId cacheId;
         uint64_t version;
         uint64_t current = 0;
         InvalTarget *target;
         Deserializer des(data + off, subscription_record_bytes);
         des % cacheId;
         des % version;
         target = find_invaltarget_by_cacheid(cacheId);
         if (! target)
         {  // target evicted since the RPC minted the id: the client's copy is stale
            watcher_stats[watcher->id16.index].numInvalidations.fetch_add(1,
                  std::memory_order_relaxed);
            queue_invalidation(watcher->id16, cacheId, 0);
            continue;
         }
         add_target_watch(target, watcher, version, &current);
         put_invaltarget(target);
         // The RPC sampled the version, the watch starts only now. Anything that
         // changed in between would never be reported, so report it here; the
         // watch isn't armed then, the client's refetch subscribes again.
         if (current > version)
         {
            watcher_stats[watcher->id16.index].numInvalidations.fetch_add(1,
                  std::memory_order_relaxed);
            queue_invalidation(watcher->id16, cacheId, current);
         }
      }
      BeeChannel_consume(chan, taken);
   }
}

BeeChannel *watcher_channel(Watcher *watcher, uint32_t channelId)
{
   if (channelId >= BeeChannel_Count || ! watcher->channels[channelId].notify)
      return NULL;
   return &watcher->channels[channelId];
}

Watcher *lookup_watcher(uint32_t sessionId)
{
   if (!invalwatch_enabled.load(std::memory_order_relaxed))  // check required?
      return NULL;
   bool terminate = false;
   Watcher *watcher = NULL;
   uint32_t refcount;
   watcher_store.mutex.lock();
   {
      terminate = watcher_store.terminate;
      if (terminate)
      {
         goto out_wstore_unlock;
      }

      auto it = watcher_store.id_map.find(sessionId);
      if (it != watcher_store.id_map.end())
      {
         uint16_t idval = it->second.index;
         watcher = watcher_store.array[idval];
         refcount = get_watcher(watcher); // this must happen under the wstore lock!
      }
      else
      {
         if (watcher_store.free_ids_readpos == watcher_store.free_ids_writepos)
         {
            // no free slots available.
            // Give up and return NULL pointer.
            // NOTE: For the future we can consider evicting a watcher from the
            // 16-bit registration space to make room for a new one.
            // We would still keep the object around and linked using the 32-bit
            // session id, but marked as invalid.
            goto out_wstore_unlock;
         }

         uint16_t idval = watcher_store.free_ids[(uint16_t) watcher_store.free_ids_readpos];

         // OOM must not escape with the wstore lock held. Give up like with no free slot; the
         // id is only taken on success.
         try
         {
            watcher = new Watcher;
            watcher->sessionId = sessionId;
            watcher->id16 = {idval};
            BeeChannel_init(&watcher->channels[BeeChannel_Subscriptions],
               subscriptions_drain, watcher, subscriptions_channel_max_bytes);
            watcher_store.id_map.emplace(sessionId, Id16{idval});
         }
         catch (std::bad_alloc&)
         {
            delete watcher;
            watcher = NULL;
            goto out_wstore_unlock;
         }
         watcher_store.free_ids_readpos ++;

         refcount = watcher->refcount.load();
         assert(refcount == 1);

         assert(watcher_store.array[idval] == NULL);
         watcher_store.array[idval] = watcher;

         {
            InvalQueue *ivq = &inval_queue_array[idval];
            ivq->mutex.lock();
            assert(ivq->capacity == 0); // should be reset
            assert(ivq->read_pos == 0 && ivq->write_pos == 0); // should be reset
            assert(ivq->queue_overflow == false);  // should be reset
            assert(!ivq->synced); // should be reset
            ivq->mutex.unlock();
         }

         // make sure counters are reset... TODO review this, we shouldn't have to resort to such "safety measures"
         watcher_stats[idval].sessionId.store(sessionId, std::memory_order_relaxed);
         watcher_stats[idval].watchedTargetCount.store(0, std::memory_order_relaxed);
         watcher_stats[idval].numInvalidations.store(0, std::memory_order_relaxed);

         inval_watch_cache_stats.currentWatcherCount.fetch_add(1, std::memory_order_relaxed);
      }
   }
out_wstore_unlock:
   watcher_store.mutex.unlock();

   if (watcher)
   {
      InvalWatch_logmsgf_debug(Log_DEBUG,
            "lookup_watcher(%" PRIu32 "): "
            "Id16=%" PRIu16 " refcount=%" PRIu32,
            watcher->sessionId, watcher->id16.index, refcount);
   }
   else if (terminate)
   {
      InvalWatch_logmsgf_debug(Log_DEBUG,
            "lookup_watcher(sessionId=%" PRIu32 ") failed: "
            "system shutting down", sessionId);
   }
   else
   {
      InvalWatch_logmsgf(Log_WARNING,
            "lookup_watcher() failed: sessionID %" PRIu32, sessionId);
   }
   return watcher;
}

static void initialize_watcher_store()
{
   for (uint32_t i = 0; i < 1<<16; i++)
      watcher_store.free_ids[i] = (uint16_t) i;
   watcher_store.free_ids_readpos = 0;
   watcher_store.free_ids_writepos = 1 << 16;
   watcher_store.terminate = false;
}

static void fanout_invals(InvalFanout *list)
{
   // For each 16-bit watcher id in each watch set, we only access the static
   // inval_queue_array[] and watcher_stats[] arrays (indexed by Id16), which
   // are always valid. We do NOT dereference Watcher* pointers here;
   // the watcher object itself may have been deleted in the meantime.

   for (InvalFanout *entry = list; entry != NULL; )
   {
      InvalFanout *next = entry->next;
      CacheId id = entry->id;
      // Built once for all watchers of this inode. inodeId is already little-endian
      // from read_inodeid().
      char wire[entry_bytes];
      uint64_t versionLE = HOST_TO_LE_64(entry->version);
      static_assert(sizeof(id) == entry_bytes_base, "CacheId must fill the entry's id bytes");
      memcpy(wire, (char *) &id, sizeof(id));
      memcpy(wire + entry_bytes_base, &versionLE, sizeof versionLE);

      for (Id16 id16 : entry->watchers)
      {
         // Update stats
         watcher_stats[id16.index].numInvalidations.fetch_add(1, std::memory_order_relaxed);
         watcher_stats[id16.index].watchedTargetCount.fetch_sub(1, std::memory_order_relaxed);
         // push invalidations to watcher
         InvalQueue *ivq = &inval_queue_array[id16.index];
         ivq_insert(ivq, wire, entry_bytes);
      }

      if (! entry->watchers.empty())
         stat_add_subscriptions(cache_target_kind(id), -(int64_t) entry->watchers.size());
      delete entry;
      entry = next;
   }
}

// Producers only signal when the queue turns non-empty. Sleeping before taking the queue keeps
// it non-empty meanwhile, so the producers of a batch don't signal at all. The delay bounds the
// wakeups to 5000/s and delays an invalidation by at most that much.
static constexpr unsigned FANOUT_BATCH_DELAY_US = 200;

static void fanout_thread()
{
   InvalFanoutQueue *fq = &inval_fanout_queue;
   pthread_setname_np(pthread_self(), "InvalFanout");
   std::unique_lock<std::mutex> lock(fq->queue_mutex);
   for (;;)
   {
      fq->cond.wait(lock, [fq] { return fq->head || fq->terminate; });
      if (! fq->head)
         break;
      if (! fq->terminate)
      {
         lock.unlock();
         std::this_thread::sleep_for(std::chrono::microseconds(FANOUT_BATCH_DELAY_US));
         lock.lock();
      }
      InvalFanout *list = fq->head;
      fq->head = NULL;
      fq->tail = NULL;
      lock.unlock();
      fanout_invals(list);
      lock.lock();
   }
}

static unsigned shard_of_hash(size_t h)
{
   static_assert(sizeof(size_t) * 8 >= CACHE_ID_SHARD_BITS, "hash too narrow");
   return (unsigned) (h >> (sizeof(size_t) * 8 - CACHE_ID_SHARD_BITS));
}

static unsigned shard_of_inode(InodeId const& key)
{
   return shard_of_hash(InodeIdHasher{}(key));
}

static unsigned shard_of_dentry(DentryKey const& key)
{
   return shard_of_hash(DentryKeyHasher{}(key));
}

static InvalTargetShard *shard_of_target(InvalTarget const *target)
{
   return &invaltarget_shards[cache_id_shard(target->id)];
}

// Erase an evicted target from the correct reverse index and from byId.
// Caller must hold shard->mutex.
static void erase_target_from_indexes_locked(InvalTargetShard *shard, InvalTarget *t)
{
   shard->byId.erase(t->id);
   switch (cache_target_kind(t->id))
   {
      case TargetKind::INODE:
         shard->inodeTargets.erase(t->inodeId);
         break;
      case TargetKind::DENTRY:
         shard->dentryTargets.erase(DentryKey{t->inodeId, t->dentryName});
         break;
      case TargetKind::NONE:
         // unreachable: no mint site produces kind=NONE
         assert(false && "erase_target_from_indexes_locked: kind=NONE");
         break;
   }
}

// Allocate a fresh InvalTarget or recycle one from the LRU. Assigns the
// CacheId; caller sets natural-key fields and inserts into the appropriate
// reverse index + byId.
// Precondition: shard->mutex held. Returns NULL if no target can be obtained
// (cap reached and LRU empty).
static InvalTarget *alloc_new_target_locked(InvalTargetShard *shard, TargetKind kind)
{
   InvalTarget *target = NULL;
   bool recycled = false;
   uint64_t maxCachedObjects = invalwatch_max_cached_objects.load(std::memory_order_relaxed);
   uint64_t shardMax = (maxCachedObjects + INVALTARGET_SHARD_COUNT - 1)
      / INVALTARGET_SHARD_COUNT;
   size_t shardTargets = shard->inodeTargets.size() + shard->dentryTargets.size();
   if (shardTargets < shardMax)
   {
      target = new InvalTarget;
   }
   else
   {
      InvalTargetEvictionPool *evictionPool = &shard->evictionPool;
      if (evictionPool->lruFirst)
      {
         // Replace an unreferenced target
         InvalTarget *dropTarget = evictionPool->lruFirst;
         InvalTarget *dropNext = dropTarget->lruNext;
         evictionPool->lruFirst = dropNext;
         if (dropNext)
            dropNext->lruPrev = NULL;
         else
            evictionPool->lruLast = NULL;
         dropTarget->lruNext = NULL;

         invalidate_target(dropTarget);
         erase_target_from_indexes_locked(shard, dropTarget);
         stat_transfer_target(cache_target_kind(dropTarget->id), kind);
         recycled = true;

         // Recycle the target. Carefully re-initialize it.
         // I'd like to do *target = {} but due to the atomic uint32_t in it, seems that assignment operator is deleted.
         // We could instead delete the object and 'new' another one. But I want to avoid allocations.
         // Instead I'm calling the destructor and the constructor again, in-place.
         // This might be walking on thin ice because I don't fully understand the language semantics around this.
         dropTarget->~InvalTarget();
         target = new (dropTarget) InvalTarget();
         assert(target->fanout == NULL);
         assert(target->lruPrev == NULL);
         assert(target->lruNext == NULL);
      }
      else
      {
         // can't get a target. target stays NULL
         // should we try waiting just a little bit?
         // The wait time will serialize on an individual request context (i.e. client node)
         // so let's not try that for now.
         // TODO: log?
      }
   }

   if (target)
   {
      target->id = make_cache_id(kind, (unsigned) (shard - invaltarget_shards),
         shard->idCounter++);
      target->lastChangeSeq = inval_global_seq.load(std::memory_order_relaxed);
      if (! recycled)
         stat_add_targets(kind, 1);
   }
   return target;
}

// Roll back a target that was allocated by alloc_new_target_locked() but
// never inserted into the indexes.
// Precondition: shard->mutex held.
static void undo_alloc_new_target_locked(InvalTarget *target)
{
   stat_add_targets(cache_target_kind(target->id), -1);
   delete target;
}

// Bump refcount on a found target; if it was 0, unlink from the LRU.
// Precondition: shard->mutex held.
static void resurrect_target_locked(InvalTargetShard *shard, InvalTarget *target)
{
   // NOTE: can't use memory_order_relaxed, need precise old value.
   if (target->refcount.fetch_add(1, std::memory_order_acq_rel) != 0)
      return;
   InvalTargetEvictionPool *evictionPool = &shard->evictionPool;
   if (target->lruPrev)
      target->lruPrev->lruNext = target->lruNext;
   else
   {
      assert(evictionPool->lruFirst == target);
      evictionPool->lruFirst = target->lruNext;
   }
   if (target->lruNext)
      target->lruNext->lruPrev = target->lruPrev;
   else
   {
      assert(evictionPool->lruLast == target);
      evictionPool->lruLast = target->lruPrev;
   }
   target->lruPrev = NULL;
   target->lruNext = NULL;
}

// Get or create an INODE-kind target for `key`.
// This may:
//  - increase the reference count if the target was previously referenced.
//  - resurrect a previously referenced target (refcount == 0) from the LRU cache.
//  - cause the LRU cache to drop an unrelated unreferenced node entirely.
//  - allocate a new target if it wasn't in the cache.
InvalTarget *get_invaltarget_inode(InodeId const& key)
{
   InvalTargetShard *shard = &invaltarget_shards[shard_of_inode(key)];
   InvalTarget *target = NULL;
   std::lock_guard<std::mutex> lock(shard->mutex);
   auto it = shard->inodeTargets.find(key);
   if (it != shard->inodeTargets.end())
   {
      target = it->second;
      resurrect_target_locked(shard, target);
      return target;
   }
   try
   {
      target = alloc_new_target_locked(shard, TargetKind::INODE);
      if (!target)
         return NULL;
      target->inodeId = key;
      // dentryName stays empty for INODE targets
      shard->byId.emplace(target->id, target);
      try
      {
         shard->inodeTargets.emplace(key, target);
      }
      catch (std::bad_alloc&)
      {
         shard->byId.erase(target->id);
         throw;
      }
   }
   catch (std::bad_alloc&)
   {
      if (target)
         undo_alloc_new_target_locked(target);
      return NULL;
   }
   return target;
}

// Get or create a DENTRY-kind target for the natural key (parent, name).
// Semantics mirror get_invaltarget_inode(): allocate if missing, resurrect from LRU
// on refcount==0 hit, respect the shared cap.
static InvalTarget *get_invaltarget_dentry(InodeId const& parent, std::string const& name)
{
   DentryKey key{parent, name};
   InvalTargetShard *shard = &invaltarget_shards[shard_of_dentry(key)];
   InvalTarget *target = NULL;
   std::lock_guard<std::mutex> lock(shard->mutex);
   auto it = shard->dentryTargets.find(key);
   if (it != shard->dentryTargets.end())
   {
      target = it->second;
      resurrect_target_locked(shard, target);
      return target;
   }
   try
   {
      target = alloc_new_target_locked(shard, TargetKind::DENTRY);
      if (!target)
         return NULL;
      target->inodeId = parent;
      target->dentryName = name;  // std::string copy — can throw bad_alloc
      shard->byId.emplace(target->id, target);
      try
      {
         shard->dentryTargets.emplace(DentryKey{parent, target->dentryName}, target);
      }
      catch (std::bad_alloc&)
      {
         shard->byId.erase(target->id);
         throw;
      }
   }
   catch (std::bad_alloc&)
   {
      if (target)
         undo_alloc_new_target_locked(target);
      return NULL;
   }
   return target;
}

// Look up by the CacheId previously minted for the target. A miss means the
// target was evicted since, so whoever holds that CacheId is out of date.
InvalTarget *find_invaltarget_by_cacheid(CacheId id)
{
   InvalTargetShard *shard = &invaltarget_shards[cache_id_shard(id)];
   InvalTarget *target = NULL;
   shard->mutex.lock();
   auto it = shard->byId.find(id);
   if (it != shard->byId.end())
   {
      target = it->second;
      resurrect_target_locked(shard, target);
   }
   shard->mutex.unlock();
   return target;
}

// Lookup-only variants for the invalidation path — miss means "nobody was
// subscribed, nothing to do" and must NOT allocate.
static InvalTarget *find_invaltarget_inode(InodeId const& key)
{
   InvalTargetShard *shard = &invaltarget_shards[shard_of_inode(key)];
   InvalTarget *target = NULL;
   shard->mutex.lock();
   auto it = shard->inodeTargets.find(key);
   if (it != shard->inodeTargets.end())
   {
      target = it->second;
      resurrect_target_locked(shard, target);
   }
   shard->mutex.unlock();
   return target;
}

static InvalTarget *find_invaltarget_dentry(InodeId const& parent, std::string const& name)
{
   DentryKey key{parent, name};
   InvalTargetShard *shard = &invaltarget_shards[shard_of_dentry(key)];
   InvalTarget *target = NULL;
   shard->mutex.lock();
   auto it = shard->dentryTargets.find(key);
   if (it != shard->dentryTargets.end())
   {
      target = it->second;
      resurrect_target_locked(shard, target);
   }
   shard->mutex.unlock();
   return target;
}

void put_invaltarget(InvalTarget *target)
{
   if (! target)
      return;
   InvalTargetShard *shard = shard_of_target(target);
   InvalTargetEvictionPool *evictionPool = &shard->evictionPool;
   shard->mutex.lock();
   if (target->refcount.fetch_sub(1, std::memory_order_acq_rel) == 1)
   {
      // Target unreferenced. Put it in LRU cache (link to list). Later it will
      // be either resurrected or dropped from the cache.
      target->lruPrev = evictionPool->lruLast;
      target->lruNext = NULL;
      if (evictionPool->lruLast)
         evictionPool->lruLast->lruNext = target;
      else
         evictionPool->lruFirst = target;
      evictionPool->lruLast = target;
   }
   shard->mutex.unlock();
}

void add_target_watch(InvalTarget *target, Watcher *watcher, uint64_t clientVersion,
   uint64_t *outVersion)
{
   bool oom = false;
   bool duplicate = false;
   uint64_t version = 0;
   target->mutex.lock();
   if (target->lastChangeSeq > clientVersion)
   {
      *outVersion = target->lastChangeSeq;
      target->mutex.unlock();
      return;
   }
   InvalFanout *fanout = target->fanout;
   if (!fanout)
   {
      fanout = new (std::nothrow) InvalFanout;
      if (fanout)
      {
         fanout->id = target->id;
         target->fanout = fanout;
      }
      else
         oom = true;
   }
   if (!oom)
   {
      /* Dedup: a client that re-sends the same (cacheId, version) subscription
       * record with no intervening invalidation would otherwise grow the fanout
       * vector without bound (each invalidation also fans out to the duplicate
       * entries). 
       * Linear scan: fan-out per target is bounded by the number of distinct
       * clients caching this entry; a set-based structure is future work for
       * very hot targets. */
      for (Id16 existing : fanout->watchers)
      {
         if (existing.index == watcher->id16.index)
         {
            duplicate = true;
            break;
         }
      }
      if (!duplicate)
      {
         try { fanout->watchers.push_back(watcher->id16); }
         catch (std::bad_alloc&) { oom = true; }
      }
   }
   // Sample the version in the same lock as the subscribe.
   version = target->lastChangeSeq;
   target->mutex.unlock();

   if (oom)
   {
      // OOM: the watcher was not registered and will not receive future
      // invalidations for this target. Force a resync so it doesn't cache
      // stale data indefinitely. That also discards the version reported below.
      //
      // Also trigger invalidation to free the fanout memory, which may slightly
      // relieve memory pressure. It is unclear whether this is actually
      // helpful in practice.
      // Note: both calls must stay outside target->mutex; invalidate_target() takes it.
      force_watcher_resync(watcher);
      invalidate_target(target);
   }

   if (!duplicate && !oom)
   {
      // Bump counters only when the watcher is actually registered in the
      // fanout. The matching fetch_sub runs once per vector entry at invalidate time (see invalidate_target).
      watcher_stats[watcher->id16.index].watchedTargetCount.fetch_add(1, std::memory_order_relaxed);
      stat_add_subscriptions(cache_target_kind(target->id), 1);
   }
   if (outVersion)
      *outVersion = version;
}

void invalidate_target(InvalTarget *target, uint64_t seq)
{
   InvalFanoutQueue *fq = &inval_fanout_queue;
   InvalFanout *fanout;
   bool drain;

   /* Take this invalidation's position in the node-global sequence.
    *
    * For mutations, the caller holds the FileInode / DirInode lock
    * The eviction and OOM paths below call in without an inode lock and without a number. That
    * is safe because they only ever push the version up: a fresh sequence value necessarily
    * exceeds anything a client holds, so the invalidation is always applied.  */
   if (!seq)
      seq = take_inval_seq();

   // Detach the fanout from the target and push it to the global fanout queue.
   // Note: concurrent accesses to target->fanout protected by target->mutex.

   target->mutex.lock();
   target->lastChangeSeq = std::max(target->lastChangeSeq, seq);
   fanout = target->fanout;
   target->fanout = NULL;
   target->mutex.unlock();

   if (!fanout || fanout->watchers.empty())
   {
      delete fanout;
      return;  // no watcher needs updating
   }

   fanout->version = seq;

   fq->queue_mutex.lock();
   drain = (fq->head == NULL);
   fanout->next = NULL;
   if (fq->tail)
      fq->tail->next = fanout;
   else
      fq->head = fanout;
   fq->tail = fanout;
   fq->queue_mutex.unlock();
   if (drain)
      fq->cond.notify_one();

   stat_count_invalidation(cache_target_kind(target->id));
}

// Called with watcher->invalidationReadMutex and ivq->mutex both locked.
// result->end_pos must be initialised to request->read_pos (no progress) and
// updated to the final cursor position after actual reading.
static void read_locked(
      InvalidationReadRequest const *request,
      InvalQueue *ivq,
      std::chrono::time_point<std::chrono::steady_clock> deadlineNonEmpty,
      InvalidationReadResult *result) noexcept
{
   uint32_t read_pos = request->readPos;

   // Handle watcher resync. The watcher sets resync=true on its first request
   // and after receiving ReadChannel_ResyncNeeded.
   // Meta always honours the request: reset the invalidation queue and
   // mark the watcher as synced. The watcher sends readPos=0 on resync,
   // and after reset both ivq->read_pos and ivq->write_pos are 0,
   // so the validity check below passes naturally.
   if (request->resync)
   {
      ivq_reset_locked(ivq);
      ivq->synced = true;
   }
   else if (!ivq->synced)
   {
      // Watcher has not yet synced (most likely a meta restart event:
      // the Watcher was newly created via handshake but has not yet sent
      // resync=true). Tell it to resync.
      //
      // We do NOT clean up cached watchset entries that may still
      // reference this watcher's Id16 here; stale watchset entries will
      // naturally be discarded on the next invalidate_target()
      // for the affected inodes.
      result->resync_needed = true;
      return;
   }

   if (!IvqValidDataRange_contains({ivq->read_pos, ivq->write_pos}, read_pos))
   {
      result->invalid_read_pos = true;
      return;
   }

   if (ivq->queue_overflow)
   {
      result->queue_overflow = true;
      return;
   }

   // discard ack'ed bytes
   ivq->read_pos = read_pos;
   if (ivq->write_pos == read_pos && ivq->capacity > IVQ_RETAIN_CAPACITY)
   {
      ivq->buffer.reset();
      ivq->capacity = 0;
   }

   // wait for the requested time for the invalidation queue to become non-empty.
   while (ivq->write_pos == read_pos)
   {
      if (ivq->terminate)
      {
         result->unavailable = true;
         return;
      }
      // A reset can still land racing the timeout, and leaves ivq->read_pos
      // behind our read_pos. Check synced on both paths before leaving the loop.
      bool timedOut = ivq_wait_locked(ivq, read_pos + entry_bytes, deadlineNonEmpty);
      if (!ivq->synced)
      {
         result->resync_needed = true;
         return;
      }
      if (ivq->queue_overflow)
      {  // same answer the check above this loop would have given
         result->queue_overflow = true;
         return;
      }
      if (timedOut)
         break;
   }

   // Now the actual reading. To avoid the overhead of reading too small
   // portions, we employ a second deadline, which is supposed to be a much
   // smaller duration.

   std::chrono::time_point deadlineFillBuffer = std::chrono::steady_clock::now()
      + std::chrono::microseconds(request->waitMicrosecondsFillBuffer);

   // read invalidation entries from the queue into the output buffer
   char *buffer = (char *) request->buffer;
   uint32_t bytes_read = 0;
   // Read whole entries only, a truncated tail would leave the client unable to parse the
   // final entry, and would desynchronise every entry after it.
   uint32_t bytes_to_read = request->bufferSize - (request->bufferSize % entry_bytes);
   while (bytes_to_read)
   {
      if (ivq->write_pos == read_pos)
      {
         bool timedOut = ivq_wait_locked(ivq, read_pos + bytes_to_read, deadlineFillBuffer);
         if (!ivq->synced)  // reset landed while waiting; see the wait loop above
         {
            result->resync_needed = true;
            return;
         }
         if (timedOut)
            break;
      }
      uint32_t bytes_avail = ivq->write_pos - read_pos;
      uint32_t n = bytes_avail;
      if (n > bytes_to_read)
      {
         n = bytes_to_read;
         result->buffer_full = true;
      }
      ring_read(ivq->buffer.get(), ivq->capacity, read_pos, buffer + bytes_read, n);
      bytes_read += n;
      bytes_to_read -= n;
      read_pos += n;
   }

   result->bytes_read = bytes_read;
   // Exact: only whole entries are ever copied above.
   result->num_entries = bytes_read / entry_bytes;
   result->end_pos = read_pos;
}

static void read_invalidations_internal(
      InvalidationReadRequest const *request,
      InvalidationReadResult *result)
{
   Watcher *watcher = request->watcher;
   InvalQueue *ivq = &inval_queue_array[watcher->id16.index];

   if (!invalwatch_enabled.load(std::memory_order_relaxed))
   {
      result->unavailable = true;
   }
   else
   {
      auto deadlineNonEmpty = std::chrono::steady_clock::now()
         + std::chrono::microseconds(request->waitMicrosecondsNonEmpty);
      // 1. Take watch->invalidationReadMutex. The purpose is to serialize read
      // accesses entirely. There should usually not be multiple parallel
      // attempts to read from the queue from any client machines: each client
      // should have a single in flight read per meta node. But of course we
      // don't control the client, so serializing the reads is required for
      // correctness/safety.
      //
      // 2. Take ivq->mutex. This will prevent any concurrent writes to the
      // queue while we do memory copy operations. The reason why taking
      // ivq->mutex alone is not sufficient (why we had to do step 1) is that
      // we will temporarily give up ivq->mutex while while waiting
      // (condvar-wait) for more data to be written into the queue.
      watcher->invalidationReadMutex.lock();
      ivq->mutex.lock();
      read_locked(request, ivq, deadlineNonEmpty, result);
      ivq->mutex.unlock();
      watcher->invalidationReadMutex.unlock();
   }

   if (result->queue_overflow)
   {
      watcher_logmsgf(watcher, Log_WARNING, "InvalQueue overflow");
   }
}

void read_invalidations(InvalidationReadRequest const *request,
      InvalidationReadResult *out_result)
{
   InvalidationReadResult result = {};
   result.end_pos = request->readPos;  // preset result for error case

   if (request->watcher == NULL)
   {
      // Handle NULL watcher. We should not accept a NULL watcher ideally
      // but due to code organization we have to enable it here (after invalwatch_enabled test).
      // Two possibilities:
      //  - InvalWatch disabled by config. That currently caused Handshake to fail, resulting in NULL watcher
      //    => send "disabled" flag.
      //  - watcher did not actually attempt handshake.
      //    It shouldn't happen happen in practice, but proper handling would be to send some "invalid input" error.
      //    => send "unavailable" for now, just like we do when there is concurrent shutdown.
      if (! Program::getApp()->getConfig()->getSysRemoteInvalEnabled())
      {
         result.disabled = true;
      }
      else
      {
         result.unavailable = true;
      }
   }
   else
   {
      read_invalidations_internal(request, &result);
   }
   *out_result = result;
}

// -----------------------------------------------------------------------------
// Public API 
// -----------------------------------------------------------------------------

// Sample the version the same way add_target_watch() does. 
// Watch is armed at version reported if watchFor is set (after postOpStat)
static CacheId mint_cacheid(InvalTarget *target, uint64_t *outVersion, Watcher *watchFor)
{
   CacheId cid;
   if (! target)
      return CACHE_ID_NONE;
   if (watchFor) // no client version yet, so the watch is always armed
      add_target_watch(target, watchFor, UINT64_MAX, outVersion);
   target->mutex.lock();
   cid = target->id;
   if (outVersion && !watchFor)
      *outVersion = target->lastChangeSeq;
   target->mutex.unlock();
   put_invaltarget(target);
   return cid;
}

CacheId mint_inode_cacheid(InodeId const& id, uint64_t *outVersion, Watcher *watchFor)
{
   CacheId cid = mint_cacheid(get_invaltarget_inode(id), outVersion, watchFor);
   if (cid == CACHE_ID_NONE)
      return cid;

   // checked if inode is open for write after the version was taken
   // done to return CACHE_ID_NONE for open files to allow stat to storage 
   InvalTargetShard *shard = &invaltarget_shards[shard_of_inode(id)];
   std::lock_guard<std::mutex> lock(shard->mutex);
   if (!shard->writeOpen.count(id))
      return cid;

   if (outVersion)
      *outVersion = 0;
   return CACHE_ID_NONE;
}

void set_inode_write_open(std::string const& entryID, bool open)
{
   InodeId key;
   if (!read_inodeid(entryID, &key))
      return;

   InvalTargetShard *shard = &invaltarget_shards[shard_of_inode(key)];
   {
      std::lock_guard<std::mutex> lock(shard->mutex);
      try
      {
         if (open)
            shard->writeOpen.insert(key);
         else
            shard->writeOpen.erase(key);
      }
      catch (std::bad_alloc&)
      { // not tracked: clients may cache it while it is open, as without this
      }
   }

   // After the insert: a mint that took its version after this invalidation finds the inode in
   // writeOpen, an earlier one has an older version and is invalidated by this.
   if (open)
      invalidate_inode(key);
}

CacheId mint_dentry_cacheid(InodeId const& parent, std::string const& name, uint64_t *outVersion)
{
   return mint_cacheid(get_invaltarget_dentry(parent, name), outVersion, NULL);
}

void invalidate_inode(InodeId const& id)
{
   if (!invalwatch_enabled.load(std::memory_order_relaxed))
      return;
   // Taken before the lookup, also when nobody watches: a target created after the lookup then
   // starts above this change.
   uint64_t seq = take_inval_seq();
   InvalTarget *target = find_invaltarget_inode(id);
   if (target)
   {
      // Callers hold a FileInode/DirInode lock; no additional target lock needed.
      invalidate_target(target, seq);
      put_invaltarget(target);
   }
}

void invalidate_dentry(InodeId const& parent, std::string const& name)
{
   if (!invalwatch_enabled.load(std::memory_order_relaxed))
      return;
   uint64_t seq = take_inval_seq(); // see invalidate_inode()
   InvalTarget *target = find_invaltarget_dentry(parent, name);
   if (target)
   {
      invalidate_target(target, seq);
      put_invaltarget(target);
   }
}

// -----------------------------------------------------------------------------
// Legacy entryID-string wrappers. Kept for existing call sites; new code
// should call invalidate_inode directly.
// -----------------------------------------------------------------------------

bool invalidate_target_by_entryid(std::string const& entryID)
{
   if (!invalwatch_enabled.load(std::memory_order_relaxed))
      return true;
   InodeId key;
   if (!read_inodeid(entryID, &key))
      return false;
   // NOTE: existing behaviour was to allocate a target on invalidate even if
   // no watcher had subscribed (via get_invaltarget_inode). The new invalidate_inode
   // is lookup-only: a miss is treated as "nobody subscribed, nothing to do,"
   // which is a strict improvement (avoids allocating a target that is
   // immediately dropped into the LRU). Return true unconditionally to preserve
   // the wrapper's boolean contract.
   invalidate_inode(key);
   return true;
}

bool invalidate_dentry_by_parent_entryid(std::string const& parentEntryID,
   std::string const& name)
{
   if (!invalwatch_enabled.load(std::memory_order_relaxed))
      return true;
   InodeId parentKey;
   if (!read_inodeid(parentEntryID, &parentKey))
      return false;
   invalidate_dentry(parentKey, name);
   return true;
}

void get_invalwatch_mon_data(InvalWatchStat* out)
{
   InvalWatchStat iws;
   for (uint32_t i = 0; i < (1 << 16); i++)
   {
      uint32_t sessionId = watcher_stats[i].sessionId.load(std::memory_order_relaxed);
      uint32_t watched = watcher_stats[i].watchedTargetCount.load(std::memory_order_relaxed);
      uint64_t invalidations = watcher_stats[i].numInvalidations.load(std::memory_order_relaxed);
      if (watched > 0 || invalidations > 0)
         iws.perWatcherData.push_back({sessionId, watched, invalidations});
   }
   iws.numWatchers = inval_watch_cache_stats.currentWatcherCount.load(std::memory_order_relaxed);
   iws.numTargets = inval_watch_cache_stats.currentTargetCount.load(std::memory_order_relaxed);
   *out = std::move(iws);
}

void initialize_invalwatch(uint64_t maxCachedObjects, uint32_t maxQueueBytes)
{
   initialize_watcher_store();
   inval_global_seq.store(
      (uint64_t) std::chrono::system_clock::now().time_since_epoch().count(),
      std::memory_order_relaxed);
   uint64_t idSeed = (uint64_t) std::chrono::duration_cast<std::chrono::microseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
   for (InvalTargetShard& shard : invaltarget_shards)
      shard.idCounter = idSeed;
   invalwatch_max_cached_objects = maxCachedObjects;
   if (maxQueueBytes)
      invalwatch_max_queue_bytes = maxQueueBytes;
   inval_fanout_thread = new std::thread(fanout_thread);
   invalwatch_enabled.store(true);
}

void stop_invalwatch()
{
   watcher_store.mutex.lock();
   {
      watcher_store.terminate = true;
      // 'terminate' all invalidation queues, interrupting all threads that are
      // reading them.
      for (auto it : watcher_store.id_map)
      {
         Id16 id16 = it.second;
         InvalQueue *ivq = &inval_queue_array[id16.index];
         ivq_terminate(ivq);
      }
   }
   watcher_store.mutex.unlock();

   {
      std::lock_guard<std::mutex> lock(inval_fanout_queue.queue_mutex);
      inval_fanout_queue.terminate = true;
   }
   inval_fanout_queue.cond.notify_one();
}

void join_invalwatch()
{
   if (! inval_fanout_thread)
      return;
   inval_fanout_thread->join();
   delete inval_fanout_thread;
   inval_fanout_thread = NULL;
}
