#ifndef FHGFSOPSDIR_H_
#define FHGFSOPSDIR_H_

#include <linux/dcache.h>

#include <filesystem/DentryCacheObject.h>
#include <toolkit/NoAllocBufferStore.h>


extern struct dentry_operations fhgfs_dentry_ops;

char* __FhgfsOps_pathResolveToStoreBuf(NoAllocBufferStore* bufStore,
   struct dentry* dentry, char** outStoreBuf);

/*
 * Unhash before releasing: a concurrent revalidate that installs after our release then sees
 * d_unhashed() and gives the (parent, name) CacheId back (see Dentry_updateCacheObjectFromRPC).
 */
static inline void __FhgfsOps_dropDentry(struct dentry* dentry)
{
   d_drop(dentry);
   Dentry_releaseCacheObject(dentry);
}

#endif /* FHGFSOPSDIR_H_ */
