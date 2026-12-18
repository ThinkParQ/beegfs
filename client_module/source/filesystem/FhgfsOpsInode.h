#ifndef FHGFSOPSINODE_H_
#define FHGFSOPSINODE_H_

#include <app/App.h>
#include <common/threading/Mutex.h>
#include <common/toolkit/Time.h>
#include <net/filesystem/FhgfsOpsRemoting.h>
#include <filesystem/FsDirInfo.h>
#include <filesystem/FsFileInfo.h>
#include <toolkit/NoAllocBufferStore.h>
#include <common/Common.h>
#include "FhgfsInode.h"
#include "FhgfsOps_versions.h"

#include <linux/fs.h>
#include <linux/vfs.h>

// forward declaration
struct App;

#if defined(KERNEL_HAS_CURRENT_TIME_SPEC64)
typedef struct timespec64 inode_timespec;
#else
typedef struct timespec inode_timespec;
#endif

#if ! defined(KERNEL_HAS_INODE_GET_SET_CTIME)
/* These functions have been adapted from kernel code to work for older kernels.
The function signatures were introduced in version ~6.5 */

static inline time64_t inode_get_ctime_sec(const struct inode *inode)
{
   return inode->i_ctime.tv_sec;
}

static inline long inode_get_ctime_nsec(const struct inode *inode)
{
   return inode->i_ctime.tv_nsec;
}

static inline inode_timespec inode_get_ctime(const struct inode *inode)
{
   return inode->i_ctime;
}

static inline inode_timespec inode_set_ctime_to_ts(struct inode *inode,
                        inode_timespec ts)
{
   inode->i_ctime = ts;
   return ts;
}

static inline inode_timespec inode_set_ctime(struct inode *inode,
                  time64_t sec, long nsec)
{
   inode_timespec ts = { .tv_sec  = sec,
             .tv_nsec = nsec };

   return inode_set_ctime_to_ts(inode, ts);
}
#endif

#if ! defined(KERNEL_HAS_INODE_GET_SET_CTIME_MTIME_ATIME)
/* These functions have been adapted from kernel code to work for older kernels.
The function signatures were introduced in version ~6.6 */

static inline time64_t inode_get_atime_sec(const struct inode *inode)
{
   return inode->i_atime.tv_sec;
}

static inline long inode_get_atime_nsec(const struct inode *inode)
{
   return inode->i_atime.tv_nsec;
}

static inline inode_timespec inode_get_atime(const struct inode *inode)
{
   return inode->i_atime;
}

static inline inode_timespec inode_set_atime_to_ts(struct inode *inode,
                        inode_timespec ts)
{
   inode->i_atime = ts;
   return ts;
}

static inline inode_timespec inode_set_atime(struct inode *inode,
                  time64_t sec, long nsec)
{
   inode_timespec ts = { .tv_sec  = sec,
             .tv_nsec = nsec };
   return inode_set_atime_to_ts(inode, ts);
}

static inline time64_t inode_get_mtime_sec(const struct inode *inode)
{
   return inode->i_mtime.tv_sec;
}

static inline long inode_get_mtime_nsec(const struct inode *inode)
{
   return inode->i_mtime.tv_nsec;
}

static inline inode_timespec inode_get_mtime(const struct inode *inode)
{
   return inode->i_mtime;
}

static inline inode_timespec inode_set_mtime_to_ts(struct inode *inode,
                        inode_timespec ts)
{
   inode->i_mtime = ts;
   return ts;
}

static inline inode_timespec inode_set_mtime(struct inode *inode,
                  time64_t sec, long nsec)
{
   inode_timespec ts = { .tv_sec  = sec,
             .tv_nsec = nsec };
   return inode_set_mtime_to_ts(inode, ts);
}
#endif

static inline void inode_set_mc_time(struct inode *inode,
                  inode_timespec ts)
{
     inode_set_mtime_to_ts(inode, ts);
     inode_set_ctime_to_ts(inode, ts);
}

#ifndef KERNEL_HAS_ATOMIC_OPEN
   struct dentry* FhgfsOps_lookupIntent(struct inode* parentDir, struct dentry* dentry,
      struct nameidata* nameidata);
#else
   struct dentry* FhgfsOps_lookupIntent(struct inode* parentDir, struct dentry* dentry,
      unsigned flags);
#endif // KERNEL_HAS_ATOMIC_OPEN

