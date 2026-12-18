#include <boost/lexical_cast.hpp>
#include <common/app/log/Logger.h>
#include <common/storage/quota/Quota.h>
#include <common/system/System.h>
#include <common/toolkit/StringTk.h>
#include <common/toolkit/UnitTk.h>
#include <session/ZfsSession.h>

#include <cstdint>
#include <iterator>

#include <sys/mount.h>
#include <sys/quota.h>
#include <xfs/xfs.h>
#include <xfs/xqm.h>

#include "QuotaTk.h"
#include "common/storage/StorageErrors.h"


/**
 * Merge one enumerated record (identified by id) into the accumulator, summing size/inodes across
 * records with the same id (e.g. ZFS reports space and inodes in two separate zfs_userspace passes,
 * so the same id is merged from both passes).
 *
 * Pure zero-usage records are dropped so an id only ends up in the accumulator once it has non-zero
 * space and/or inodes.
 */
static void accMergeQuota(QuotaDataMap& acc, unsigned id, QuotaDataType type,
   uint64_t bytes, uint64_t inodes)
{
   if( (bytes == 0) && (inodes == 0) )
      return;

   auto iter = acc.try_emplace(id, QuotaData(id, type)).first;
   iter->second.forceMergeQuotaDataCounter(bytes, inodes);
}

/**
 * Maps a quotactl errno to true if it signals "the enumeration syscall is not supported here"
 * (old kernel or filesystem without the *GETNEXTQUOTA op), as opposed to a hard runtime error.
 */
static bool isQuotaNextUnsupportedErrno(int err) {
   return (err == EINVAL) || (err == ENOSYS) || (err == EOPNOTSUPP);
}

/**
 * XFS: walk the quota records in [rangeStart, rangeEnd] with Q_XGETNEXTQUOTA, merging non-zero
 * entries into result. Records are returned in ascending id order, so enumeration stops as soon as it
 * passes rangeEnd.
 */
static FhgfsOpsErr enumerateEntriesFromXFS(const QuotaBlockDevice& device, QuotaDataType type,
   uint32_t rangeStart, uint32_t rangeEnd, uint32_t maxResults, QuotaDataMap& result)
{
   const int subCmd = (type == QuotaDataType_USER) ? USRQUOTA : GRPQUOTA;
   const std::string devPath = device.getBlockDevicePath(); // returned by value; keep alive for c_str()

   for(uint32_t id = rangeStart; ; )
   {
      fs_disk_quota xfsQuotaData;

      if(quotactl(QCMD(Q_XGETNEXTQUOTA, subCmd), devPath.c_str(), id, (caddr_t)&xfsQuotaData) != 0)
      {
         const int err = errno;

         if( (err == ENOENT) || (err == ESRCH) )
            return FhgfsOpsErr_SUCCESS; // no more records

         if(isQuotaNextUnsupportedErrno(err) )
         {
            LOG(QUOTA, ERR, "Q_XGETNEXTQUOTA not supported.", ("path", devPath),
               ("sysErr", System::getErrString(err) ) );
            return FhgfsOpsErr_NOTSUPP;
         }

         LOG(QUOTA, ERR, "Q_XGETNEXTQUOTA failed.", ("path", devPath), ("id", id),
            ("sysErr", System::getErrString(err) ) );
         return FhgfsOpsErr_INTERNAL;
      }

      const uint32_t foundID = xfsQuotaData.d_id;

      if(foundID > rangeEnd)
         return FhgfsOpsErr_SUCCESS; // past the requested range

      const uint64_t bytes = UnitTk::quotaBlockCountToByte(xfsQuotaData.d_bcount,
         QuotaBlockDeviceFsType_XFS);

      accMergeQuota(result, foundID, type, bytes, xfsQuotaData.d_icount);

      if(result.size() >= maxResults)
         return FhgfsOpsErr_SUCCESS;

      if(foundID == UINT32_MAX)
         return FhgfsOpsErr_SUCCESS; // avoid wraparound

      id = foundID + 1;
   }
}

/**
 * extX: walk the quota records in [rangeStart, rangeEnd] with Q_GETNEXTQUOTA (struct if_nextdqblk),
 * merging non-zero entries into result.
 */
