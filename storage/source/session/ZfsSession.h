#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>

#define ZFSSESSION_ZFS_TYPE            1 // must be same as ZFS_TYPE_FILESYSTEM from libzfs

// zfs_userquota_prop_t values (stable across ZFS >= 0.7.0); the *OBJUSED props require >= 0.7.4
#define ZFSSESSION_ZFS_PROP_USERUSED      0
#define ZFSSESSION_ZFS_PROP_GROUPUSED     2
#define ZFSSESSION_ZFS_PROP_USEROBJUSED   4
#define ZFSSESSION_ZFS_PROP_GROUPOBJUSED  6

// libzfs zfs_userspace callback: invoked once per (domain, rid) that has usage
typedef int (*ZfsUserspaceCb)(void* arg, const char* domain, uint32_t rid, uint64_t space);

// dlclose() the libzfs handle owned by LibZfs::dl. Defined in ZfsSession.cpp (uses dlfcn/logging).
struct LibZfsDlCloser {
   void operator()(void* handle) const;
};

struct LibZfs {
   bool isAvailable;

   // The loaded library; closed automatically when this LibZfs is destroyed (i.e. at process
   // exit for the LibZfs::get() singleton, or immediately on a failed init).
   std::unique_ptr<void, LibZfsDlCloser> dl;

   // init libzfs
   void* (*libzfs_init)();
   // release libzfs handle
   void (*libzfs_fini)(void*);
   // get error description
   char* (*libzfs_error_description)(void*);
   // get error action
   char* (*libzfs_error_action)(void*);

   // open zfs pool
   void* (*zfs_open)(void*, const char*, int);
   // close zfs pool
   void (*zfs_close)(void*);

   // query quota directly
   int (*zfs_prop_get_userquota_int)(void*, const char*, uint64_t*);
   // enumerate quota, may be nullptr if not supported
   int (*zfs_userspace)(void* zhp, int prop, ZfsUserspaceCb func, void* arg);

   // Return the process-wide libzfs (dlopen handle + resolved function pointers). Loaded and probed
   // exactly once on first access (thread-safe via the function-local static). Check isAvailable
   // before using the function pointers.
   static const LibZfs& get();
};

class ZfsSession
{
   public:
      ZfsSession();
      virtual ~ZfsSession();
      bool initZfsSession();

      void* getZfsDeviceHandle(uint16_t targetNumID, std::string path);


   private:
      // handle of the libzfs from libzfs_init()
      void* libZfsHandle;
      // ZFS pool handles, the type is zfs_handle_t*
      std::map<uint16_t, void*> poolHandles;
      bool isValid;

   public:
      void* getlibZfsHandle()
      {
         return this->libZfsHandle;
      }

      bool isSessionValid()
      {
         return this->isValid;
      }
};