#ifdef KERNEL_HAS_STATX
#if defined(KERNEL_HAS_IDMAPPED_MOUNTS)
int FhgfsOps_getattr(struct mnt_idmap* idmap, const struct path* path,
      struct kstat* kstat, u32 request_mask, unsigned int query_flags);
#elif defined(KERNEL_HAS_USER_NS_MOUNTS)
int FhgfsOps_getattr(struct user_namespace* ns, const struct path* path,
      struct kstat* kstat, u32 request_mask, unsigned int query_flags);
#else
int FhgfsOps_getattr(const struct path* path, struct kstat* kstat, u32 request_mask,
      unsigned int query_flags);
#endif
#else
int FhgfsOps_getattr(struct vfsmount* mnt, struct dentry* dentry, struct kstat* kstat);
#endif

#if defined(KERNEL_HAS_IDMAPPED_MOUNTS)
int FhgfsOps_setattr(struct mnt_idmap* idmap, struct dentry* dentry, struct iattr* iattr);
#elif defined(KERNEL_HAS_USER_NS_MOUNTS)
int FhgfsOps_setattr(struct user_namespace* ns, struct dentry* dentry, struct iattr* iattr);
#else
int FhgfsOps_setattr(struct dentry* dentry, struct iattr* iattr);
#endif

ssize_t FhgfsOps_listxattr(struct dentry* dentry, char* value, size_t size);
ssize_t FhgfsOps_getxattr(struct inode* inode, const char* name, void* value, size_t size);
int FhgfsOps_setxattr(struct inode* inode, const char* name, const void* value,
      size_t size, int flags);
int FhgfsOps_removexattr(struct dentry* dentry, const char* name);
int FhgfsOps_removexattrInode(struct inode* inode, const char* name);

#if defined(KERNEL_HAS_GET_INODE_ACL)
struct posix_acl* FhgfsOps_get_inode_acl(struct inode* inode, int type, bool rcu);
#endif
#ifdef KERNEL_HAS_GET_ACL
#if defined(KERNEL_HAS_POSIX_GET_ACL_IDMAP)
struct posix_acl * FhgfsOps_get_acl(struct mnt_idmap *idmap, struct dentry *dentry, int type);
#elif defined(KERNEL_HAS_POSIX_GET_ACL_NS)
struct posix_acl * FhgfsOps_get_acl(struct user_namespace *userns, struct dentry *dentry, int type);
#elif defined(KERNEL_POSIX_GET_ACL_HAS_RCU)
struct posix_acl* FhgfsOps_get_acl(struct inode* inode, int type, bool rcu);
#else
struct posix_acl* FhgfsOps_get_acl(struct inode* inode, int type);
#endif

#endif

#if defined(KERNEL_HAS_SET_ACL)
#if defined(KERNEL_HAS_SET_ACL_DENTRY)

#if defined(KERNEL_HAS_IDMAPPED_MOUNTS)
int FhgfsOps_set_acl(struct mnt_idmap* mnt_userns, struct dentry* dentry,
   struct posix_acl* acl, int type);
#else
int FhgfsOps_set_acl(struct user_namespace* mnt_userns, struct dentry* dentry,
   struct posix_acl* acl, int type);
#endif

#else

#if defined(KERNEL_HAS_SET_ACL_NS_INODE)
int FhgfsOps_set_acl(struct user_namespace* mnt_userns, struct inode* inode,
   struct posix_acl* acl, int type);
#else
int FhgfsOps_set_acl(struct inode* inode, struct posix_acl* acl, int type);
#endif

#endif //KERNEL_HAS_SET_ACL_DENTRY
#endif // KERNEL_HAS_SET_ACL

#if defined(KERNEL_HAS_IDMAPPED_MOUNTS)
#if defined(KERNEL_HAS_MKDIR_RET_DENTRY)
struct dentry* FhgfsOps_mkdir(struct mnt_idmap* idmap, struct inode* dir,
   struct dentry* dentry, umode_t mode);
#else
int FhgfsOps_mkdir(struct mnt_idmap* idmap, struct inode* dir,
   struct dentry* dentry, umode_t mode);
#endif
int FhgfsOps_mknod(struct mnt_idmap* idmap, struct inode* dir,
   struct dentry* dentry, umode_t mode, dev_t dev);
#elif defined(KERNEL_HAS_USER_NS_MOUNTS)
int FhgfsOps_mkdir(struct user_namespace* mnt_userns, struct inode* dir,
   struct dentry* dentry, umode_t mode);
