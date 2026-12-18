#include <app/App.h>
#include <app/config/Config.h>
#include <common/nodes/Node.h>
#include <common/nodes/MirrorBuddyGroupMapper.h>
#include <common/net/message/nodes/HeartbeatMsgEx.h>
#include <common/net/message/nodes/HeartbeatRequestMsgEx.h>
#include <net/filesystem/FhgfsOpsRemoting.h>
#include <common/toolkit/MathTk.h>
#include <filesystem/helper/IoctlHelper.h>
#include <filesystem/FhgfsOpsFile.h>
#include <os/OsCompat.h>
#include <linux/delay.h>
#include "FhgfsOpsSuper.h"
#include "FhgfsOpsHelper.h"
#include "FhgfsOpsIoctl.h"
#include "FhgfsOpsInode.h"

#ifdef CONFIG_COMPAT
#include <asm/compat.h>
#endif

#include <linux/mount.h>


/* old kernels didn't have the TCGETS ioctl definition (used by isatty() test) */
#ifndef TCGETS
#define TCGETS   0x5401
#endif

/* define these strings here so the IOCTL interface doesn't depend upon privately known ints */
#define FHGFSOPSIOCTL_NODETYPE_STORAGE    "storage"
#define FHGFSOPSIOCTL_NODETYPE_META       "meta"
#define FHGFSOPSIOCTL_NODETYPE_METADATA   "metadata"
#define FHGFSOPSIOCTL_NODETYPE_MGMT       "mgmt"
#define FHGFSOPSIOCTL_NODETYPE_MANAGEMENT "management"

static long FhgfsOpsIoctl_getCfgFile(struct file *file, void __user *argp);
static long FhgfsOpsIoctl_getRuntimeCfgFile(struct file *file, void __user *argp);
static long FhgfsOpsIoctl_testIsFhGFS(struct file *file, void __user *argp);
static long FhgfsOpsIoctl_createFile(struct file *file, void __user *argp, int version);
static long FhgfsOpsIoctl_getMountID(struct file *file, void __user *argp);
static long FhgfsOpsIoctl_getStripeInfo(struct file *file, void __user *argp);
static long FhgfsOpsIoctl_getStripeTarget(struct file *file, void __user *argp);
static long FhgfsOpsIoctl_getStripeTargetV2(struct file *file, void __user *argp);
static long FhgfsOpsIoctl_mkfileWithStripeHints(struct file *file, void __user *argp);
static long FhgfsOpsIoctl_getInodeID(struct file *file, void __user *argp);
static long FhgfsOpsIoctl_getEntryInfo(struct file *file, void __user *argp);
static long FhgfsOpsIoctl_pingNode(struct file *file, void __user *argp);
static long FhgfsOpsIoctl_setFileState(struct file *file, void __user *argp);
static long FhgfsOpsIoctl_GetEntryInfoV2(struct file *file, void __user *argp);

static NodeType FhgfsOpsIoctl_strToNodeType(const char* str, size_t len)
{
   if (!strncmp(FHGFSOPSIOCTL_NODETYPE_META, str, len) ||
      !strncmp(FHGFSOPSIOCTL_NODETYPE_METADATA, str, len))
      return NODETYPE_Meta;
   if (!strncmp(FHGFSOPSIOCTL_NODETYPE_STORAGE, str, len))
      return NODETYPE_Storage;
   if (!strncmp(FHGFSOPSIOCTL_NODETYPE_MGMT, str, len) ||
      !strncmp(FHGFSOPSIOCTL_NODETYPE_MANAGEMENT, str, len))
      return NODETYPE_Mgmt;
   return NODETYPE_Invalid;
}

/**
 * Execute FhGFS IOCTLs.
 *
 * @param file the file the ioctl was opened for
 * @param cmd the ioctl command supposed to be done
 * @param arg in and out argument
 */
long FhgfsOpsIoctl_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
   struct dentry *dentry = file_dentry(file);
   struct inode *inode = file_inode(file);
   App* app = FhgfsOps_getApp(dentry->d_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = "FhgfsOps_ioctl";

   Logger_logFormatted(log, Log_SPAM, logContext, "Called ioctl cmd: %u", cmd);

   switch(cmd)
   {
      case BEEGFS_IOC_GETVERSION:
      case BEEGFS_IOC_GETVERSION_OLD:
      { /* used by userspace filesystems or userspace nfs servers for cases where a (recycled) inode
           number now refers to a different file (and thus has a different generation number) */
         return put_user(inode->i_generation, (int __user *) arg);
      } break;

      case BEEGFS_IOC_GET_CFG_FILE:
      { /* get the path to the client config file*/
         return FhgfsOpsIoctl_getCfgFile(file, (void __user *) arg);
      } break;

      case BEEGFS_IOC_CREATE_FILE:
      {
         return FhgfsOpsIoctl_createFile(file, (void __user *) arg, 1);
      } break;

      case BEEGFS_IOC_CREATE_FILE_V2:
      {
         return FhgfsOpsIoctl_createFile(file, (void __user *) arg, 2);
      } break;

      case BEEGFS_IOC_CREATE_FILE_V3:
      {
         return FhgfsOpsIoctl_createFile(file, (void __user *) arg, 3);
      } break;

      case BEEGFS_IOC_TEST_IS_FHGFS:
      {
         return FhgfsOpsIoctl_testIsFhGFS(file, (void __user *) arg);
      } break;

      case BEEGFS_IOC_GET_RUNTIME_CFG_FILE:
      { /* get the virtual runtime client config file (path to procfs) */
         return FhgfsOpsIoctl_getRuntimeCfgFile(file, (void __user *) arg);
      } break;

      case BEEGFS_IOC_GET_MOUNTID:
      { // get the mountID (e.g. for path in procfs)
         return FhgfsOpsIoctl_getMountID(file, (void __user *) arg);
      } break;

      case BEEGFS_IOC_GET_STRIPEINFO:
      { // get stripe info of a file
         return FhgfsOpsIoctl_getStripeInfo(file, (void __user *) arg);
      } break;

      case BEEGFS_IOC_GET_STRIPETARGET:
      { // get stripe info of a file
         return FhgfsOpsIoctl_getStripeTarget(file, (void __user *) arg);
      } break;

      case BEEGFS_IOC_GET_STRIPETARGET_V2:
         return FhgfsOpsIoctl_getStripeTargetV2(file, (void __user *) arg);

      case BEEGFS_IOC_MKFILE_STRIPEHINTS:
      { // create a file with stripe hints
         return FhgfsOpsIoctl_mkfileWithStripeHints(file, (void __user *) arg);
      }

      case BEEGFS_IOC_GETINODEID:
      { // calculate corresponding inodeID to given entryID
         return FhgfsOpsIoctl_getInodeID(file, (void __user *) arg);
      }

      case BEEGFS_IOC_GETENTRYINFO:
      { // return BeeGFS internal path to file
         return FhgfsOpsIoctl_getEntryInfo(file, (void __user *) arg);
      }

      case BEEGFS_IOC_PINGNODE:
      {
         return FhgfsOpsIoctl_pingNode(file, (void __user *) arg);
      }

      case BEEGFS_IOC_SET_FILE_STATE:
      {
         return FhgfsOpsIoctl_setFileState(file, (void __user *) arg);
      } break;

      case BEEGFS_IOC_GETENTRYINFO_V2:
      {
         return FhgfsOpsIoctl_GetEntryInfoV2(file, (void __user *) arg);
      } break;

      case TCGETS:
      { // filter isatty() test ioctl, which is often used by various standard tools
         return -ENOTTY;
      } break;

      default:
      {
         LOG_DEBUG_FORMATTED(log, Log_WARNING, logContext, "Unknown ioctl command code: %u", cmd);
         return -ENOIOCTLCMD;
      } break;
   }

   return 0;
}

#ifdef CONFIG_COMPAT
/**
 * Compatibility ioctl method for 64-bit kernels called from 32-bit user space
 */
