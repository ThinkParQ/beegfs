#ifndef APP_H_
#define APP_H_

#include <app/config/MountConfig.h>
#include <common/toolkit/list/PointerListIter.h>
#include <common/toolkit/list/StrCpyListIter.h>
#include <common/toolkit/list/UInt16ListIter.h>
#include <common/net/sock/NicAddressList.h>
#include <common/threading/AtomicInt.h>
#include <common/threading/Mutex.h>
#include <common/threading/Thread.h>
#include <common/Common.h>
#include <toolkit/BitStore.h>
#include <linux/fs.h>


// program return codes
#define APPCODE_NO_ERROR               0
#define APPCODE_PROGRAM_ERROR          1
#define APPCODE_INVALID_CONFIG         2
#define APPCODE_INITIALIZATION_ERROR   3
#define APPCODE_RUNTIME_ERROR          4

// forward declarations
struct Config;
struct Logger;
struct DatagramListener;
struct InternodeSyncer;
struct AckManager;
struct InvalReader;
struct Flusher;
struct Node;
struct NodeStoreEx;
struct TargetMapper;
struct MirrorBuddyGroupMapper;
struct TargetStateStore;
struct NoAllocBufferStore;
struct AcknowledgmentStore;
struct NetFilter;
struct NicAddressFilter;
struct InodeRefStore;
struct StatFsCache;



struct App;
typedef struct App App;


void App_init(App* this, struct super_block *sb, MountConfig* mountConfig);
void App_uninit(App* this);

int App_run(App* this);
void App_stop(App* this);

bool __App_initDataObjects(App* this, MountConfig* mountConfig);
bool __App_initInodeOperations(App* this);
bool __App_initLocalNodeInfo(App* this);
bool __App_initComponents(App* this);
void __App_startComponents(App* this);
void __App_stopComponents(App* this);
void __App_joinComponents(App* this);
void __App_waitForComponentTermination(App* this, Thread* component);

void __App_logInfos(App* this);

bool __App_mountServerCheck(App* this);

bool App_findAllowedInterfaces(App* this, NicAddressList* nicList);
void App_findAllowedRDMAInterfaces(App* this, NicAddressList* nicList, NicAddressList* rdmaNicList);

// external getters & setters
const char* App_getVersionStr(void);
void App_updateLocalInterfaces(App* app, NicAddressList* nicList);
char* App_cloneFsUUID(App* this);
void App_updateFsUUID(App* this, const char* fsUUID);
void App_cloneLocalNicList(App* this, NicAddressList* nicList);
void App_cloneLocalRDMANicList(App* this, NicAddressList* rdmaNicList);

// inliners
static inline struct Logger* App_getLogger(App* this);
static inline struct Config* App_getConfig(App* this);
static inline struct MountConfig* App_getMountConfig(App* this);
static inline struct NetFilter* App_getNetFilter(App* this);
static inline struct NetFilter* App_getTcpOnlyFilter(App* this);
static inline NicAddressList* App_getLocalRDMANicListLocked(App* this);
/**
 * Called when access to the nicList is required but doesn't
 * want the overhead of a clone operation. This locks the internel nicListMutex.
 * App_unlockNicList must later be invoked.
 */
static inline void App_lockNicList(App* this);
/**
 * Release the lock on nicListMutex acquired by App_lockNicList.
 */