int FhgfsOps_mknod(struct user_namespace* mnt_userns, struct inode* dir,
   struct dentry* dentry, umode_t mode, dev_t dev);
#elif defined(KERNEL_HAS_UMODE_T)
int FhgfsOps_mkdir(struct inode* dir, struct dentry* dentry, umode_t mode);
int FhgfsOps_mknod(struct inode* dir, struct dentry* dentry, umode_t mode, dev_t dev);
#else
int FhgfsOps_mkdir(struct inode* dir, struct dentry* dentry, int mode);
int FhgfsOps_mknod(struct inode* dir, struct dentry* dentry, int mode, dev_t dev);
#endif

#if defined KERNEL_HAS_ATOMIC_OPEN
int FhgfsOps_atomicOpen(struct inode* dir, struct dentry* dentry, struct file* file,
   unsigned openFlags, umode_t createMode
   #ifndef FMODE_CREATED
   ,  int* outOpenedFlags
   #endif
   );
#if defined(KERNEL_HAS_IDMAPPED_MOUNTS)
int FhgfsOps_createIntent(struct mnt_idmap* idmap, struct inode* dir,
   struct dentry* dentry, umode_t mode, bool isExclusiveCreate);
#elif defined(KERNEL_HAS_USER_NS_MOUNTS)
int FhgfsOps_createIntent(struct user_namespace* mnt_userns, struct inode* dir,
   struct dentry* dentry, umode_t mode, bool isExclusiveCreate);
#else
int FhgfsOps_createIntent(struct inode* dir, struct dentry* dentry, umode_t mode,
   bool isExclusiveCreate);
#endif
#elif defined KERNEL_HAS_UMODE_T
int FhgfsOps_createIntent(struct inode* dir, struct dentry* dentry, umode_t mode,
   struct nameidata* nameidata);
#else
int FhgfsOps_createIntent(struct inode* dir, struct dentry* dentry, int mode,
   struct nameidata* nameidata);
#endif // KERNEL_HAS_ATOMIC_OPEN

int FhgfsOps_rmdir(struct inode* dir, struct dentry* dentry);
int FhgfsOps_unlink(struct inode* dir, struct dentry* dentry);

#if defined(KERNEL_HAS_IDMAPPED_MOUNTS)
int FhgfsOps_symlink(struct mnt_idmap* idmap, struct inode* dir,
   struct dentry* dentry, const char* to);
#elif defined(KERNEL_HAS_USER_NS_MOUNTS)
int FhgfsOps_symlink(struct user_namespace* mnt_userns, struct inode* dir,
   struct dentry* dentry, const char* to);
#else
int FhgfsOps_symlink(struct inode* dir, struct dentry* dentry, const char* to);
#endif

int FhgfsOps_link(struct dentry* dentryFrom, struct inode* inode, struct dentry* dentryTo);
int FhgfsOps_hardlinkAsSymlink(struct dentry* oldDentry, struct inode* dir,
   struct dentry* newDentry);


#if defined KERNEL_HAS_GET_LINK
const char* FhgfsOps_get_link(struct dentry* dentry, struct inode* inode,
   struct delayed_call* done);
#elif defined(KERNEL_HAS_FOLLOW_LINK_COOKIE)
const char* FhgfsOps_follow_link(struct dentry* dentry, void** cookie);
void FhgfsOps_put_link(struct inode* inode, void* cookie);
#else
void* FhgfsOps_follow_link(struct dentry* dentry, struct nameidata* nd);
void FhgfsOps_put_link(struct dentry* dentry, struct nameidata* nd, void* p);
#endif

#if defined(KERNEL_HAS_IDMAPPED_MOUNTS)
int FhgfsOps_rename(struct mnt_idmap* idmap, struct inode* inodeDirFrom,
   struct dentry* dentryFrom, struct inode* inodeDirTo, struct dentry* dentryTo, unsigned flags);
#elif defined(KERNEL_HAS_USER_NS_MOUNTS)
int FhgfsOps_rename(struct user_namespace* mnt_userns, struct inode* inodeDirFrom,
   struct dentry* dentryFrom, struct inode* inodeDirTo, struct dentry* dentryTo, unsigned flags);
#elif defined(KERNEL_HAS_RENAME_FLAGS)
int FhgfsOps_rename(struct inode* inodeDirFrom, struct dentry* dentryFrom,
   struct inode* inodeDirTo, struct dentry* dentryTo, unsigned flags);
