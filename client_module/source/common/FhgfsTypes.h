#ifndef OPEN_FHGFSTYPES_H_
#define OPEN_FHGFSTYPES_H_

#include <linux/in.h>
#include <linux/time.h>

#include <common/toolkit/Time.h>

struct fhgfs_stat
{
   umode_t mode;
   unsigned int nlink;
   uid_t uid;
   gid_t gid;
   loff_t size;
   uint64_t blocks;
   Time atime;
   Time mtime;
   Time ctime; // attrib change time (not creation time)
   unsigned int metaVersion;
   // InvalWatch version of this metadata, 0 if unknown/unversioned.
   // Filled during response unpack, not part of statData disk format.
   uint64_t invalVersion;
   // BeeCacheSession_currentEpoch() taken before the RPC carrying this metadata was sent.
   // not part statData disk format, needed for reigstering session change during RPC flight. 
   uint64_t sessionEpoch;
};
typedef struct fhgfs_stat fhgfs_stat;



#endif /* OPEN_FHGFSTYPES_H_ */
