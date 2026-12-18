#pragma once

#include <common/app/config/AbstractConfig.h>
#include STORAGE_CONFIG_HEADER_FILE

// Raw operator intent for tuneForceWriteDirect. Off = never force O_DIRECT;
// Auto = force O_DIRECT iff NVMe detection resolves storage target to NVMe device.
// Force = forces O_Direct regardless what NVMe detection says (not recommended)
enum class ForceWriteDirectMode { Off, Auto, Force };


class Config : public AbstractConfig, public StorageConfigFields
{
   public:
      Config(int argc, char** argv);

   private:

      // configurables

      std::list<Path> storageDirectories;
      std::list<std::string> storeFsUUIDs;
      ForceWriteDirectMode forceWriteDirectMode = ForceWriteDirectMode::Auto;

      // internals

      virtual void loadDefaults(bool addDashes) override;
      virtual void applyConfigMap(bool enableException, bool addDashes) override;
      virtual void initImplicitVals() override;

   public:
      // getters & setters
      const std::string& getConnInterfacesList() const
      {
         return connInterfacesList;
      }

      const std::list<Path>& getStorageDirectories() const { return storageDirectories; }

      const std::list<std::string>& getStoreFsUUIDs() const { return storeFsUUIDs; }

      ForceWriteDirectMode getForceWriteDirectMode() const { return forceWriteDirectMode; }

};