#else
int FhgfsOps_rename(struct inode* inodeDirFrom, struct dentry* dentryFrom,
   struct inode* inodeDirTo, struct dentry* dentryTo);
#endif

int FhgfsOps_vmtruncate(struct inode* inode, loff_t offset);

bool FhgfsOps_initInodeCache(void);
void FhgfsOps_destroyInodeCache(void);
struct inode* FhgfsOps_alloc_inode(struct super_block* sb);
void FhgfsOps_destroy_inode(struct inode* inode);

// Low-level variant: caller supplies inodeHash directly (e.g. NFS export slow path where the
// hash was already computed for the preceding ilookup5 call).
struct inode* __FhgfsOps_newInodeWithExplicitHash(
      struct super_block *sb, fhgfs_stat *fhgfsStat,
      uint64_t inodeHash, dev_t dev,
      EntryInfo* entryInfo, NumNodeID parentNodeID, FhgfsIsizeHints* iSizeHints);

struct inode* __FhgfsOps_newInode(struct super_block *sb, fhgfs_stat *fhgfsStat, dev_t dev,
   EntryInfo* entryInfo, FhgfsIsizeHints* iSizeHints);

// For root inode creation only: hashes and sets i_ino to BEEGFS_INODE_ROOT_INO.
struct inode* __FhgfsOps_newInodeSB(struct super_block *sb, fhgfs_stat *fhgfsStat,
      dev_t dev, EntryInfo* entryInfo, FhgfsIsizeHints* iSizeHints);

#if defined(KERNEL_HAS_IDMAPPED_MOUNTS)
int __FhgfsOps_instantiateInode(struct mnt_idmap* idmap, struct dentry* dentry, EntryInfo* entryInfo,
   fhgfs_stat* fhgfsStat, FhgfsIsizeHints* iSizeHints);
#elif defined(KERNEL_HAS_USER_NS_MOUNTS)
int __FhgfsOps_instantiateInode(struct user_namespace* mnt_userns, struct dentry* dentry, EntryInfo* entryInfo,
   fhgfs_stat* fhgfsStat, FhgfsIsizeHints* iSizeHints);
#else
int __FhgfsOps_instantiateInode(struct dentry* dentry, EntryInfo* entryInfo,
   fhgfs_stat* fhgfsStat, FhgfsIsizeHints* iSizeHints);
#endif
int __FhgfsOps_testInode(struct inode* cachedInode, void* data);  // data must be an FhgfsInodeComparisonInfo

static inline int __FhgfsOps_refreshInode(App* app, struct inode* inode, fhgfs_stat* fhgfsStat,
   FhgfsIsizeHints* iSizeHints);
void FhgfsOps_applyPostOpStat(App* app, struct inode* inode, const CacheObjectMetadata* cacheMeta,
   fhgfs_stat* postOpStat, FhgfsIsizeHints* iSizeHints);
int __FhgfsOps_doRefreshInode(App* app, struct inode* inode, fhgfs_stat* fhgfsStat,
   FhgfsIsizeHints* iSizeHints, bool noFlush);
int __FhgfsOps_revalidateMapping(App* app, struct inode* inode);
int __FhgfsOps_flushInodeFileCache(App* app, struct inode* inode);


/**
 * This structure is passed to _compareInodeID().
 */
typedef struct FhgfsInodeComparisonInfo FhgfsInodeComparisonInfo;
struct FhgfsInodeComparisonInfo
{
   ino_t inodeHash; // (=> inode::i_ino)
   const char* entryID;
};

void __FhgfsOps_applyStatDataToInode(fhgfs_stat *fhgfsStat, FhgfsIsizeHints* iSizeHints,
   struct inode* outInode);

void __FhgfsOps_applyStatDataToInodeUnlocked(fhgfs_stat *fhgfsStat, FhgfsIsizeHints* iSizeHints,
   struct inode* outInode);

bool __FhgfsOps_isPagedMode(struct super_block* sb);

/**
 * See __FhgfsOps_doRefreshInode for details.
 */
int __FhgfsOps_refreshInode(App* app, struct inode* inode, fhgfs_stat* fhgfsStat,
   FhgfsIsizeHints* iSizeHints)
{
   // do not disable inode flushing from this (default) refreshInode function
   return __FhgfsOps_doRefreshInode(app, inode, fhgfsStat, iSizeHints, false);
}

#endif /* FHGFSOPSINODE_H_ */
