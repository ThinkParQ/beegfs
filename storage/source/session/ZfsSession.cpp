#include <common/app/log/Logger.h>
#include <program/Program.h>
#include <dlfcn.h>

#include "ZfsSession.h"

static bool checkDlsymError(const char* name) {
   const char* error = dlerror();
   if(error != nullptr) {
      LOG(QUOTA, ERR, "Resolving function address via dlsym() failed", name, error);
      return false;
   }

   return true;
}

void LibZfsDlCloser::operator()(void* handle) const {
   if(handle && dlclose(handle))
      LOG(QUOTA, ERR, "Closing libzfs via dlclose() failed", dlerror());
}

static const LibZfs openLibZfs() {
   LibZfs libzfs {};

   // Disable ZFS quota support if set by config - this prevents loading the library
   if(Program::getApp()->getConfig()->getQuotaDisableZfsSupport() )
   {
      LOG(QUOTA, NOTICE, "ZFS quota support is disabled via quotaDisableZfsSupport.");
      return libzfs;
   }

   // Try to load libzfs from these sonames in order - we don't know which version is present, but
   // need at least OpenZFS 2.0 to properly work. We add some bigger numbers preventive for future
   // versions. The last fallback is the dev-package symlink which requires the dev/devel package to
   // be installed (the old behavior).
   const char* LIB_NAMES[] = {
      "libzfs.so.10",
      "libzfs.so.9",
      "libzfs.so.8",
      "libzfs.so.7", // >= 2.4
      "libzfs.so.6", // >= 2.2
      "libzfs.so.4", // >= 2.0
      "libzfs.so",
   };

   // If the open succeeds, libzfs.dl owns the pointer and frees the resource via the unique_ptrs
   // custom deleter when dropped.
   for(auto name : LIB_NAMES) {
      libzfs.dl.reset(dlopen(name, RTLD_LAZY));
      if(libzfs.dl)
         break;
   }

   if(!libzfs.dl) {
      LOG(GENERAL, ERR, "Loading libzfs via dlopen() failed. Please make sure the ZFS runtime "
         "library (libzfs) is installed.", ("error", dlerror()));
      return libzfs;
   }

   void* const dl = libzfs.dl.get();

   // clear any stale error from skipped SONAME candidates so the dlsym checks below see only their own
   dlerror();

   libzfs.libzfs_init = (void* (*)()) dlsym(dl, "libzfs_init");
   if(!checkDlsymError("libzfs_init"))
      return LibZfs {};

   libzfs.libzfs_fini = (void (*)(void*)) dlsym(dl, "libzfs_fini");
   if(!checkDlsymError("libzfs_fini"))
      return LibZfs {};

   libzfs.libzfs_error_description = (char* (*)(void*)) dlsym(dl, "libzfs_error_description");
   if(!checkDlsymError("libzfs_error_description"))
      return LibZfs {};

   libzfs.libzfs_error_action = (char* (*)(void*)) dlsym(dl, "libzfs_error_action");
   if(!checkDlsymError("libzfs_error_action"))
      return LibZfs {};

   libzfs.zfs_open = (void* (*)(void*, const char*, int)) dlsym(dl, "zfs_open");
   if(!checkDlsymError("zfs_open"))
      return LibZfs {};

   libzfs.zfs_close = (void (*)(void*)) dlsym(dl, "zfs_close");
   if(!checkDlsymError("zfs_close"))
      return LibZfs {};

   libzfs.zfs_prop_get_userquota_int = (int (*)(void*, const char*, uint64_t*)) dlsym(dl, "zfs_prop_get_userquota_int");
   if(!checkDlsymError("zfs_prop_get_userquota_int"))
      return LibZfs {};

   // Used by quota ID enumeration. Present in every libzfs we support (since ZFSonLinux 0.6.0), but
   // kept as a checked pointer so a genuinely ancient libzfs fails cleanly instead of null-derefing.
   libzfs.zfs_userspace = (int (*)(void*, int, ZfsUserspaceCb, void*)) dlsym(dl, "zfs_userspace");
   if(!checkDlsymError("zfs_userspace"))
      LOG(QUOTA, ERR, "zfs_userspace is unavailable (libzfs older than any supported version); ZFS quota ID enumeration will not work.");

   libzfs.isAvailable = true;

   return libzfs;
}

// Return the zfs library struct
// This uses a local singleton which is guaranteed to be instanced only once, thus is thread safe.
// openLibZfs() logs the specific cause (disabled by config / dlopen failure / missing symbol) exactly
// once during init; callers must check isAvailable (and zfs_userspace) before using it.
const LibZfs& LibZfs::get() {
   static const LibZfs instance = openLibZfs();
   return instance;
}


/**
 * dummy constructor, constructs a invalid ZfsSession, this constructor doesn't require the libzfs,
 * the method initZfsSession can make the session valid if the installed libzfs is working with this
 * implementation. The session must be initialized if a zfs block device is detected.
 */
ZfsSession::ZfsSession()
{
   this->libZfsHandle = NULL;
   this->isValid = false;
}

ZfsSession::~ZfsSession()
{
   if(!this->libZfsHandle)
      return;

   const LibZfs& lib = LibZfs::get();

   for(const auto& el : poolHandles)
      lib.zfs_close(el.second);

   lib.libzfs_fini(this->libZfsHandle);
}

/**
 * initialize the ZfsSession by creating a per-session libzfs handle from the process-wide libzfs
 * (function pointers come from LibZfs::get()). Sets the valid flag on success.
 *
 * @return true if the session's libzfs handle was created successfully
 */
bool ZfsSession::initZfsSession()
{
   if(this->isValid)
      return true;

   const LibZfs& lib = LibZfs::get();
   if(!lib.isAvailable)
      return false;

   // each session owns its own libzfs handle; libzfs is not thread-safe across a shared handle
   this->libZfsHandle = lib.libzfs_init();
   if(!this->libZfsHandle)
   {
      LOG(QUOTA, ERR, "libzfs_init failed to create a handle");
      return false;
   }

   this->isValid = true;
   return true;
}

/**
 * checks for a existing blockdevice/pool handle (zfs_handle_t*) or creates a new zfs
 * blockdevice/pool handle (zfs_handle_t*) for the given path an targetNumID
 *
 * @param targetNumID the targetNumID of the storage target
 * @param path the path of the blockdevice/poolname
 * @return returns a zfs blockdevice/pool handle (zfs_handle_t*) or NULL if a error occurs
 */
void* ZfsSession::getZfsDeviceHandle(uint16_t targetNumID, std::string path)
{
   if(!this->isValid)
      return NULL;

   auto iter = poolHandles.find(targetNumID);

   if(iter != this->poolHandles.end() )
      return iter->second;

   const LibZfs& lib = LibZfs::get();

   void* newFsHandle = lib.zfs_open(this->libZfsHandle, path.c_str(), ZFSSESSION_ZFS_TYPE);
   if(!newFsHandle)
   {
      LOG(QUOTA, ERR, "Error during create of zfs pool handle.",
            ("ErrorAction", lib.libzfs_error_action(this->libZfsHandle)),
            ("ErrorDescription", lib.libzfs_error_description(this->libZfsHandle)));
      return NULL;
   }

   poolHandles.insert(std::pair<uint16_t, void*>(targetNumID, newFsHandle));
   return newFsHandle;
}