static FhgfsOpsErr enumerateEntriesFromExt(const QuotaBlockDevice& device, QuotaDataType type,
   uint32_t rangeStart, uint32_t rangeEnd, uint32_t maxResults, QuotaDataMap& result)
{
   const int subCmd = (type == QuotaDataType_USER) ? USRQUOTA : GRPQUOTA;
   const std::string devPath = device.getBlockDevicePath();

   for(uint32_t id = rangeStart; ; )
   {
      struct if_nextdqblk nextQuotaData;

      if(quotactl(QCMD(Q_GETNEXTQUOTA, subCmd), devPath.c_str(), id, (caddr_t)&nextQuotaData) != 0)
      {
         const int err = errno;

         if( (err == ENOENT) || (err == ESRCH) )
            return FhgfsOpsErr_SUCCESS;

         if(isQuotaNextUnsupportedErrno(err) )
         {
            LOG(QUOTA, ERR, "Q_GETNEXTQUOTA not supported.", ("path", devPath),
               ("sysErr", System::getErrString(err) ) );
            return FhgfsOpsErr_NOTSUPP;
         }

         LOG(QUOTA, ERR, "Q_GETNEXTQUOTA failed.", ("path", devPath), ("id", id),
            ("sysErr", System::getErrString(err) ) );
         return FhgfsOpsErr_INTERNAL;
      }

      const uint32_t foundID = nextQuotaData.dqb_id;

      if(foundID > rangeEnd)
         return FhgfsOpsErr_SUCCESS; // past the requested range

      if( (nextQuotaData.dqb_valid & QIF_USAGE) != 0)
      {
         const uint64_t bytes = UnitTk::quotaBlockCountToByte(nextQuotaData.dqb_curspace,
            QuotaBlockDeviceFsType_EXTX);

         accMergeQuota(result, foundID, type, bytes, nextQuotaData.dqb_curinodes);
      }

      if(result.size() >= maxResults)
         return FhgfsOpsErr_SUCCESS;

      if(foundID == UINT32_MAX)
         return FhgfsOpsErr_SUCCESS;

      id = foundID + 1;
   }
}

namespace {
struct ZfsUserspaceContext
{
   QuotaDataMap* result;
   const QuotaDataType type;
   const bool inodes; // true: value is an inode count, false: value is a byte size
   const uint32_t rangeStart;
   const uint32_t rangeEnd;
};
}

static int zfsUserspaceCallback(void* arg, const char* domain, uint32_t rid, uint64_t value)
{
   // POSIX IDs only; skip SMB/idmap SID entries (which carry a non-empty domain)
   if(domain && (domain[0] != '\0') )
      return 0;

   ZfsUserspaceContext* ctx = static_cast<ZfsUserspaceContext*>(arg);

   // zfs_userspace has no server-side id filter, so honor the requested range here
   if( (rid < ctx->rangeStart) || (rid > ctx->rangeEnd) )
      return 0;

   if(ctx->inodes)
      accMergeQuota(*ctx->result, rid, ctx->type, 0, value);
   else
      accMergeQuota(*ctx->result, rid, ctx->type, value, 0);

   return 0;
}

/**
 * ZFS: enumerate the IDs with usage in [rangeStart, rangeEnd] via zfs_userspace (one pass for space,
 * one for inodes), merging into result. Returns NOTSUPP if libzfs is unavailable or (on a libzfs far
 * older than anything we support) lacks zfs_userspace.
 */
