#include <common/toolkit/StorageTk.h>
#include "NVMeDetect.h"

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <cstring>
#include <cerrno>

extern "C" {
#include <sys/stat.h>
#include <sys/sysmacros.h>
}


static bool starts_with(std::string_view s, std::string_view prefix)
{
   return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::optional<bool> NVMeDetect::detail::sysfsIsNVMe(
   const std::filesystem::path& sysfsdir,
   const std::filesystem::path& sysClassBlockRoot)
{
   const auto slavesdir = sysfsdir / "slaves";
   std::error_code ec;

   // is_directory on a missing path returns false with ec = ENOENT - that is the
   // normal shape for a leaf block device without a slaves/ subtree.
   // Any other error (EACCES, EIO, ...) is reported.
   const bool isDir = std::filesystem::is_directory(slavesdir, ec);
   if (ec && ec != std::make_error_code(std::errc::no_such_file_or_directory)) {
      LOG(GENERAL, ERR, "is_directory failed ",
            ("sysfs slavesdir ", slavesdir.c_str()),
            ("error ", ec.message().c_str()));
      return std::nullopt;
   }
   ec.clear();

   if (isDir)
   {
      LOG(GENERAL, DEBUG, "resolving subdevices ", ("slaves dir ", slavesdir.c_str()));

      // Range-for uses the throwing operator++, so an error during walk escapes
      // the function. Hand-rolled loop with increment(ec) keeps iteration
      // errors on the std::error_code channel.
      std::filesystem::directory_iterator it{slavesdir, ec};
      if (ec) {
         LOG(GENERAL, ERR, "opening directory_iterator failed ",
               ("sysfs slavesdir ", slavesdir.c_str()),
               ("error ", ec.message().c_str()));
         return std::nullopt;
      }

      bool any_child = false;
      const std::filesystem::directory_iterator end;
      for (; !ec && it != end; it.increment(ec))
      {
         any_child = true;
         const auto child = sysClassBlockRoot / it->path().filename();
         auto child_res = sysfsIsNVMe(child, sysClassBlockRoot);
         if (!child_res) { // error case
            return std::nullopt;
         }
         if (!child_res.value()) { // any child device is not an NVMe -> mixed case
            return false;
         }
      }
      // libstdc++'s increment(ec) resets the iterator to end on error, so an in-body `if (ec)` would never fire.
      if (ec) {
         LOG(GENERAL, ERR, "directory_iterator traversal failed ",
               ("sysfs slavesdir ", slavesdir.c_str()),
               ("error ", ec.message().c_str()));
         return std::nullopt;
      }
      if (any_child) {
         return true;
      }
   }

   LOG(GENERAL, DEBUG, "resolving ", ("sysfs dir ", sysfsdir.c_str()));
   const auto real = std::filesystem::canonical(sysfsdir, ec);
   if (ec) {
      LOG(GENERAL, ERR, "canonical failed on ", ("path ", sysfsdir.c_str()),
            ("error ", ec.message().c_str()));
      return std::nullopt;
   }
   LOG(GENERAL, DEBUG, "checking for \"nvme\" prefix in ", ("path ", real.c_str()));
   if (starts_with(real.filename().string(), "nvme")) {
      return true;
   }

   return false;
}

std::optional<std::filesystem::path> NVMeDetect::detail::sysfsPathForMountSource(
   const std::filesystem::path& mountDevice,
   const std::filesystem::path& sysClassBlockRoot)
{
   const std::string name = mountDevice.filename().string();
   if (name.empty()) {
      LOG(GENERAL, ERR, "mount source has empty basename ",
            ("device ", mountDevice.c_str()));
      return std::nullopt;
   }

   std::error_code ec;

   // Fast path: kernel name equals basename (sda1, nvme0n1p1, or dm-N if
   // the mount source already uses the kernel name).
   auto direct = sysClassBlockRoot / name;
   if (std::filesystem::exists(direct, ec)) {
      return direct;
   }
   ec.clear();

   // Slow path: DM friendly name (typically /dev/mapper/<friendly>). Match
   // by reading each dm/name file. Content-match instead of maintaining a
   // separate friendly→kernel table keeps this short; the enumeration is
   // over a handful of block devices.
   std::filesystem::directory_iterator it{sysClassBlockRoot, ec};
   if (ec) {
      LOG(GENERAL, ERR, "opening directory_iterator failed ",
            ("dir ", sysClassBlockRoot.c_str()),
            ("error ", ec.message().c_str()));
      return std::nullopt;
   }

   const std::filesystem::directory_iterator end;
   for (; !ec && it != end; it.increment(ec))
   {
      std::ifstream f(it->path() / "dm" / "name");
      if (!f)
         continue;

      std::string content;
      std::getline(f, content); // getline strips the trailing newline
      if (content == name)
         return it->path();
   }
   if (ec) {
      LOG(GENERAL, ERR, "directory_iterator traversal failed ",
            ("dir ", sysClassBlockRoot.c_str()),
            ("error ", ec.message().c_str()));
      return std::nullopt;
   }

   // expected for targets without a block device (ZFS, tmpfs, NFS, overlay)
   LOG(GENERAL, DEBUG, "no sysfs entry matches mount source ",
         ("device ", mountDevice.c_str()));
   return std::nullopt;
}

static std::optional<std::filesystem::path> sysfsPathForPath(const std::filesystem::path& path)
{
   // check if we can go the fast path or if we have an anonymous device (major(st.st_dev) == 0)
   struct stat st;
   if (::stat(path.c_str(), &st) !=0) {
      LOG(GENERAL, ERR, "stat failed! ", ("path ", path.c_str()), ("error ", ::strerror(errno)));
      return std::nullopt;
   }

   if (::major(st.st_dev) == 0) // anonymous/virtual fs
   {
      LOG(GENERAL, DEBUG, "virtual/anonymous device detected read mount information for ",
            ("path", path.c_str()));

      auto [success, mnt] = StorageTk::findMountForPath(path);
      if (!success) {
         LOG(GENERAL, ERR, "Error while resolving mount information for ", ("path ", path.c_str()));
         return std::nullopt;
      }

      LOG(GENERAL, DEBUG, "resolved mount information ",
            ("path", mnt.path.c_str()),
            ("device", mnt.device.c_str()));

      // Resolve via sysfs by name — do not stat the /dev node. Inside a
      // container's mount namespace the /dev/mapper/ symlinks may not
      // exist even when the underlying block device is fully accessible
      // via /sys.
      return NVMeDetect::detail::sysfsPathForMountSource(mnt.device);
   }

   return {"/sys/dev/block/" + std::to_string(::major(st.st_dev))
            + ':' + std::to_string(::minor(st.st_dev))};
}

bool NVMeDetect::detail::isRotational(const std::filesystem::path& sysfsdir)
{
   // Read queue/rotational, trimming trailing whitespace (sysfs appends \n).
   const auto read = [](const std::filesystem::path& file) -> std::optional<bool> {
      std::error_code ec;
      if (!std::filesystem::exists(file, ec) || ec)
         return std::nullopt;
      std::ifstream f(file);
      if (!f)
         return std::nullopt;
      std::string content;
      std::getline(f, content);
      if (content == "0")
         return false;
      if (content == "1")
         return true;
      LOG(GENERAL, ERR, "unexpected queue/rotational content ",
            ("file ", file.c_str()), ("content ", content.c_str()));
      return std::nullopt;
   };

   // Primary: queue/rotational at the device's own sysfs dir.
   if (auto r = read(sysfsdir / "queue" / "rotational"))
      return *r;

   // Fallback: partitions on older kernels don't expose their own queue/.
   // Resolve the canonical path and consult the parent disk directly.
   std::error_code ec;
   const auto real = std::filesystem::canonical(sysfsdir, ec);
   if (!ec) {
      const auto parent = real.parent_path();
      if (!parent.empty() && parent != real) {
         if (auto r = read(parent / "queue" / "rotational"))
            return *r;
      }
   }

   LOG(GENERAL, DEBUG, "queue/rotational unavailable, assuming rotational ",
         ("sysfsdir ", sysfsdir.c_str()));
   return true;
}

std::optional<size_t> NVMeDetect::detail::readLogicalBlockSize(
   const std::filesystem::path& sysfsdir)
{
   const auto read = [](const std::filesystem::path& file) -> std::optional<size_t> {
      std::ifstream f(file);
      if (!f)
         return std::nullopt;
      std::string content;
      std::getline(f, content);
      if (content.empty() || content.find_first_not_of("0123456789") != std::string::npos)
         return std::nullopt;
      try {
         const unsigned long value = std::stoul(content);
         if (!value)
            return std::nullopt;
         return value;
      } catch (const std::exception&) {
         return std::nullopt;
      }
   };

   if (auto r = read(sysfsdir / "queue" / "logical_block_size"))
      return r;

   // partitions don't expose their own queue/, consult the parent disk
   std::error_code ec;
   const auto real = std::filesystem::canonical(sysfsdir, ec);
   if (!ec) {
      const auto parent = real.parent_path();
      if (!parent.empty() && parent != real)
         return read(parent / "queue" / "logical_block_size");
   }

   return std::nullopt;
}

std::optional<size_t> NVMeDetect::logicalBlockSize(const std::filesystem::path& path)
{
   std::error_code ec;
   const auto real_path = std::filesystem::canonical(path, ec);
   if (ec)
      return std::nullopt;

   auto sysdev = sysfsPathForPath(real_path);
   if (!sysdev)
      return std::nullopt;

   return detail::readLogicalBlockSize(*sysdev);
}

bool NVMeDetect::isPathOnNVMe(const std::filesystem::path& path)
{
   std::error_code ec;
   const auto real_path = std::filesystem::canonical(path, ec);
   if (ec) {
      LOG(GENERAL, ERR, "canonical failed on ", ("path ", path.c_str()),
            ("error ", ec.message().c_str()));
      return false;
   }
   auto sysdev = sysfsPathForPath(real_path);
   if (!sysdev) {
      LOG(GENERAL, NOTICE, "No block device found, assuming no NVMe for ",
            ("path ", real_path.c_str()));
      return false;
   }
   auto ret = detail::sysfsIsNVMe(sysdev.value());
   if (!ret) {
      // Fail-closed on traversal error: we never saw a complete picture
      // of the stack, so do not consult the rotational fallback here.
      LOG(GENERAL, ERR, "Error in sysfs resolution for ", ("path ", real_path.c_str()));
      return false;
   }
   if (ret.value()) {
      LOG(GENERAL, NOTICE, "NVMe device detected for ", ("path ", real_path.c_str()));
      return true;
   }

   if (!detail::isRotational(sysdev.value())) {
      LOG(GENERAL, NOTICE,
            "Non-rotational device detected via queue/rotational fallback for ",
            ("path ", real_path.c_str()));
      return true;
   }

   LOG(GENERAL, NOTICE, "No NVMe detected for ", ("path ", real_path.c_str()));
   return false;
}