long FhgfsOpsIoctl_compatIoctl(struct file *file, unsigned int cmd, unsigned long arg)
{
   struct dentry *dentry = file_dentry(file);
   App* app = FhgfsOps_getApp(dentry->d_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = __func__;

   Logger_logFormatted(log, Log_SPAM, logContext, "Called ioctl cmd: %u", cmd);

   switch(cmd)
   {
      case BEEGFS_IOC32_GETVERSION_OLD:
      case BEEGFS_IOC32_GETVERSION:
      {
         cmd = BEEGFS_IOC_GETVERSION;
      } break;

      default:
      {
         return -ENOIOCTLCMD;
      }
   }

   return FhgfsOpsIoctl_ioctl(file, cmd, (unsigned long) compat_ptr(arg));
}
#endif // CONFIG_COMPAT

/**
 * Get the path to the client config file of this mount (e.g. /etc/fhgfs/fhgfs-client.conf).
 */
static long FhgfsOpsIoctl_getCfgFile(struct file *file, void __user *argp)
{
   struct dentry *dentry = file_dentry(file);
   App* app = FhgfsOps_getApp(dentry->d_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = __func__;

   struct BeegfsIoctl_GetCfgFile_Arg __user *confFile = (struct BeegfsIoctl_GetCfgFile_Arg*)argp;
   Config* cfg = App_getConfig(app);
   char* fileName = Config_getCfgFile(cfg);
   int cpRes;

   int cfgFileStrLen = strlen(fileName) + 1; // strlen() does not count \0
   if (unlikely(cfgFileStrLen > BEEGFS_IOCTL_CFG_MAX_PATH))
   {
      Logger_logFormatted(log, Log_WARNING, logContext,
         "Config file path too long (%d vs max %d)", cfgFileStrLen, BEEGFS_IOCTL_CFG_MAX_PATH);
      return -EINVAL;
   }

   if(!os_access_ok(VERIFY_WRITE, confFile, sizeof(*confFile) ) )
   {
      Logger_logFormatted(log, Log_DEBUG, logContext, "access_ok() denied to write to conf_file");
      return -EINVAL;
   }

   cpRes = copy_to_user(&confFile->path[0], fileName, cfgFileStrLen); // also calls access_ok
   if(cpRes)
   {
      LOG_DEBUG_FORMATTED(log, Log_DEBUG, logContext, "copy_to_user failed()");
      return -EINVAL;
   }

   return 0;
}

/**
 * Get the path to the virtual runtime config file of this mount in procfs
 * (e.g. /proc/fs/beegfs/<mountID>/config).
 */
static long FhgfsOpsIoctl_getRuntimeCfgFile(struct file *file, void __user *argp)
{
   struct dentry *dentry = file_dentry(file);
   App* app = FhgfsOps_getApp(dentry->d_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = __func__;

   struct BeegfsIoctl_GetCfgFile_Arg __user *confFile = (struct BeegfsIoctl_GetCfgFile_Arg*)argp;
   char* fileName = vmalloc(BEEGFS_IOCTL_CFG_MAX_PATH);

   Node* localNode = App_getLocalNode(app);
   NodeString alias;

   int cpRes;
   int cfgFileStrLen;

   if(!os_access_ok(VERIFY_WRITE, confFile, sizeof(*confFile) ) )
   {
      Logger_logFormatted(log, Log_DEBUG, logContext, "access_ok() denied to write to conf_file");
      vfree(fileName);
      return -EINVAL;
   }
   Node_copyAlias(localNode, &alias);
   cfgFileStrLen = scnprintf(fileName, BEEGFS_IOCTL_CFG_MAX_PATH, "/proc/fs/beegfs/%s/config", alias.buf);
   if (cfgFileStrLen <= 0)
   {
      Logger_logFormatted(log, Log_WARNING, logContext, "buffer too small");
      vfree(fileName);
      return -EINVAL;
   }

   cfgFileStrLen++; // scnprintf(...) does not count \0

   cpRes = copy_to_user(&confFile->path[0], fileName, cfgFileStrLen); // also calls access_ok
   if(cpRes)
   {
      LOG_DEBUG_FORMATTED(log, Log_DEBUG, logContext, "copy_to_user failed()");
      vfree(fileName);
      return -EINVAL;
   }

   vfree(fileName);
   return 0;
}

/**
 * Confirm to caller that we are a FhGFS mount.
 */
static long FhgfsOpsIoctl_testIsFhGFS(struct file *file, void __user *argp)
{
   struct dentry *dentry = file_dentry(file);
   App* app = FhgfsOps_getApp(dentry->d_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = __func__;

   int cpRes = copy_to_user(argp,
      BEEGFS_IOCTL_TEST_STRING, sizeof(BEEGFS_IOCTL_TEST_STRING) ); // (also calls access_ok)
   if(cpRes)
   { // result >0 is number of uncopied bytes
      LOG_DEBUG_FORMATTED(log, Log_WARNING, logContext, "copy_to_user failed()");
      IGNORE_UNUSED_VARIABLE(log);
      IGNORE_UNUSED_VARIABLE(logContext);

      return -EINVAL;
   }

   return 0;
}

/**
 * Get the mountID aka clientID aka nodeID of client mount aka sessionID (aka alias :)
 */
static long FhgfsOpsIoctl_getMountID(struct file *file, void __user *argp)
{
   struct dentry *dentry = file_dentry(file);
   App* app = FhgfsOps_getApp(dentry->d_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = __func__;

   int cpRes;

   Node* localNode = App_getLocalNode(app);
   NodeString mountID;
   size_t mountIDStrLen;
   Node_copyAlias(localNode, &mountID);
   mountIDStrLen = strlen(mountID.buf);

   if(unlikely(mountIDStrLen > BEEGFS_IOCTL_MOUNTID_BUFLEN) )
   {
      Logger_logFormatted(log, Log_WARNING, logContext,
         "unexpected: mountID too large for buffer (%d vs %d)",
         (int)BEEGFS_IOCTL_MOUNTID_BUFLEN, (int)mountIDStrLen+1);
      return -ENOBUFS;
   }

   cpRes = copy_to_user(argp, mountID.buf, mountIDStrLen+1); // (also calls access_ok)
   if(cpRes)
   { // result >0 is number of uncopied bytes
      LOG_DEBUG_FORMATTED(log, Log_WARNING, logContext, "copy_to_user failed()");

      return -EINVAL;
   }

   return 0;
}

/**
 * Get stripe info of a file (chunksize etc.).
 */
static long FhgfsOpsIoctl_getStripeInfo(struct file *file, void __user *argp)
{
   struct dentry* dentry = file_dentry(file);
   App* app = FhgfsOps_getApp(dentry->d_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = __func__;

   struct inode* inode = file_inode(file);
   FhgfsInode* fhgfsInode = BEEGFS_INODE(inode);

   struct BeegfsIoctl_GetStripeInfo_Arg __user *getInfoArg =
      (struct BeegfsIoctl_GetStripeInfo_Arg*)argp;
   StripePattern* pattern = FhgfsInode_getStripePattern(fhgfsInode);

   uint16_t numTargets;
   int cpRes;

   if(S_ISDIR(inode->i_mode) )
   { // directories have no patterns attached
      return -EISDIR;
   }

   if(!pattern)
   { // sanity check, should never happen (because file pattern is set during file open)
      Logger_logFormatted(log, Log_DEBUG, logContext,
         "Given file handle has no stripe pattern attached");
      return -EINVAL;
   }


   // set pattern type

   cpRes = put_user(StripePattern_getPatternType(pattern), &getInfoArg->outPatternType);
   if(cpRes)
      return -EFAULT;

   // set chunksize

   cpRes = put_user(StripePattern_getChunkSize(pattern), &getInfoArg->outChunkSize);
   if(cpRes)
      return -EFAULT;

   // set number of stripe targets

   numTargets = UInt16Vec_length(pattern->getStripeTargetIDs(pattern) );

   cpRes = put_user(numTargets, &getInfoArg->outNumTargets);
   if(cpRes)
      return -EFAULT;

   return 0;
}

static long resolveNodeToString(NodeStoreEx* nodes, uint32_t nodeID,
   char __user* nodeStrID, Logger* log)
{
   NodeString nodeAlias;
   NumNodeID numID = { nodeID };
   size_t nodeIDLen;
   long retVal = 0;

   Node* node = NodeStoreEx_referenceNode(nodes, numID);

   if (!node)
   {
      // node not found in store: set empty string as result
      if (copy_to_user(nodeStrID, "", 1))
      {
         LOG_DEBUG_FORMATTED(log, Log_DEBUG, __func__, "copy_to_user failed()");
         return -EINVAL;
      }

      return 0;
   }

   Node_copyAlias(node, &nodeAlias);
   nodeIDLen = strlen(nodeAlias.buf) + 1;
   if (nodeIDLen > BEEGFS_IOCTL_NODEALIAS_BUFLEN)
   { // nodeID too large for buffer
      retVal = -ENOBUFS;
      goto out;
   }

   if (copy_to_user(nodeStrID, nodeAlias.buf, nodeIDLen))
      retVal = -EFAULT;

out:
   Node_put(node);

   return retVal;
}

static long getStripePatternImpl(struct file* file, uint32_t targetIdx,
   uint32_t* targetOrGroup, uint32_t* primaryTarget, uint32_t* secondaryTarget,
   uint32_t* primaryNodeID, uint32_t* secondaryNodeID,
   char __user* primaryNodeStrID, char __user* secondaryNodeStrID)
{
   struct dentry* dentry = file_dentry(file);
   App* app = FhgfsOps_getApp(dentry->d_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = __func__;
   TargetMapper* targetMapper = App_getTargetMapper(app);
   NodeStoreEx* storageNodes = App_getStorageNodes(app);

   struct inode* inode = dentry->d_inode;
   FhgfsInode* fhgfsInode = BEEGFS_INODE(inode);
   StripePattern* pattern = FhgfsInode_getStripePattern(fhgfsInode);

   long retVal = 0;

   size_t numTargets;

   // directories have no patterns attached
   if (S_ISDIR(inode->i_mode))
      return -EISDIR;

   if (!pattern)
   { // sanity check, should never happen (because file pattern is set during file open)
      Logger_logFormatted(log, Log_DEBUG, logContext,
         "Given file handle has no stripe pattern attached");
      return -EINVAL;
   }

   // check if wanted target index is valid
   numTargets = UInt16Vec_length(pattern->getStripeTargetIDs(pattern));
   if (targetIdx >= numTargets)
      return -EINVAL;

   // set targetID
   *targetOrGroup = UInt16Vec_at(pattern->getStripeTargetIDs(pattern), targetIdx);

   // resolve buddy group if necessary
   if (pattern->patternType == STRIPEPATTERN_BuddyMirror)
   {
      *primaryTarget = MirrorBuddyGroupMapper_getPrimaryTargetID(app->storageBuddyGroupMapper,
            *targetOrGroup);
      *secondaryTarget = MirrorBuddyGroupMapper_getSecondaryTargetID(app->storageBuddyGroupMapper,
            *targetOrGroup);
   }
   else
   {
      *primaryTarget = 0;
      *secondaryTarget = 0;
   }

   // resolve targets to nodes
   *primaryNodeID = TargetMapper_getNodeID(targetMapper,
         *primaryTarget ? *primaryTarget : *targetOrGroup).value;
   *secondaryNodeID = *secondaryTarget
      ? TargetMapper_getNodeID(targetMapper, *secondaryTarget).value
      : 0;

   // resolve node ID strings
   retVal = resolveNodeToString(storageNodes, *primaryNodeID, primaryNodeStrID, log);
   if (retVal)
      goto out;

   if (secondaryNodeStrID && *secondaryNodeID)
      retVal = resolveNodeToString(storageNodes, *secondaryNodeID, secondaryNodeStrID, log);

out:
   return retVal;
}

/**
 * Get stripe target of a file (index-based).
 */
static long FhgfsOpsIoctl_getStripeTarget(struct file *file, void __user *argp)
{
   struct BeegfsIoctl_GetStripeTarget_Arg __user* arg = argp;

   uint32_t targetOrGroup;
   uint32_t primaryTarget;
   uint32_t secondaryTarget;
   uint32_t primaryNodeID;
   uint32_t secondaryNodeID;

   uint16_t wantedTargetIndex;

   long retVal = 0;

   if (get_user(wantedTargetIndex, &arg->targetIndex))
      return -EFAULT;

   retVal = getStripePatternImpl(file, wantedTargetIndex, &targetOrGroup, &primaryTarget,
         &secondaryTarget, &primaryNodeID, &secondaryNodeID, arg->outNodeAlias, NULL);
   if (retVal)
      return retVal;

   if (put_user(targetOrGroup, &arg->outTargetNumID))
      return -EFAULT;

   if (put_user(primaryNodeID, &arg->outNodeNumID))
      return -EFAULT;

   return 0;
}

static long FhgfsOpsIoctl_getStripeTargetV2(struct file *file, void __user *argp)
{
   struct BeegfsIoctl_GetStripeTargetV2_Arg __user* arg = argp;

   uint32_t targetOrGroup;
   uint32_t primaryTarget;
   uint32_t secondaryTarget;
   uint32_t primaryNodeID;
   uint32_t secondaryNodeID;

   uint32_t wantedTargetIndex;

   long retVal = 0;

   if (get_user(wantedTargetIndex, &arg->targetIndex))
      return -EFAULT;

   retVal = getStripePatternImpl(file, wantedTargetIndex, &targetOrGroup, &primaryTarget,
         &secondaryTarget, &primaryNodeID, &secondaryNodeID, arg->primaryNodeAlias,
         arg->secondaryNodeAlias);
   if (retVal)
      return retVal;

   if (put_user(targetOrGroup, &arg->targetOrGroup))
      return -EFAULT;

   if (put_user(primaryTarget, &arg->primaryTarget))
      return -EFAULT;

   if (put_user(secondaryTarget, &arg->secondaryTarget))
      return -EFAULT;

   if (put_user(primaryNodeID, &arg->primaryNodeID))
      return -EFAULT;

   if (put_user(secondaryNodeID, &arg->secondaryNodeID))
      return -EFAULT;

   return 0;
}

/**
 * Create a new regular file with stripe hints (chunksize, numtargets).
 *
 * @param file parent directory of the new file
 */
long FhgfsOpsIoctl_mkfileWithStripeHints(struct file *file, void __user *argp)
{
   struct dentry* dentry = file_dentry(file);
   struct inode* parentInode = file_inode(file);
   FhgfsInode* fhgfsParentInode = BEEGFS_INODE(parentInode);

   App* app = FhgfsOps_getApp(dentry->d_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = __func__;
   const int umask = current_umask();

   struct BeegfsIoctl_MkFileWithStripeHints_Arg __user *mkfileArg =
      (struct BeegfsIoctl_MkFileWithStripeHints_Arg*)argp;

   long retVal;

   const char __user* userFilename;
   char* filename;
   int mode; // mode (permission) of the new file
   unsigned numtargets; // number of desired targets, 0 for directory default
   unsigned chunksize; // must be 64K or multiple of 64K, 0 for directory default

   int cpRes;
   const EntryInfo* parentEntryInfo;
   FhgfsOpsErr mkRes;

   struct FileEvent event = FILEEVENT_EMPTY;
   struct FileEvent* eventSent = NULL;
   #if defined(KERNEL_HAS_IDMAPPED_MOUNTS)   /* >= 6.3 */
   struct mnt_idmap *idmap = (file) ? mnt_idmap(file->f_path.mnt) : &nop_mnt_idmap;
   #elif defined(KERNEL_HAS_USER_NS_MOUNTS)  /* 5.15–6.2 */
   struct user_namespace *mnt_userns = (file) ? mnt_user_ns(file->f_path.mnt) : &init_user_ns;
   #endif

   struct CreateInfo createInfo =
   {
      .preferredStorageTargets = NULL,
      .preferredMetaTargets = NULL
   };

#ifdef KERNEL_HAS_FILE_F_VFSMNT
   struct vfsmount* mnt = file->f_vfsmnt;
#else
   struct vfsmount* mnt = file->f_path.mnt;
#endif

   Logger_logFormatted(log, Log_SPAM, logContext, "Create file from ioctl");

   if(!S_ISDIR(parentInode->i_mode) )
   { // given inode does not refer to a directory
      return -ENOTDIR;
   }

   /* Parent must be writable & searchable to create */
   retVal = os_inode_permission(file, parentInode, MAY_WRITE | MAY_EXEC);
   if (retVal)
      return retVal;

   // copy mode

   cpRes = get_user(mode, &mkfileArg->mode);
   if(cpRes)
      return -EFAULT;

   // make sure we only use permissions bits of given mode and set regular file as format bit
   mode = (mode & (S_IRWXU | S_IRWXG | S_IRWXO) ) | S_IFREG;

   // copy numtargets

   cpRes = get_user(numtargets, &mkfileArg->numtargets);
   if(cpRes)
      return -EFAULT;

   // copy chunksize

   cpRes = get_user(chunksize, &mkfileArg->chunksize);
   if(cpRes)
      return -EFAULT;

   if (get_user(userFilename, &mkfileArg->filename))
      return -EFAULT;

   if (chunksize != 0)
   { // check if chunksize is valid
      if(unlikely( (chunksize < STRIPEPATTERN_MIN_CHUNKSIZE) ||
                   !MathTk_isPowerOfTwo(chunksize) ) )
         return -EINVAL; // chunksize is not a multiple of 64Ki
   }


   // check and reference mnt write counter

   retVal = mnt_want_write(mnt);
   if(retVal)
      return retVal;

   // copy filename

   filename = strndup_user(userFilename, BEEGFS_IOCTL_FILENAME_MAXLEN);
   if(IS_ERR(filename) )
   {
      retVal = PTR_ERR(filename);
      goto err_cleanup_lock;
   }

   if (app->cfg->eventLogMask & EventLogMask_LINK_OP)
   {
      // we don't have a dentry for the target file here. we could use the dentry to the directory
      // and the requested file name, but decided to not bother yet because ioctl operations are
      // expected to be so rare.
      FileEvent_init(&event, FileEventType_CREATE, NULL);
      eventSent = &event;
   }

   #if defined(KERNEL_HAS_IDMAPPED_MOUNTS)   /* >= 6.3 */
   CreateInfo_init(app, idmap, parentInode, filename, mode, umask, true, eventSent, &createInfo);
   #elif defined(KERNEL_HAS_USER_NS_MOUNTS)  /* 5.15–6.2 */
   CreateInfo_init(app, mnt_userns, parentInode, filename, mode, umask, true, eventSent, &createInfo);
   #else  /* < 5.12 */
   CreateInfo_init(app, parentInode, filename, mode, umask, true, eventSent, &createInfo);
   #endif

   FhgfsInode_entryInfoReadLock(fhgfsParentInode); // L O C K EntryInfo

   parentEntryInfo = FhgfsInode_getEntryInfo(fhgfsParentInode);

   mkRes = FhgfsOpsRemoting_mkfileWithStripeHints(app, parentEntryInfo, &createInfo,
      numtargets, chunksize, NULL, NULL, NULL);

   FhgfsInode_entryInfoReadUnlock(fhgfsParentInode); // U N L O C K EntryInfo

   if(mkRes != FhgfsOpsErr_SUCCESS)
   {
      retVal = FhgfsOpsErr_toSysErr(mkRes); // (note: newEntryInfo was not alloc'ed)
      goto err_cleanup_filename;
   }


   retVal = 0;

err_cleanup_filename:
   // cleanup
   kfree(filename);

   FileEvent_uninit(&event);

err_cleanup_lock:

   mnt_drop_write(mnt); // release mnt write reference counter

   return retVal;
}

/**
 * create a file with special settings (such as preferred targets).
 *
 * @return 0 on success, negative linux error code otherwise
 */
static long FhgfsOpsIoctl_createFile(struct file *file, void __user *argp, int version)
{
   struct dentry *dentry = file_dentry(file);
   struct inode *inode = file_inode(file);

   App* app = FhgfsOps_getApp(dentry->d_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = __func__;
   const int umask = current_umask();
   StoragePoolId storagePoolId;

   EntryInfo parentInfo;
   struct BeegfsIoctl_MkFileV3_Arg fileInfo;
   struct CreateInfo createInfo =
   {
      .preferredStorageTargets = NULL,
      .preferredMetaTargets = NULL
   };

   int retVal = 0;
   FhgfsOpsErr mkRes;

   struct FileEvent event = FILEEVENT_EMPTY;
   const struct FileEvent* eventSent = NULL;
   #if defined(KERNEL_HAS_IDMAPPED_MOUNTS)   /* >= 6.3 */
   struct mnt_idmap *idmap = (file) ? mnt_idmap(file->f_path.mnt) : &nop_mnt_idmap;
   #elif defined(KERNEL_HAS_USER_NS_MOUNTS)  /* 5.15–6.2 */
   struct user_namespace *mnt_userns = (file) ? mnt_user_ns(file->f_path.mnt) : &init_user_ns;
   #endif

   Logger_logFormatted(log, Log_SPAM, logContext, "Create file from ioctl");

   retVal = os_inode_permission(file, inode, MAY_WRITE | MAY_EXEC);
   if (retVal)
      return retVal;

   /* check if target volume is readonly and take reference */
   retVal = mnt_want_write_file(file); // check and rw-reference counter
   if (retVal)
      return retVal;


   memset(&fileInfo, 0, sizeof(struct BeegfsIoctl_MkFileV3_Arg));

   switch(version)
   {
      case 1: retVal = IoctlHelper_ioctlCreateFileCopyFromUser(app, argp, &fileInfo); break;
      case 2: retVal = IoctlHelper_ioctlCreateFileCopyFromUserV2(app, argp, &fileInfo); break;
      case 3: retVal = IoctlHelper_ioctlCreateFileCopyFromUserV3(app, argp, &fileInfo); break;
      default: retVal = IoctlHelper_ioctlCreateFileCopyFromUser(app, argp, &fileInfo); break;
   }

   if(retVal)
   {
      LOG_DEBUG_FORMATTED(log, Log_SPAM, logContext,
         "Copy from user of struct Fhgfs_ioctlMkFile failed");
      goto cleanup;
   }

   // the actual event is initialized appropriatly later
   if (app->cfg->eventLogMask & EventLogMask_LINK_OP)
      eventSent = &event;

   #if defined(KERNEL_HAS_IDMAPPED_MOUNTS)   /* >= 6.3 */
   CreateInfo_init(app, idmap, inode, fileInfo.entryName, fileInfo.mode, umask, true, eventSent,
      &createInfo);
   #elif defined(KERNEL_HAS_USER_NS_MOUNTS)  /* 5.15–6.2 */
   CreateInfo_init(app, mnt_userns, inode, fileInfo.entryName, fileInfo.mode, umask, true, eventSent,
      &createInfo);
   #else  /* < 5.12 */
   CreateInfo_init(app, inode, fileInfo.entryName, fileInfo.mode, umask, true, eventSent,
      &createInfo);
   #endif

   StoragePoolId_set(&storagePoolId, fileInfo.storagePoolId);
   CreateInfo_setStoragePoolId(&createInfo, storagePoolId);

   retVal = IoctlHelper_ioctlCreateFileTargetsToList(app, &fileInfo, &createInfo); // target list
   if (retVal)
      goto cleanup;

   // only use the provided UID and GID if we are root
   /* note: this means we create the file with different uid/gid without notifying the caller. maybe
      we should change that. */
   if (FhgfsCommon_getCurrentUserID() == 0 || FhgfsCommon_getCurrentGroupID() == 0)
   {
#if defined(KERNEL_HAS_IDMAPPED_MOUNTS)   /* >= 6.3 */
      createInfo.userID  = Fhgfs_uid_for_fs(inode, idmap, KUIDT_INIT(fileInfo.uid));
      createInfo.groupID = Fhgfs_gid_for_fs(inode, idmap, KGIDT_INIT(fileInfo.gid));
#elif defined(KERNEL_HAS_USER_NS_MOUNTS)  /* 5.15–6.2 */
      createInfo.userID  = Fhgfs_uid_for_fs(inode, mnt_userns, KUIDT_INIT(fileInfo.uid));
      createInfo.groupID = Fhgfs_gid_for_fs(inode, mnt_userns, KGIDT_INIT(fileInfo.gid));
#else  /* < 5.12 */
      createInfo.userID  = Fhgfs_uid_for_fs(inode, KUIDT_INIT(fileInfo.uid));
      createInfo.groupID = Fhgfs_gid_for_fs(inode, KGIDT_INIT(fileInfo.gid));
#endif
   }

   if (fileInfo.parentIsBuddyMirrored)
      EntryInfo_init(&parentInfo, NodeOrGroup_fromGroup(fileInfo.ownerNodeID),
            fileInfo.parentParentEntryID, fileInfo.parentEntryID, fileInfo.parentName,
            DirEntryType_DIRECTORY, STATFLAG_HINT_INLINE);
   else
   {
      NumNodeID nodeID;
      NumNodeID_set(&nodeID, fileInfo.ownerNodeID);
      EntryInfo_init(&parentInfo, NodeOrGroup_fromNode(nodeID),
            fileInfo.parentParentEntryID, fileInfo.parentEntryID, fileInfo.parentName,
            DirEntryType_DIRECTORY, STATFLAG_HINT_INLINE);
   }

   switch (fileInfo.fileType)
   {
      case DT_REG:
      {
         // we don't have a dentry for the target file here. we could use the dentry to the directory
         // and the requested file name, but decided to not bother yet because ioctl operations are
         // expected to be so rare.
         if (app->cfg->eventLogMask & EventLogMask_LINK_OP)
            FileEvent_init(&event, FileEventType_CREATE, NULL);

         down_read(&inode->i_sb->s_umount);

         LOG_DEBUG_FORMATTED(log, Log_SPAM, logContext, "Going to create file %s",
            createInfo.entryName);

         mkRes = FhgfsOpsRemoting_mkfile(app, &parentInfo, &createInfo, NULL, NULL, NULL);
         if(mkRes != FhgfsOpsErr_SUCCESS)
         {  // failure (note: no need to care about newEntryInfo, it was not allocated)
            LOG_DEBUG_FORMATTED(log, Log_SPAM, logContext, "mkfile failed");

            retVal = FhgfsOpsErr_toSysErr(mkRes);
         }

         up_read(&inode->i_sb->s_umount);

         FileEvent_uninit(&event);
      } break;

      case DT_LNK:
      {
         EntryInfo newEntryInfo; // only needed as mandatory argument

         if (!fileInfo.symlinkTo)
         {
            retVal = -EINVAL;
            goto cleanup;
         }

         if (app->cfg->eventLogMask & EventLogMask_LINK_OP)
         {
            event.eventType = FileEventType_SYMLINK;
            FileEvent_setTargetStr(&event, fileInfo.symlinkTo);
         }

         down_read(&inode->i_sb->s_umount);

         // destroys &event
         mkRes = FhgfsOpsHelper_symlink(app, &parentInfo, fileInfo.symlinkTo,
            &createInfo, &newEntryInfo, NULL, NULL);

         if(mkRes != FhgfsOpsErr_SUCCESS)
         {  // failed (note: no need to care about newEntryInfo, it was not allocated)
            LOG_DEBUG_FORMATTED(log, Log_SPAM, logContext, "mkfile failed");

            retVal = FhgfsOpsErr_toSysErr(mkRes);
         }
         else
            EntryInfo_uninit(&newEntryInfo); // unit newEntryInfo, we don't need it

         up_read(&inode->i_sb->s_umount);
      } break;

      default:
      {
         // unsupported file type
         LOG_DEBUG_FORMATTED(log, Log_NOTICE, logContext, "Unsupported file type: %d",
            fileInfo.fileType);
         retVal = -EINVAL;
         goto cleanup;
      } break;
   }

cleanup:
   SAFE_KFREE(fileInfo.parentParentEntryID);
   SAFE_KFREE(fileInfo.parentEntryID);
   SAFE_KFREE(fileInfo.parentName);
   SAFE_KFREE(fileInfo.entryName);
   SAFE_KFREE(fileInfo.symlinkTo);
   SAFE_KFREE(fileInfo.prefTargets);
   if (createInfo.preferredStorageTargets &&
         createInfo.preferredStorageTargets != App_getPreferredStorageTargets(app) )
   {
      UInt16List_uninit(createInfo.preferredStorageTargets);
      SAFE_KFREE(createInfo.preferredStorageTargets);
   }
   if (createInfo.preferredMetaTargets &&
         createInfo.preferredMetaTargets != App_getPreferredMetaNodes(app) )
   {
      UInt16List_uninit(createInfo.preferredMetaTargets);
      SAFE_KFREE(createInfo.preferredMetaTargets);
   }

   mnt_drop_write_file(file); // release the rw-reference counter

   return retVal;
}

static long FhgfsOpsIoctl_getInodeID(struct file *file, void __user *argp)
{
   struct BeegfsIoctl_GetInodeID_Arg __user *getInodeIDArg = argp;

   struct super_block* superBlock = file_dentry(file)->d_sb;
   Logger* log = App_getLogger(FhgfsOps_getApp(superBlock));
   uint64_t inodeID;

   char entryID[BEEGFS_IOCTL_ENTRYID_MAXLEN + 1];

   if (copy_from_user(entryID, &getInodeIDArg->entryID, sizeof(entryID)))
   {
      Logger_logFormatted(log, Log_DEBUG, __func__,
            "Copying entryID from userspace memory failed.");
      return -EFAULT;
   }

   inodeID = FhgfsInode_generateInodeID(superBlock,
        entryID, strnlen(entryID, sizeof(entryID)));

   if (put_user(inodeID, &getInodeIDArg->inodeID))
   {
      Logger_logFormatted(log, Log_DEBUG, __func__,
            "Copying inodeID to userspace memory failed.");
      return -EFAULT;
   }

   return 0;
}

static long FhgfsOpsIoctl_pingNode(struct file *file, void __user *argp)
{
   struct super_block* superBlock = file_dentry(file)->d_sb;
   App* app = FhgfsOps_getApp(superBlock);
   Logger* log = App_getLogger(app);
   NoAllocBufferStore* bufStore = App_getMsgBufStore(app);
   NodeStoreEx* nodeStore;
   Node* node;
   NodeString alias;
   NodeConnPool* connPool;
   Socket* sock = NULL;
   struct BeegfsIoctl_PingNode_Arg __user *pingArg = argp;
   struct BeegfsIoctl_PingNode_Arg ping;
   NumNodeID nodeId;
   long rc;
   int i;
   NodeType nodeType;

   if (copy_from_user(&ping.params, &pingArg->params, sizeof(ping.params)))
   {
      Logger_logFormatted(log, Log_ERR, __func__,
            "Copying ping arguments from userspace memory failed.");
      return -EFAULT;
   }

   ping.params.nodeType[BEEGFS_IOCTL_NODETYPE_BUFLEN - 1] = 0;
   Logger_logFormatted(log, Log_DEBUG, __func__, "nodeId: %u nodeType: %s count=%u",
      ping.params.nodeId, ping.params.nodeType, ping.params.count);

   memset(&ping.results, 0, sizeof(ping.results));

   if (ping.params.count > BEEGFS_IOCTL_PING_MAX_COUNT)
   {
      Logger_logFormatted(log, Log_ERR, __func__,
         "count too high, max is %d", BEEGFS_IOCTL_PING_MAX_COUNT);
      return -EINVAL;
   }

   if (ping.params.interval > BEEGFS_IOCTL_PING_MAX_INTERVAL)
   {
      Logger_logFormatted(log, Log_ERR, __func__,
         "interval too high, max is %d", BEEGFS_IOCTL_PING_MAX_INTERVAL);
      return -EINVAL;
   }

   NumNodeID_set(&nodeId, ping.params.nodeId);
   nodeType = FhgfsOpsIoctl_strToNodeType(ping.params.nodeType, sizeof(ping.params.nodeType));
   switch (nodeType)
   {
   case NODETYPE_Meta:
      nodeStore = App_getMetaNodes(app);
      break;
   case NODETYPE_Storage:
      nodeStore = App_getStorageNodes(app);
      break;
   case NODETYPE_Mgmt:
      nodeStore = App_getMgmtNodes(app);
      break;
   default:
      Logger_logFormatted(log, Log_ERR, __func__,
         "Invalid nodetype: %s", ping.params.nodeType);
      return -EINVAL;
   }

   node = NodeStoreEx_referenceNode(nodeStore, nodeId);
   if (node == NULL)
   {
      Logger_logFormatted(log, Log_ERR, __func__,
         "Node not found. nodeId: %u nodeType: %s", ping.params.nodeId, ping.params.nodeType);
      return -EINVAL;
   }

   Node_copyAlias(node, &alias);
   StringTk_strncpyTerminated(ping.results.outNode, alias.buf,
      sizeof(ping.results.outNode));

   connPool = Node_getConnPool(node);

   rc = 0;

   for (i = 0; i <= ping.params.count; ++i)
   {
      HeartbeatMsgEx* rspMsgEx;
      char* respBuf = NULL;
      NetMessage* respMsg = NULL;
      HeartbeatRequestMsgEx msg;
      FhgfsOpsErr requestRes;
      Time startTime;
      Time endTime;
      NumNodeID resNodeID;
      int resNodeType;

      if (i > 0)
         msleep(ping.params.interval);

      if (sock == NULL)
      {
         sock = NodeConnPool_acquireStreamSocket(connPool);
         if (sock == NULL)
         {
            Logger_logFormatted(log, Log_ERR, __func__,
               "Null socket from connPool");
            rc = -EINVAL;
            goto next_iter;
         }

      }

      HeartbeatRequestMsgEx_init(&msg);
      Time_init(&startTime);
      requestRes = MessagingTk_requestResponseSock(app, node, (NetMessage*)&msg, NETMSGTYPE_Heartbeat, &respBuf, &respMsg, sock);
      Time_init(&endTime);

      if (requestRes != FhgfsOpsErr_SUCCESS)
      {
         NodeConnPool_invalidateStreamSocket(connPool, sock);
         sock = NULL;
         ping.results.outErrors++;
         goto next_iter;
      }

      // Skip the first one because it may have connection overhead.
      if (i == 0)
         goto next_iter;


      rspMsgEx = (HeartbeatMsgEx*) respMsg;
      resNodeID = HeartbeatMsgEx_getNodeNumID(rspMsgEx);
      resNodeType = HeartbeatMsgEx_getNodeType(rspMsgEx);

      if (!NumNodeID_compare(&resNodeID, &nodeId))
      {
         Logger_logFormatted(log, Log_ERR, __func__,
            "Wrong node ID returned from heartbeat: %s",  NumNodeID_str(&resNodeID));
         rc = -EPROTO;
      }
      else if (resNodeType != (int) nodeType)
      {
         Logger_logFormatted(log, Log_ERR, __func__,
            "Wrong node type returned from heartbeat: %d", resNodeType);
         rc = -EPROTO;
      }
      else
      {
         unsigned elapsed = Time_elapsedSinceNS(&endTime, &startTime);
         ping.results.outSuccess++;
         ping.results.outPingTime[i - 1] = elapsed;
         ping.results.outTotalTime += elapsed;
         StringTk_strncpyTerminated(ping.results.outPingType[i - 1],
            NIC_nicTypeToString(sock->sockType),
            sizeof(ping.results.outPingType[i - 1]));
      }

   next_iter:
      if (respMsg)
         NETMESSAGE_FREE(respMsg);
      if (respBuf)
         NoAllocBufferStore_addBuf(bufStore, respBuf);

      if (rc != 0)
         break;
   }
   if (sock != NULL)
      NodeConnPool_releaseStreamSocket(connPool, sock);
   Node_put(node);
   if (copy_to_user(&pingArg->results, &ping.results, sizeof(ping.results)))
   {
      Logger_logFormatted(log, Log_ERR, __func__,
            "Copying ping results to userspace memory failed.");
      rc = -EFAULT;
   }

   return rc;
}

/**
 * Get EntryInfo data for given file.
 *
 * @return 0 on success, negative linux error code otherwise
 */
static long FhgfsOpsIoctl_getEntryInfo(struct file *file, void __user *argp)
{
   struct BeegfsIoctl_GetEntryInfo_Arg __user *arg = argp;
   struct dentry* fileDentry = file_dentry(file);

   App* app = FhgfsOps_getApp(fileDentry->d_sb);
   Logger* log = App_getLogger(app);

   FhgfsInode* beegfsInode = BEEGFS_INODE(fileDentry->d_inode);

   const EntryInfo* entryInfo;

   FhgfsInode_entryInfoReadLock(beegfsInode);

   entryInfo = FhgfsInode_getEntryInfo(beegfsInode);


   if (put_user(EntryInfo_getOwner(entryInfo), &arg->ownerID))
      goto fail;

   if (copy_to_user(arg->parentEntryID, EntryInfo_getParentEntryID(entryInfo),
         strnlen(entryInfo->parentEntryID, BEEGFS_IOCTL_ENTRYID_MAXLEN) + 1))
      goto fail;

   if (copy_to_user(arg->entryID, EntryInfo_getEntryID(entryInfo),
         strnlen(entryInfo->entryID, BEEGFS_IOCTL_ENTRYID_MAXLEN) + 1))
      goto fail;

   if (put_user(entryInfo->entryType, &arg->entryType))
      goto fail;

   if (put_user(entryInfo->featureFlags, &arg->featureFlags))
      goto fail;

   FhgfsInode_entryInfoReadUnlock(beegfsInode);
   return 0;

fail:
   FhgfsInode_entryInfoReadUnlock(beegfsInode);
   Logger_logFormatted(log, Log_DEBUG, __func__, "Copying entryInfo to userspace memory failed.");
   return -EFAULT;
}

/**
 * Set file state (combined AccessFlags and DataState) via RPC to metadata server.
 *
 * This ioctl allows setting access and data state on a file identified by filename,
 * provided relative to the opened parent directory.
 * 'fileState' is a packed 8-bit value: [7:5] = dataState, [4:0] = accessFlags.
 *
 * @param file      File descriptor of the parent directory
 * @param argp      Pointer to user-space BeegfsIoctl_SetFileState_Arg
 * @return          0 on success, or negative errno on failure
 */
static long FhgfsOpsIoctl_setFileState(struct file *file, void __user *argp)
{
   App* app = FhgfsOps_getApp(file_dentry(file)->d_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = __func__;

   struct inode* parentInode = file_inode(file);
   FhgfsInode* fhgfsParentInode = BEEGFS_INODE(parentInode);

   struct BeegfsIoctl_SetFileState_Arg args;
   LookupIntentInfoIn inInfo;
   LookupIntentInfoOut outInfo;
   EntryInfo targetEntryInfo;
   const EntryInfo* parentEntryInfo;
   fhgfs_stat fhgfsStat = {0}; // It won't be used, but we need to initialize it.

   bool freeTargetEntryInfo = false;
   long retVal = 0;

#ifdef KERNEL_HAS_FILE_F_VFSMNT
   struct vfsmount* mnt = file->f_vfsmnt;
#else
   struct vfsmount* mnt = file->f_path.mnt;
#endif

   FhgfsOpsErr remotingRes;
   FhgfsOpsErr setStateRes;
   size_t nameLen;

   // Validate and copy input from user space
   if (copy_from_user(&args, argp, sizeof(args)))
   {
      Logger_logFormatted(log, Log_WARNING, logContext,
         "Failed to copy arguments from user space");
      return -EFAULT;
   }

   // Ensure null-terminated filename
   args.filename[BEEGFS_IOCTL_FILENAME_MAXLEN - 1] = '\0';

   // Validate parent is a directory
   if (!S_ISDIR(parentInode->i_mode))
   {
      Logger_logFormatted(log, Log_WARNING, logContext,
         "File descriptor must be a directory");
      return -ENOTDIR;
   }

   // Basic filename validation
   nameLen = strnlen(args.filename, BEEGFS_IOCTL_FILENAME_MAXLEN);
   if (nameLen == 0)
   {
      Logger_logFormatted(log, Log_WARNING, logContext,
         "Filename cannot be empty");
      return -EINVAL;
   }

   if (nameLen > NAME_MAX)
   {
      Logger_logFormatted(log, Log_WARNING, logContext,
         "Filename too long: %zu > %d", nameLen, NAME_MAX);
      return -ENAMETOOLONG;
   }

   if (strchr(args.filename, '/'))
   {
      Logger_logFormatted(log, Log_WARNING, logContext,
         "Filename must not contain path separators: %s", args.filename);
      return -EINVAL;
   }

   // Only allow privileged users to modify file state (matching CTL behavior)
   if (!capable(CAP_SYS_ADMIN))
      return -EPERM;

   retVal = mnt_want_write(mnt);
   if (retVal)
      return retVal;

   Logger_logFormatted(log, Log_DEBUG, logContext,
      "Requested fileState: 0x%02x for filename: %s", args.fileState, args.filename);

   // Acquire parent entry info under lock
   FhgfsInode_entryInfoReadLock(fhgfsParentInode);

   parentEntryInfo = FhgfsInode_getEntryInfo(fhgfsParentInode);

   LookupIntentInfoIn_init(&inInfo, parentEntryInfo, args.filename);
   LookupIntentInfoOut_prepare(&outInfo, &targetEntryInfo, &fhgfsStat);
   remotingRes = FhgfsOpsRemoting_lookupIntent(app, &inInfo, &outInfo, NULL, NULL, NULL);

   FhgfsInode_entryInfoReadUnlock(fhgfsParentInode);

   if (remotingRes != FhgfsOpsErr_SUCCESS || outInfo.lookupRes != FhgfsOpsErr_SUCCESS)
   {
      FhgfsOpsErr lookupError = (remotingRes != FhgfsOpsErr_SUCCESS) ? remotingRes : outInfo.lookupRes;
      Logger_logFormatted(log, Log_WARNING, logContext,
         "Lookup failed for '%s': %s", args.filename, FhgfsOpsErr_toErrString(lookupError));
      retVal = FhgfsOpsErr_toSysErr(lookupError);
      goto cleanup;
   }

   freeTargetEntryInfo = true;
   LookupIntentInfoOut_setEntryInfoPtr(&outInfo, NULL); // we now own targetEntryInfo

   // File state can only be set on regular files (matching CTL behavior)
   if (!DirEntryType_ISREGULARFILE(targetEntryInfo.entryType))
   {
      Logger_logFormatted(log, Log_WARNING, logContext,
         "Target '%s' is not a regular file; file state can only be set on regular files",
         args.filename);
      retVal = -EOPNOTSUPP;
      goto cleanup;
   }

   Logger_logFormatted(log, Log_DEBUG, logContext,
      "Sending SetFileState RPC for '%s' (fileState=0x%02x)",
      args.filename, args.fileState);

   setStateRes = FhgfsOpsRemoting_SetFileState(app, &targetEntryInfo, args.fileState);

   if (setStateRes != FhgfsOpsErr_SUCCESS)
   {
      Logger_logFormatted(log, Log_ERR, logContext,
         "SetFileState failed for '%s': %s",
         args.filename, FhgfsOpsErr_toErrString(setStateRes));
      retVal = FhgfsOpsErr_toSysErr(setStateRes);
   }
   else
   {
      Logger_logFormatted(log, Log_DEBUG, logContext,
         "Successfully set file state 0x%02x for '%s'",
         args.fileState, args.filename);
      retVal = 0;
   }

cleanup:
   LookupIntentInfoOut_uninit(&outInfo);
   if (freeTargetEntryInfo)
      EntryInfo_uninit(&targetEntryInfo);

   mnt_drop_write(mnt); // Release mnt write reference counter

   return retVal;
}

/**
 * Get comprehensive entry info by sending a GetEntryInfo RPC to the metadata server.
 *
 * The fd MUST be an open directory.  If arg->filename is non-empty, a LookupIntent
 * RPC is first sent to meta to resolve that direct child; the resulting EntryInfo is
 * then used for the GetEntryInfo RPC.  If arg->filename is empty the directory fd's
 * own cached EntryInfo is used directly (original behaviour).
 *
 * Internally uses GetEntryInfoResult to hold deep-copied RPC response data
 * (pattern, pathInfo, rst); freed before this function returns.
 */
static long FhgfsOpsIoctl_GetEntryInfoV2(struct file *file, void __user *argp)
{
   struct BeegfsIoctl_GetEntryInfoV2_Arg __user *arg = argp;
   struct dentry* fileDentry = file_dentry(file);
   struct inode* parentInode = file_inode(file);

   App* app = FhgfsOps_getApp(fileDentry->d_sb);
   Logger* log = App_getLogger(app);
   const char* logContext = __func__;

   FhgfsInode* fhgfsParentInode = BEEGFS_INODE(parentInode);

   char filename[BEEGFS_IOCTL_FILENAME_MAXLEN];
   const EntryInfo* entryInfo;
   EntryInfo childEntryInfo;
   bool freeChildEntryInfo = false;
   GetEntryInfoResult result;
   FhgfsOpsErr rpcRes;
   StripePattern* pattern;
   UInt16Vec* targets;
   uint16_t numTargets;
   uint16_t i;
   size_t nameLen;
   long retVal = 0;

   GetEntryInfoResult_prepare(&result);

   /* Read the filename input field from userspace */
   if (copy_from_user(filename, arg->filename, BEEGFS_IOCTL_FILENAME_MAXLEN))
      return -EFAULT;

   /*
    * Sanity check: if the last byte is not null, the name exceeds the maximum
    * supported length (BEEGFS_IOCTL_FILENAME_MAXLEN - 1 characters).
    * Reject early rather than silently truncating.
    */
   if (filename[BEEGFS_IOCTL_FILENAME_MAXLEN - 1] != '\0')
      return -ENAMETOOLONG;

   /* fd must be a directory */
   if (!S_ISDIR(parentInode->i_mode))
      return -ENOTDIR;

   nameLen = strnlen(filename, BEEGFS_IOCTL_FILENAME_MAXLEN);

   if (nameLen > 0)
   {
      /* --- Path A: filename provided — look up child entry on meta --- */
      LookupIntentInfoIn inInfo;
      LookupIntentInfoOut outInfo;
      fhgfs_stat fhgfsStat = {0};
      FhgfsOpsErr lookupRes;

      if (strchr(filename, '/'))
         return -EINVAL;

      /* Looking up a child by name requires directory search (execute) permission,
       * the same check the VFS performs for any path component traversal. */
      retVal = os_inode_permission(file, parentInode, MAY_EXEC);
      if (retVal)
         return retVal;

      /* Perform lookup under parent entryInfo read lock */
      FhgfsInode_entryInfoReadLock(fhgfsParentInode);
      LookupIntentInfoIn_init(&inInfo, FhgfsInode_getEntryInfo(fhgfsParentInode), filename);
      LookupIntentInfoOut_prepare(&outInfo, &childEntryInfo, &fhgfsStat);
      lookupRes = FhgfsOpsRemoting_lookupIntent(app, &inInfo, &outInfo, NULL, NULL, NULL);
      FhgfsInode_entryInfoReadUnlock(fhgfsParentInode);

      if (lookupRes != FhgfsOpsErr_SUCCESS || outInfo.lookupRes != FhgfsOpsErr_SUCCESS)
      {
         FhgfsOpsErr err = (lookupRes != FhgfsOpsErr_SUCCESS) ? lookupRes : outInfo.lookupRes;
         Logger_logFormatted(log, Log_WARNING, logContext,
            "Lookup failed for '%s': %s", filename, FhgfsOpsErr_toErrString(err));
         LookupIntentInfoOut_uninit(&outInfo);
         return FhgfsOpsErr_toSysErr(err);
      }

      /* Transfer childEntryInfo ownership away from outInfo before uninit */
      LookupIntentInfoOut_setEntryInfoPtr(&outInfo, NULL);
      LookupIntentInfoOut_uninit(&outInfo);
      freeChildEntryInfo = true;
      entryInfo = &childEntryInfo;

      /* Copy child entry info fields to userspace (filename written back first so
       * callers see the resolved canonical name rather than their input string) */
      if (copy_to_user(arg->filename, entryInfo->fileName,
            strnlen(entryInfo->fileName, BEEGFS_IOCTL_FILENAME_MAXLEN - 1) + 1))
         goto cleanup;
      if (put_user(EntryInfo_getOwner(entryInfo), &arg->ownerID))
         goto cleanup;
      if (copy_to_user(arg->parentEntryID, EntryInfo_getParentEntryID(entryInfo),
            strnlen(entryInfo->parentEntryID, BEEGFS_IOCTL_ENTRYID_MAXLEN) + 1))
         goto cleanup;
      if (copy_to_user(arg->entryID, EntryInfo_getEntryID(entryInfo),
            strnlen(entryInfo->entryID, BEEGFS_IOCTL_ENTRYID_MAXLEN) + 1))
         goto cleanup;
      if (put_user(entryInfo->entryType, &arg->entryType))
         goto cleanup;
      if (put_user(entryInfo->featureFlags, &arg->featureFlags))
         goto cleanup;

      rpcRes = FhgfsOpsRemoting_GetEntryInfo(app, entryInfo, &result, NULL);

      if (rpcRes != FhgfsOpsErr_SUCCESS)
      {
         /* Meta returned a non-success result. Basic entry info fields were
          * already written above; stripe/PathInfo/RST/session data are
          * unavailable. Return success and report the exact RPC result code
          * so the caller can decide how to handle it. */
         Logger_logFormatted(log, Log_DEBUG, logContext,
            "GetEntryInfo RPC did not succeed for '%s': %s", filename, FhgfsOpsErr_toErrString(rpcRes));
         if (put_user((int32_t)rpcRes, &arg->getEntryInfoResult))
         {
            retVal = -EFAULT;
            goto cleanup;
         }
         goto out;
      }
   }
   else
   {
      /* --- Path B: no filename — query the directory fd itself --- */

      /* Hold the read lock across put_user + RPC so the entryInfo pointer
       * (which lives inside the inode) remains valid for the duration. */
      FhgfsInode_entryInfoReadLock(fhgfsParentInode);
      entryInfo = FhgfsInode_getEntryInfo(fhgfsParentInode);

      /* Copy directory entry info fields to userspace (filename written back so
       * callers see the directory's own name rather than empty string) */
      if (copy_to_user(arg->filename, entryInfo->fileName,
            strnlen(entryInfo->fileName, BEEGFS_IOCTL_FILENAME_MAXLEN - 1) + 1))
         goto cleanup_entryinfo;
      if (put_user(EntryInfo_getOwner(entryInfo), &arg->ownerID))
         goto cleanup_entryinfo;
      if (copy_to_user(arg->parentEntryID, EntryInfo_getParentEntryID(entryInfo),
            strnlen(entryInfo->parentEntryID, BEEGFS_IOCTL_ENTRYID_MAXLEN) + 1))
         goto cleanup_entryinfo;
      if (copy_to_user(arg->entryID, EntryInfo_getEntryID(entryInfo),
            strnlen(entryInfo->entryID, BEEGFS_IOCTL_ENTRYID_MAXLEN) + 1))
         goto cleanup_entryinfo;
      if (put_user(entryInfo->entryType, &arg->entryType))
         goto cleanup_entryinfo;
      if (put_user(entryInfo->featureFlags, &arg->featureFlags))
         goto cleanup_entryinfo;

      rpcRes = FhgfsOpsRemoting_GetEntryInfo(app, entryInfo, &result, NULL);

      FhgfsInode_entryInfoReadUnlock(fhgfsParentInode);

      if (rpcRes != FhgfsOpsErr_SUCCESS)
      {
         /* Meta returned a non-success result. Basic entry info fields were
          * already written above; stripe/PathInfo/RST/session data are
          * unavailable. Return success and report the exact RPC result code
          * so the caller can decide how to handle it. */
         Logger_logFormatted(log, Log_DEBUG, logContext,
            "GetEntryInfo RPC did not succeed: %s", FhgfsOpsErr_toErrString(rpcRes));
         if (put_user((int32_t)rpcRes, &arg->getEntryInfoResult))
         {
            retVal = -EFAULT;
            goto cleanup;
         }
         goto out;
      }
   }

   /* --- Common: serialize RPC result to userspace --- */

   if (put_user((int32_t)FhgfsOpsErr_SUCCESS, &arg->getEntryInfoResult))
      goto cleanup;

   /* Stripe pattern */
   pattern = result.pattern;
   targets = pattern->getStripeTargetIDs(pattern); /* NULL only for SimplePattern (STRIPEPATTERN_Invalid); dirs return a valid but empty vector */
   numTargets = targets ? (uint16_t)UInt16Vec_length(targets) : 0;

   if (numTargets > BEEGFS_IOCTL_MAX_STRIPE_TARGETS)
   {
      Logger_logFormatted(log, Log_WARNING, logContext,
         "Stripe target count %u exceeds ioctl max %u, truncating",
         (unsigned)numTargets, BEEGFS_IOCTL_MAX_STRIPE_TARGETS);
      numTargets = BEEGFS_IOCTL_MAX_STRIPE_TARGETS;
   }

   if (put_user((uint32_t)StripePattern_getPatternType(pattern), &arg->patternType))
      goto cleanup;
   if (put_user(StripePattern_getChunkSize(pattern), &arg->chunkSize))
      goto cleanup;
   if (put_user(pattern->getDefaultNumTargets(pattern), &arg->defaultNumTargets))
      goto cleanup;
   if (put_user((uint32_t)StripePattern_getStoragePoolId(pattern), &arg->storagePoolId))
      goto cleanup;
   if (put_user(numTargets, &arg->numTargets))
      goto cleanup;
   for (i = 0; i < numTargets; i++)
   {
      if (put_user(UInt16Vec_at(targets, i), &arg->stripeTargetIDs[i]))
         goto cleanup;
   }

   /* PathInfo */
   if (put_user(result.pathInfo.flags, &arg->pathInfoFlags))
      goto cleanup;
   if (put_user(result.pathInfo.origParentUID, &arg->origParentUID))
      goto cleanup;
   if (result.pathInfo.origParentEntryID)
   {
      if (copy_to_user(arg->origParentEntryID, result.pathInfo.origParentEntryID,
            strnlen(result.pathInfo.origParentEntryID, BEEGFS_IOCTL_ENTRYID_MAXLEN) + 1))
         goto cleanup;
   }
   else
   {
      if (put_user('\0', &arg->origParentEntryID[0]))
         goto cleanup;
   }

   /* RST */
   if (put_user(result.rst.majorVersion, &arg->rstMajorVersion))
      goto cleanup;
   if (put_user(result.rst.minorVersion, &arg->rstMinorVersion))
      goto cleanup;
   if (put_user(result.rst.coolDownPeriod, &arg->rstCoolDownPeriod))
      goto cleanup;
   if (put_user(result.rst.filePolicies, &arg->rstFilePolicies))
      goto cleanup;

   {
      uint32_t numRSTIds = result.rst.numRSTIds;

      if (numRSTIds > BEEGFS_IOCTL_MAX_RST_IDS)
      {
         Logger_logFormatted(log, Log_WARNING, logContext,
            "RST ID count %u exceeds ioctl max %u, truncating",
            (unsigned)numRSTIds, BEEGFS_IOCTL_MAX_RST_IDS);
         numRSTIds = BEEGFS_IOCTL_MAX_RST_IDS;
      }

      if (put_user(numRSTIds, &arg->numRSTIds))
         goto cleanup;
      for (i = 0; i < numRSTIds; i++)
      {
         if (put_user(result.rst.rstIds[i], &arg->rstIds[i]))
            goto cleanup;
      }
   }

   /* Session and file state info */
   if (put_user(result.numSessionsRead, &arg->numSessionsRead))
      goto cleanup;
   if (put_user(result.numSessionsWrite, &arg->numSessionsWrite))
      goto cleanup;
   if (put_user(result.fileDataState, &arg->fileDataState))
      goto cleanup;

out:
   GetEntryInfoResult_uninit(&result);
   if (freeChildEntryInfo)
      EntryInfo_uninit(&childEntryInfo);
   return 0;

cleanup_entryinfo:
   /* Only reachable from Path B while the read lock is still held */
   FhgfsInode_entryInfoReadUnlock(fhgfsParentInode);
   /* fall through */
cleanup:
   GetEntryInfoResult_uninit(&result);
   if (freeChildEntryInfo)
      EntryInfo_uninit(&childEntryInfo);
   return retVal ? retVal : -EFAULT;
}
