#pragma once

#include <filesystem>
#include <optional>

namespace NVMeDetect {

// Check if the given path resides on fast (non-rotational) storage.
//
// The sysfs kernel-driver path scan is the primary detection channel.
// When that scan comes back negative we consult queue/rotational as a fallback,
// so this returns true for the broader set of non-rotational devices - including SAS/SATA SSDs
// and SPDK-managed virtual block devices whose backing hardware is not
// exposed via sysfs. HDDs still return false. The broader result is what
// the adaptive-direct-write path actually wants to gate on.
bool isPathOnNVMe(const std::filesystem::path& path);

// queue/logical_block_size of the block device the given path resides on, nullopt if the path
// does not resolve to a block device (e.g. ZFS) or the value is unreadable.
std::optional<size_t> logicalBlockSize(const std::filesystem::path& path);

namespace detail {

// Recursive sysfs tree walker used by isPathOnNVMe. Exposed so unit tests
// can drive it against a fake sysfs tree by overriding sysClassBlockRoot.
//   true    — every leaf in the stack is an NVMe block device (canonical
//             sysfs filename starts with "nvme").
//   false   — the stack contains at least one non-NVMe leaf.
//   nullopt — a traversal error prevented a conclusive answer.
std::optional<bool> sysfsIsNVMe(
   const std::filesystem::path& sysfsdir,
   const std::filesystem::path& sysClassBlockRoot = "/sys/class/block");

// Read queue/rotational for a sysfs block device directory.
//   false — queue/rotational == 0 (non-rotational: SSD, NVMe, SPDK bdev)
//   true  — queue/rotational == 1, OR the attribute could not be read /
//           parsed. Fail-closed to "rotational" so a missing attribute
//           never promotes an unknown device to the fast-storage path.
//
// If queue/rotational is absent at the given dir (partition on an older
// kernel), the lookup is retried at the parent of the canonical path,
// which is the sysfs home of the parent disk.
bool isRotational(const std::filesystem::path& sysfsdir);

// Read queue/logical_block_size for a sysfs block device directory, climbing to the parent disk
// like isRotational. nullopt if absent, unreadable or not a positive number.
std::optional<size_t> readLogicalBlockSize(const std::filesystem::path& sysfsdir);

// Resolve a mount source device (e.g. "/dev/sda1", "/dev/nvme0n1p1",
// "/dev/mapper/vg-lv") to its sysfs directory purely by name — never
// stats /dev. That is what lets detection work inside a container mount
// namespace where /dev/mapper/ has only the control node.
//
// Lookup order:
//   1. <sysClassBlockRoot>/<basename> — kernel name matches basename
//      (sda1, nvme0n1p1, and dm-N if the caller already has the kernel
//      name).
//   2. <sysClassBlockRoot>/*/dm/name file content matches basename —
//      /dev/mapper/<friendly> → dm-N whose dm/name reads <friendly>.
//
// Returns nullopt if no sysfs entry matches. Exposed for unit tests.
std::optional<std::filesystem::path> sysfsPathForMountSource(
   const std::filesystem::path& mountDevice,
   const std::filesystem::path& sysClassBlockRoot = "/sys/class/block");

}
}
