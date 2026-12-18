#pragma once

#include <common/Common.h>
#include <common/storage/Path.h>
#include <common/storage/StorageDefinitions.h>
#include <common/storage/quota/Quota.h>



class QuotaBlockDevice;           //forward declaration

typedef std::map<uint16_t, QuotaBlockDevice> QuotaBlockDeviceMap;
typedef QuotaBlockDeviceMap::iterator QuotaBlockDeviceMapIter;

class QuotaBlockDevice
{
   public:
      QuotaBlockDevice()
      {
         this->blockDevicePath = "";
         this->fsType = QuotaBlockDeviceFsType_UNKNOWN;
      }

      QuotaBlockDevice(std::string blockDevicePath, QuotaBlockDeviceFsType fsType)
      {
         this->blockDevicePath = blockDevicePath;
         this->fsType = fsType;
      }

      static QuotaBlockDevice getBlockDeviceOfTarget(const std::string& targetPath,
            uint16_t targetNumID);
      QuotaInodeSupport quotaInodeSupportFromBlockDevice() const;

      static QuotaBlockDeviceFsType getFsType(const std::string& path);


   private:
      std::string blockDevicePath;
      QuotaBlockDeviceFsType fsType;


   public:
      // getter & setter
      std::string getBlockDevicePath() const
      {
         return blockDevicePath;
      }

      QuotaBlockDeviceFsType getFsType() const
      {
         return fsType;
      }

      void setFsType(QuotaBlockDeviceFsType fsType)
      {
         this->fsType = fsType;
      }

      bool supportsInodeQuota() const
      {
         return quotaInodeSupportFromBlockDevice() == QuotaInodeSupport_ALL_BLOCKDEVICES;
      }
};