static FhgfsOpsErr enumerateEntriesFromZFS(const QuotaBlockDevice& device, uint16_t targetNumID,
   QuotaDataType type, uint32_t rangeStart, uint32_t rangeEnd, uint32_t maxResults, QuotaDataMap& result)
{
   ZfsSession session;

   if(!session.initZfsSession() )
   {
      LOG(QUOTA, ERR, "Could not initialize libzfs session; quota ID enumeration is not "
         "available for ZFS. Please make sure the ZFS runtime library (libzfs) is installed.");
      return FhgfsOpsErr_NOTSUPP;
   }

   const LibZfs& lib = LibZfs::get();

   if(!lib.zfs_userspace)
   {
      LOG(QUOTA, ERR, "libzfs does not provide zfs_userspace; quota ID enumeration is not "
         "supported for ZFS.");
      return FhgfsOpsErr_NOTSUPP;
   }

   void* zfsHandle = session.getZfsDeviceHandle(targetNumID, device.getBlockDevicePath() );
   if(!zfsHandle)
      return FhgfsOpsErr_INTERNAL;

   ZfsUserspaceContext sizeCtx = { &result, type, false, rangeStart, rangeEnd };
   const int usedProp = (type == QuotaDataType_USER) ?
      ZFSSESSION_ZFS_PROP_USERUSED : ZFSSESSION_ZFS_PROP_GROUPUSED;

   if(lib.zfs_userspace(zfsHandle, usedProp, zfsUserspaceCallback, &sizeCtx) != 0)
   {
      LOG(QUOTA, ERR, "zfs_userspace (used space) failed.",
         ("ErrorDescription", lib.libzfs_error_description(session.getlibZfsHandle())));
      return FhgfsOpsErr_INTERNAL;
   }

   ZfsUserspaceContext inodeCtx = { &result, type, true, rangeStart, rangeEnd };
   const int objProp = (type == QuotaDataType_USER) ?
      ZFSSESSION_ZFS_PROP_USEROBJUSED : ZFSSESSION_ZFS_PROP_GROUPOBJUSED;

   if(lib.zfs_userspace(zfsHandle, objProp, zfsUserspaceCallback, &inodeCtx) != 0)
   {
      LOG(QUOTA, ERR, "zfs_userspace (used inodes) failed. Inode/object quota requires zfs >= 0.7.4.",
         ("ErrorDescription",
            lib.libzfs_error_description(session.getlibZfsHandle())));
      return FhgfsOpsErr_INTERNAL;
   }

   // zfs_userspace enumerates in no particular order, so the cap can only be applied after the
   // enumeration. The map is sorted by id, so this keeps the lowest ids of the range.
   if(result.size() > maxResults)
      result.erase(std::next(result.begin(), maxResults), result.end());

   return FhgfsOpsErr_SUCCESS;
}

/**
 * get QuotaData from zfs for the given QuotaData which is initialized with type and ID
 *
 * @param blockDevice the QuotaBlockDevice to check
 * @param targetNumID the targetNumID of the storage target
 * @param outData needs to be initialized with type and ID
 * @param session a session for all required lib handles if zfs is used, it can be an uninitialized
 *        session, the initialization can be done by this function
 * @return false on error (in which case outData is not initialized)
 */
static bool queryEntryFromZFS(const QuotaBlockDevice& blockDevice, uint16_t targetNumID,
   QuotaData* outData, ZfsSession* session)
{
   if(!session->isSessionValid() )
   {
      outData->setIsValid(false);
      return false;
   }

   const LibZfs& lib = LibZfs::get();

   void* zfsHandle = session->getZfsDeviceHandle(targetNumID, blockDevice.getBlockDevicePath() );
   if(!zfsHandle)
      return false;

   uint64_t usedSizeValue = 0;
   uint64_t usedInodesValue = 0;

   std::string sizeProp;
   std::string inodeProp;

   if(outData->getType() == QuotaDataType_USER)
   {
      sizeProp = "userused@" + StringTk::uintToStr(outData->getID());
      inodeProp = "userobjused@" + StringTk::uintToStr(outData->getID());
   }
   else
   {
      sizeProp = "groupused@" + StringTk::uintToStr(outData->getID());
      inodeProp = "groupobjused@" + StringTk::uintToStr(outData->getID());
   }

   if ((*lib.zfs_prop_get_userquota_int)(zfsHandle, sizeProp.c_str(), &usedSizeValue))
   {
      LOG(QUOTA, ERR, "Error during request quota data.",
            ("ErrorAction", (*lib.libzfs_error_action)(session->getlibZfsHandle())),
            ("ErrorDescription", (*lib.libzfs_error_description)(session->getlibZfsHandle()))
         );
      return false;
   }

   if ((*lib.zfs_prop_get_userquota_int)(zfsHandle, inodeProp.c_str(), &usedInodesValue))
   {
      LOG(QUOTA, ERR, "Inode quota could not be requested. Inode quota on ZFS requires zfs >= 0.7.4.",
            ("ZFS Error", (*lib.libzfs_error_description)(session->getlibZfsHandle())));
      return false;
   }

   outData->setQuotaData(usedSizeValue, usedInodesValue);

   return true;
}