static inline void App_unlockNicList(App* this);
static inline UInt16List* App_getPreferredStorageTargets(App* this);
static inline UInt16List* App_getPreferredMetaNodes(App* this);
static inline struct Node* App_getLocalNode(App* this);
static inline struct NodeStoreEx* App_getMgmtNodes(App* this);
static inline struct NodeStoreEx* App_getMetaNodes(App* this);
static inline struct NodeStoreEx* App_getStorageNodes(App* this);
static inline struct TargetMapper* App_getTargetMapper(App* this);
static inline struct MirrorBuddyGroupMapper* App_getStorageBuddyGroupMapper(App* this);
static inline struct MirrorBuddyGroupMapper* App_getMetaBuddyGroupMapper(App* this);
static inline struct TargetStateStore* App_getTargetStateStore(App* this);
static inline struct TargetStateStore* App_getMetaStateStore(App* this);
static inline struct NoAllocBufferStore* App_getCacheBufStore(App* this);
static inline struct NoAllocBufferStore* App_getPathBufStore(App* this);
static inline struct NoAllocBufferStore* App_getMsgBufStore(App* this);
static inline struct AcknowledgmentStore* App_getAckStore(App* this);
static inline struct InodeRefStore* App_getInodeRefStore(App* this);
static inline struct StatFsCache* App_getStatFsCache(App* this);
static inline struct DatagramListener* App_getDatagramListener(App* this);
static inline struct InternodeSyncer* App_getInternodeSyncer(App* this);
static inline struct AckManager* App_getAckManager(App* this);
static inline AtomicInt* App_getLockAckAtomicCounter(App* this);
static inline bool App_getInvalWatchFallback(App* this);
static inline void App_setInvalWatchFallback(App* this);
static inline bool App_getConnRetriesEnabled(App* this);
static inline void App_setConnRetriesEnabled(App* this, bool connRetriesEnabled);
static inline bool App_getNetBenchModeEnabled(App* this);
static inline void App_setNetBenchModeEnabled(App* this, bool netBenchModeEnabled);

static inline struct inode_operations* App_getFileInodeOps(App* this);
static inline struct inode_operations* App_getSymlinkInodeOps(App* this);
static inline struct inode_operations* App_getDirInodeOps(App* this);
static inline struct inode_operations* App_getSpecialInodeOps(App* this);
static inline struct super_block* App_getSuperBlock(App* this);

#ifdef BEEGFS_DEBUG
static inline size_t App_getNumRPCs(App* this);
static inline void App_incNumRPCs(App* this);
static inline size_t App_getNumRemoteReads(App* this);
static inline void App_incNumRemoteReads(App* this);
static inline size_t App_getNumRemoteWrites(App* this);
static inline void App_incNumRemoteWrites(App* this);
#endif // BEEGFS_DEBUG


struct App
{
   int appResult;
   MountConfig* mountConfig;

   struct Config*  cfg;
   struct Logger*  logger;
   const char*     fsUUID;
   Mutex           fsUUIDMutex;

   struct NetFilter* netFilter; // empty filter means "all nets allowed"
   struct NetFilter* tcpOnlyFilter; // for IPs which allow only plain TCP (no RDMA etc)
   struct NicAddressFilter* nicAddressFilter;  // empty filter means "all interfaces allowed"
   struct NicAddressFilter* rdmaNicAddressFilter;  // empty filter means "all interfaces allowed"
   UInt16List preferredMetaNodes; // empty list means "no preferred nodes => use any"
   UInt16List preferredStorageTargets; // empty list means "no preferred nodes => use any"
   // rdmaNicList contains the addresses of specific RDMA NICs to use for outbound RDMA.
   // This is only populated when the configuration specifies a list of interfaces. If this
   // list is empty, any RDMA NIC on the client may be used for outbound RDMA.
   // allowedRDMAInterfaces contains the interface names used to populate this list.
   NicAddressList rdmaNicList;
   Mutex nicListMutex;

   struct Node* localNode;
   struct NodeStoreEx* mgmtNodes;
   struct NodeStoreEx* metaNodes;
   struct NodeStoreEx* storageNodes;

   struct TargetMapper* targetMapper;
   struct MirrorBuddyGroupMapper* storageBuddyGroupMapper;
   struct MirrorBuddyGroupMapper* metaBuddyGroupMapper;
   struct TargetStateStore* targetStateStore; // map storage targets IDs to a state
   struct TargetStateStore* metaStateStore; // map mds targets (i.e. nodeIDs) to a state

   struct NoAllocBufferStore* cacheBufStore; // for buffered cache mode
   struct NoAllocBufferStore* pathBufStore; // for dentry path lookups
   struct NoAllocBufferStore* msgBufStore; // for MessagingTk request/response
   struct AcknowledgmentStore* ackStore;
   struct InodeRefStore* inodeRefStore;
   struct StatFsCache* statfsCache;

