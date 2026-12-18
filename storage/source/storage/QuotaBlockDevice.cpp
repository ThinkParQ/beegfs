#include <common/app/log/LogContext.h>
#include <common/toolkit/StorageTk.h>
#include "QuotaBlockDevice.h"

#include <sys/stat.h>
#include <mntent.h>
#include <fstab.h>

#include <sys/statfs.h>
#include <linux/magic.h>

/**
 * checks one storage target path and creates a QuotaBlockDevice
 *
 * @param targetPath path to block device to check
 * @param targetNumID targetNumID of the storage target to check
 */
QuotaBlockDevice QuotaBlockDevice::getBlockDeviceOfTarget(const std::string& targetPath,
      uint16_t targetNumID)
{
   const auto mountFound = StorageTk::findMountForPath(targetPath);
   if (mountFound.first)
   {
      QuotaBlockDevice blockDevice(mountFound.second.device, getFsType(targetPath));

      return blockDevice;
   }

   return {};
}

QuotaInodeSupport QuotaBlockDevice::quotaInodeSupportFromBlockDevice() const
{
   switch(fsType)
   {
      case QuotaBlockDeviceFsType_EXTX: //no break because both FS requires the same handling
      case QuotaBlockDeviceFsType_XFS:
         return QuotaInodeSupport_ALL_BLOCKDEVICES;
         break;
      case QuotaBlockDeviceFsType_ZFS:
         return QuotaInodeSupport_ALL_BLOCKDEVICES;
         break;
      default:
         return QuotaInodeSupport_UNKNOWN;
         break;
   }
}

QuotaBlockDeviceFsType QuotaBlockDevice::getFsType(const std::string& path)
{
   struct statfs stats;
   const auto result = statfs(path.c_str(), &stats);

   if (result != 0)
   {
      const auto err = errno;
      throw std::runtime_error("Error getting FS Type of " + path + ":" + strerror(err));
   }

   switch (stats.f_type)
   {
   case EXT4_SUPER_MAGIC: /* same magic for EXT2/3 */
      return QuotaBlockDeviceFsType_EXTX;
   case 0x58465342:       /* from statfs man page */
      return QuotaBlockDeviceFsType_XFS;
   case 0x2fc12fc1:       /* found by running statfs on a zfs */
      return QuotaBlockDeviceFsType_ZFS;
   }

   return QuotaBlockDeviceFsType_UNKNOWN;
}