/**
 * get QuotaData for the given QuotaData which is initialized with type and ID
 *
 * @param device the QuotaBlockDevice to check
 * @param targetID the targetNumID of the storage target
 * @param outData needs to be initialized with type and ID
 * @param session a session for all required lib handles if zfs is used, it can be an uninitialized
 *        session, the initialization can be done by this function
 *
 * @return false on error (in which case outData is not initialized)
 */
static FhgfsOpsErr queryEntry(const QuotaBlockDevice& device, uint16_t targetID, QuotaData* outData,
   ZfsSession* session)
{
   int errorCode = 0;

   dqblk quotaData;                                                  // required for extX
   fs_disk_quota xfsQuotaData;                                       // required for XFS
   QuotaData tmpQuotaData(outData->getID(), outData->getType() );    // required for ZFS

   QuotaDataType quotaType = outData->getType();

   if( (quotaType != QuotaDataType_USER) && (quotaType != QuotaDataType_GROUP) )
   {
      LOG(QUOTA, ERR, "Quota request - invalid quota type.",
            ("Type", QuotaData::QuotaDataTypeToString(outData->getType())),
            ("ID", outData->getID()));

      return FhgfsOpsErr_INTERNAL;
   }

   const int subCmd = (quotaType == QuotaDataType_USER) ? USRQUOTA : GRPQUOTA;

   QuotaBlockDeviceFsType fstype = device.getFsType();
   if(fstype == QuotaBlockDeviceFsType_XFS)
   {
      errorCode = quotactl(QCMD(Q_XGETQUOTA, subCmd), device.getBlockDevicePath().c_str(),
         outData->getID(), (caddr_t)&xfsQuotaData);
   }
   else
   if (fstype == QuotaBlockDeviceFsType_ZFS)
   {
      if(!session->isSessionValid() )
      {
         if(!session->initZfsSession() )
            return FhgfsOpsErr_INTERNAL;
      }

      if(!queryEntryFromZFS(device, targetID, &tmpQuotaData, session))
      {
         LOG(QUOTA, ERR, "Quota request - ZFS query failed.",
               ("Type", QuotaData::QuotaDataTypeToString(outData->getType())),
               ("ID", outData->getID()));

         return FhgfsOpsErr_INTERNAL;
      }
   }
   else
   {
      errorCode = quotactl(QCMD(Q_GETQUOTA, subCmd), device.getBlockDevicePath().c_str(),
         outData->getID(), (caddr_t)&quotaData);
   }

   if (errorCode != 0)
   {
      errorCode = errno;

      // ignore error if no quota for user found (ESRCH) , especially for XFS (ENOENT)
      if((errorCode != ESRCH) &&
         !((device.getFsType() == QuotaBlockDeviceFsType_XFS) && (errorCode == ENOENT)))
      {
         LOG(QUOTA, ERR, "Quota request - quotactl failed.",
            ("Type", QuotaData::QuotaDataTypeToString(outData->getType())),
            ("ID", outData->getID()),
            ("sysErr", System::getErrString(errorCode)),
            ("fstype", boost::lexical_cast<std::string>(device.getFsType())));

         return FhgfsOpsErrTk::fromSysErr(errorCode);
      }

      return FhgfsOpsErr_SUCCESS;
   }

   if(fstype == QuotaBlockDeviceFsType_XFS)
   {
      uint64_t blocks = UnitTk::quotaBlockCountToByte(xfsQuotaData.d_bcount,
         device.getFsType() );
      outData->forceMergeQuotaDataCounter(blocks, xfsQuotaData.d_icount);
   }
   else
   if (fstype == QuotaBlockDeviceFsType_ZFS)
   {
      if(tmpQuotaData.isValid() )
      {
         uint64_t blocks = UnitTk::quotaBlockCountToByte(tmpQuotaData.getSize(),
            device.getFsType() );
         outData->forceMergeQuotaDataCounter(blocks, tmpQuotaData.getInodes() );
         tmpQuotaData.setIsValid(false);
      }
      else
      {
         LOG(QUOTA, ERR, "Quota request - values not valid.",
               ("Type", QuotaData::QuotaDataTypeToString(outData->getType())),
               ("ID", outData->getID()));

         return FhgfsOpsErr_INTERNAL;
      }
   }
   else
   {
      if((quotaData.dqb_valid & QIF_USAGE) != 0)
      {
         uint64_t blocks = UnitTk::quotaBlockCountToByte(quotaData.dqb_curspace,
            device.getFsType());

         outData->forceMergeQuotaDataCounter(blocks, quotaData.dqb_curinodes);
      }
      else
      {
         LOG(QUOTA, ERR, "Quota request - values not valid.",
               ("Type", QuotaData::QuotaDataTypeToString(outData->getType())),
               ("ID", outData->getID()));

         return FhgfsOpsErr_INTERNAL;
      }
   }

   return FhgfsOpsErr_SUCCESS;
}