   struct DatagramListener* dgramListener;
   struct InternodeSyncer* internodeSyncer;
   struct AckManager* ackManager;
   struct Flusher* flusher;
   struct InvalReader* invalReader;

   // Cache monitoring counters (exported via /proc).
   atomic64_t inodeCacheHits;       // inode co attached and validated
   atomic64_t inodeCacheMisses;     // inode co attached and invalidated
   atomic64_t nfs4AclCacheHits;     // ACL served from cache (positive or negative)
   atomic64_t nfs4AclCacheMisses;   // ACL cache absent or stale; refetch required
   atomic64_t numRemoteInvals;      // invalidation events dispatched (both inodes + dentries)
   atomic64_t dentryCacheHits;      // dentry co attached and validated
   atomic64_t dentryCacheMisses;    // dentry co attached but invalidated
   atomic64_t numInvalsInode;       // invalidation events dispatched (INODE kind)
   atomic64_t numInvalsDentry;      // invalidation events dispatched (DENTRY kind)
   atomic64_t numSubscribedInodes;  // current count of installed inode CacheObjects
   atomic64_t numSubscribedDentries;// current count of installed dentry CacheObjects
   atomic64_t numSessionFlips;      // BeeCacheSessions flipped from valid to invalid
   atomic64_t numHubDeaths;         // BeeCacheHubs (per-meta) torn down

   AtomicInt lockAckAtomicCounter; // used by remoting to generate unique lockAckIDs
   AtomicInt invalWatchFallback;   //flag to fall back to time-based meta cache mechanism in case of error
   volatile bool connRetriesEnabled; // changed at umount and via procfs
   bool netBenchModeEnabled; // changed via procfs to disable server-side disk read/write

   // Inode operations. Since the members of the structs depend on runtime config opts, we need
   // one copy of each struct per App object.
   struct inode_operations* fileInodeOps;
   struct inode_operations* symlinkInodeOps;
   struct inode_operations* dirInodeOps;
   struct inode_operations* specialInodeOps;

   struct super_block* superBlock;
   // AF_INET or AF_INET6
   int sockDomain;

#ifdef BEEGFS_DEBUG
   Mutex debugCounterMutex; // this is the closed tree, so we don't have atomics here (but doesn't
      // matter since this is debug info and not performance critical)

   size_t numRPCs;
   size_t numRemoteReads;
   size_t numRemoteWrites;
#endif // BEEGFS_DEBUG

};


struct Logger* App_getLogger(App* this)
{
   return this->logger;
}

struct Config* App_getConfig(App* this)
{
   return this->cfg;
}

struct MountConfig* App_getMountConfig(App* this)
{
   return this->mountConfig;
}

struct NetFilter* App_getNetFilter(App* this)
{
   return this->netFilter;
}

struct NetFilter* App_getTcpOnlyFilter(App* this)
{
   return this->tcpOnlyFilter;
}

UInt16List* App_getPreferredMetaNodes(App* this)
{
   return &this->preferredMetaNodes;
}

UInt16List* App_getPreferredStorageTargets(App* this)
{
   return &this->preferredStorageTargets;
}

void App_lockNicList(App* this)
{
   Mutex_lock(&this->nicListMutex); // L O C K
}

void App_unlockNicList(App* this)
{
   Mutex_unlock(&this->nicListMutex); // U N L O C K
}

NicAddressList* App_getLocalRDMANicListLocked(App* this)
{
   return &this->rdmaNicList;
}

struct Node* App_getLocalNode(App* this)
{
   return this->localNode;
}

struct NodeStoreEx* App_getMgmtNodes(App* this)
{
   return this->mgmtNodes;
}

struct NodeStoreEx* App_getMetaNodes(App* this)
{
   return this->metaNodes;
}

struct NodeStoreEx* App_getStorageNodes(App* this)
{
   return this->storageNodes;
}

struct TargetMapper* App_getTargetMapper(App* this)
{
   return this->targetMapper;
}

struct MirrorBuddyGroupMapper* App_getStorageBuddyGroupMapper(App* this)
{
   return this->storageBuddyGroupMapper;
}

struct MirrorBuddyGroupMapper* App_getMetaBuddyGroupMapper(App* this)
{
   return this->metaBuddyGroupMapper;
}