// Get quota for a range of IDs by enumerating only the IDs that actually have a quota record
// in [rangeStart, rangeEnd].
//
// Uses different library calls depending on the fs on device.
//
// Returns SUCCESS on a completed enumeration up to maxResults, NOTSUPP if an enumeration primitive
// is unavailable, INTERNAL on other unexpected errors.
FhgfsOpsErr QuotaTk::queryEntriesInRange(const QuotaBlockDevice& device, uint16_t targetID, unsigned rangeStart,
   unsigned rangeEnd, unsigned maxResults, QuotaDataType type, QuotaDataMap& outQuotaData) {

   if((type != QuotaDataType_USER) && (type != QuotaDataType_GROUP)) {
      LOG(QUOTA, ERR, "Quota range request - invalid quota type.",
         ("Type", QuotaData::QuotaDataTypeToString(type) ) );
      return FhgfsOpsErr_INTERNAL;
   }

   if(rangeStart > rangeEnd) {
      LOG(QUOTA, ERR, "Quota range request - start ID greater than end ID.",
         ("rangeStart", rangeStart), ("rangeEnd", rangeEnd) );
      return FhgfsOpsErr_INTERNAL;
   }

   FhgfsOpsErr enumRes;
   switch(device.getFsType()) {
      case QuotaBlockDeviceFsType_XFS:
         enumRes = enumerateEntriesFromXFS(device, type, rangeStart, rangeEnd, maxResults, outQuotaData);
         break;

      case QuotaBlockDeviceFsType_EXTX:
         enumRes = enumerateEntriesFromExt(device, type, rangeStart, rangeEnd, maxResults, outQuotaData);
         break;

      case QuotaBlockDeviceFsType_ZFS:
         enumRes = enumerateEntriesFromZFS(device, targetID, type, rangeStart, rangeEnd, maxResults,
            outQuotaData);
         break;

      default:
         LOG(QUOTA, ERR, "Quota ID enumeration - unknown filesystem type.");
         return FhgfsOpsErr_NOTSUPP;
   }


   if(enumRes != FhgfsOpsErr_SUCCESS) {
      LOG(QUOTA, ERR, "Quota range request - enumeration failed", ("targetNumID", targetID) );
      return enumRes;
   }

   return FhgfsOpsErr_SUCCESS;
}

/**
 * Get quota for the given IDs, one quotactl() (or ZFS property lookup) per ID. IDs without any
 * usage are omitted from the result, IDs listed more than once are reported once.
 */
FhgfsOpsErr QuotaTk::queryEntriesInList(const QuotaBlockDevice &device, uint16_t targetID, QuotaDataType type,
   const UIntList &quotaIDs, QuotaDataMap& out) {
   ZfsSession session;

   for(const auto& id : quotaIDs) {
      if(out.count(id))
         continue;

      QuotaData data(id, type);

      auto res = queryEntry(device, targetID, &data, &session);
      if(res != FhgfsOpsErr_SUCCESS) {
         return res;
      }

      if(data.getSize() != 0 || data.getInodes() != 0)
         out.emplace(id, data);
   }

   return FhgfsOpsErr_SUCCESS;
}