struct TargetStateStore* App_getTargetStateStore(App* this)
{
   return this->targetStateStore;
}

struct TargetStateStore* App_getMetaStateStore(App* this)
{
   return this->metaStateStore;
}

struct NoAllocBufferStore* App_getCacheBufStore(App* this)
{
   return this->cacheBufStore;
}

struct NoAllocBufferStore* App_getPathBufStore(App* this)
{
   return this->pathBufStore;
}

struct NoAllocBufferStore* App_getMsgBufStore(App* this)
{
   return this->msgBufStore;
}

struct AcknowledgmentStore* App_getAckStore(App* this)
{
   return this->ackStore;
}

struct InodeRefStore* App_getInodeRefStore(App* this)
{
   return this->inodeRefStore;
}

struct StatFsCache* App_getStatFsCache(App* this)
{
   return this->statfsCache;
}

struct DatagramListener* App_getDatagramListener(App* this)
{
   return this->dgramListener;
}

struct InternodeSyncer* App_getInternodeSyncer(App* this)
{
   return this->internodeSyncer;
}

struct AckManager* App_getAckManager(App* this)
{
   return this->ackManager;
}

AtomicInt* App_getLockAckAtomicCounter(App* this)
{
   return &this->lockAckAtomicCounter;
}

bool App_getInvalWatchFallback(App* this)
{
   return AtomicInt_read(&this->invalWatchFallback);
}

void App_setInvalWatchFallback(App* this)
{
   // set the fallback flag and log loudly, but only on the actual 0->1 transition
   if (AtomicInt_compareAndSwap(&this->invalWatchFallback, 0, 1) == 0)
   {
      printk_fhgfs(KERN_WARNING,
         "Client meta cache invalidation DISABLED: falling back to time-based metadata caching "
         "for the lifetime of this mount.\n");
   }
}

bool App_getConnRetriesEnabled(App* this)
{
   return this->connRetriesEnabled;
}

void App_setConnRetriesEnabled(App* this, bool connRetriesEnabled)
{
   this->connRetriesEnabled = connRetriesEnabled;
}

bool App_getNetBenchModeEnabled(App* this)
{
   return this->netBenchModeEnabled;
}

void App_setNetBenchModeEnabled(App* this, bool netBenchModeEnabled)
{
   this->netBenchModeEnabled = netBenchModeEnabled;
}

struct inode_operations* App_getFileInodeOps(App* this)
{
   return this->fileInodeOps;
}

struct inode_operations* App_getSymlinkInodeOps(App* this)
{
   return this->symlinkInodeOps;
}

struct inode_operations* App_getDirInodeOps(App* this)
{
   return this->dirInodeOps;
}

struct inode_operations* App_getSpecialInodeOps(App* this)
{
   return this->specialInodeOps;
}

struct super_block* App_getSuperBlock(App* this)
{
   return this->superBlock;
}

#ifdef BEEGFS_DEBUG

   size_t App_getNumRPCs(App* this)
   {
      return this->numRPCs;
   }

   void App_incNumRPCs(App* this)
   {
      Mutex_lock(&this->debugCounterMutex);
      this->numRPCs++;
      Mutex_unlock(&this->debugCounterMutex);
   }

   size_t App_getNumRemoteReads(App* this)
   {
      return this->numRemoteReads;
   }

   void App_incNumRemoteReads(App* this)
   {
      Mutex_lock(&this->debugCounterMutex);
      this->numRemoteReads++;
      Mutex_unlock(&this->debugCounterMutex);
   }

   size_t App_getNumRemoteWrites(App* this)
   {
      return this->numRemoteWrites;
   }

   void App_incNumRemoteWrites(App* this)
   {
      Mutex_lock(&this->debugCounterMutex);
      this->numRemoteWrites++;
      Mutex_unlock(&this->debugCounterMutex);
   }

#else // BEEGFS_DEBUG

   #define App_incNumRPCs(this)
   #define App_incNumRemoteReads(this)
   #define App_incNumRemoteWrites(this)

#endif // BEEGFS_DEBUG


#endif /*APP_H_*/
