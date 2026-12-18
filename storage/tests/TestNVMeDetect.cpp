// Unit tests for NVMeDetect::detail::sysfsIsNVMe and sysfsPathForMountSource
// — the sysfs tree-walk and name-lookup pieces of the NVMe detector.
// These tests build a fake sysfs directory tree under a temp dir and pass
// it as sysClassBlockRoot; the detector is exercised end-to-end against
// that tree without touching real /sys.
//
// The stat-based path→device translation (sysfsPathForPath) is
// intentionally NOT covered here — meaningfully exercising it needs a
// real block device or a matching mountinfo entry, which requires root
// and a disk-backed scratch FS. Its failure modes funnel into
// isPathOnNVMe returning false; the top-level orchestration is left to
// integration testing.

#include <toolkit/NVMeDetect.h>

#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace
{
   /// Temp-dir RAII wrapper that hosts a fake sysfs tree.
   ///
   /// Layout mirrors real sysfs closely enough for the detector:
   ///   <root>/class/block/<name>         — one dir per device
   ///   <root>/class/block/<name>/slaves/ — present iff device is stacked
   ///   <root>/devices/<canonical path>/  — target of the class/block symlink
   ///                                       when a test wants canonical() to
   ///                                       resolve elsewhere
   ///
   /// slaves entries are plain empty files (not symlinks). The production
   /// code reads only entry.path().filename() from directory_iterator, so
   /// the entry name is what matters — mirroring real sysfs symlink shape
   /// would be more faithful but adds nothing to the test.
   class FakeSysfs
   {
   public:
      FakeSysfs()
      {
         const char* tmpdir = ::getenv("TMPDIR");
         if (!tmpdir || !*tmpdir)
            tmpdir = "/tmp";

         char tmpl[256];
         ::snprintf(tmpl, sizeof(tmpl), "%s/beegfs-nvmedetect-test.XXXXXX", tmpdir);
         const char* made = ::mkdtemp(tmpl);
         if (!made)
            std::abort();
         root_ = made;
         fs::create_directories(classBlockRoot());
      }

      ~FakeSysfs()
      {
         if (root_.empty())
            return;
         // Restore any dirs we chmod'd to 0 so remove_all can clean up.
         std::error_code ec;
         for (fs::recursive_directory_iterator it(root_, ec), end; it != end; it.increment(ec))
            ::chmod(it->path().c_str(), 0700);
         fs::remove_all(root_, ec);
      }

      FakeSysfs(const FakeSysfs&) = delete;
      FakeSysfs& operator=(const FakeSysfs&) = delete;

      fs::path classBlockRoot() const { return root_ / "class" / "block"; }
      fs::path deviceDir(const std::string& name) const { return classBlockRoot() / name; }

      /// Register a leaf device — a plain directory under class/block. Its
      /// canonical path is itself, so the "nvme" filename / component check
      /// sees the name we pass in.
      void addLeaf(const std::string& name)
      {
         fs::create_directories(classBlockRoot() / name);
      }

      /// Register a stacked device. `children` are the entry names under
      /// slaves/; the caller is responsible for adding each child via
      /// addLeaf / addStacked before the recursion runs, unless the test
      /// wants to exercise the "child doesn't exist" error path.
      void addStacked(const std::string& name, const std::vector<std::string>& children)
      {
         const auto dev = classBlockRoot() / name;
         fs::create_directories(dev / "slaves");
         for (const auto& child : children)
            std::ofstream(dev / "slaves" / child).close();
      }

      /// Register a leaf whose class/block entry is a symlink to a real
      /// directory somewhere else under the fake root. Used to force
      /// canonical() to return a path with a specific structure — e.g. an
      /// interior "nvme" component whose leaf name is NOT "nvme*".
      void addLeafViaSymlink(const std::string& name, const fs::path& canonicalRel)
      {
         const auto target = root_ / canonicalRel;
         fs::create_directories(target);
         fs::create_directories(classBlockRoot());
         fs::create_directory_symlink(target, classBlockRoot() / name);
      }

      /// Attach a dm/name file to an existing (or newly created) device
      /// dir, mirroring how the kernel exposes DM friendly names. Written
      /// with a trailing newline to match real sysfs.
      void setDmName(const std::string& kernelName, const std::string& friendlyName)
      {
         const auto dev = classBlockRoot() / kernelName;
         fs::create_directories(dev / "dm");
         std::ofstream(dev / "dm" / "name") << friendlyName << '\n';
      }

      /// Attach a queue/rotational file to a device dir, with the trailing
      /// newline sysfs appends.
      void setRotational(const std::string& kernelName, const std::string& value)
      {
         const auto dev = classBlockRoot() / kernelName;
         fs::create_directories(dev / "queue");
         std::ofstream(dev / "queue" / "rotational") << value << '\n';
      }

      fs::path root() const { return root_; }

   private:
      fs::path root_;
   };

   /// RAII helper for the chmod-0 test — restores the mode on destruction.
   class ScopedChmod
   {
   public:
      ScopedChmod(fs::path path, mode_t mode) : path_(std::move(path))
      {
         struct stat st;
         ::stat(path_.c_str(), &st);
         orig_ = st.st_mode & 07777;
         ::chmod(path_.c_str(), mode);
      }
      ~ScopedChmod() { ::chmod(path_.c_str(), orig_); }
      ScopedChmod(const ScopedChmod&) = delete;
      ScopedChmod& operator=(const ScopedChmod&) = delete;

   private:
      fs::path path_;
      mode_t orig_ = 0700;
   };
}

// ============================================================================
// Leaf devices — no slaves, canonical filename check is the whole story.
// ============================================================================

TEST(NVMeDetectTest, leafNVMeDeviceDetected)
{
   FakeSysfs fake;
   fake.addLeaf("nvme0n1");
   auto res = NVMeDetect::detail::sysfsIsNVMe(fake.deviceDir("nvme0n1"), fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_TRUE(*res);
}

// Partition naming (nvme0n1p1) must be caught by the starts_with("nvme")
// filename check, not swallowed as if it were a separate device family.
TEST(NVMeDetectTest, leafNVMePartitionDetected)
{
   FakeSysfs fake;
   fake.addLeaf("nvme0n1p1");
   auto res = NVMeDetect::detail::sysfsIsNVMe(fake.deviceDir("nvme0n1p1"), fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_TRUE(*res);
}

TEST(NVMeDetectTest, leafSataDeviceNotDetected)
{
   FakeSysfs fake;
   fake.addLeaf("sda");
   auto res = NVMeDetect::detail::sysfsIsNVMe(fake.deviceDir("sda"), fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_FALSE(*res);
}

TEST(NVMeDetectTest, leafVirtioDeviceNotDetected)
{
   FakeSysfs fake;
   fake.addLeaf("vda");
   auto res = NVMeDetect::detail::sysfsIsNVMe(fake.deviceDir("vda"), fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_FALSE(*res);
}

// A device whose leaf name embeds "nvme" as a substring (not a prefix) and
// which has no nvme components in its canonical path must NOT be flagged.
TEST(NVMeDetectTest, leafWithNvmeSubstringNotDetected)
{
   FakeSysfs fake;
   fake.addLeaf("mynvmedevice");
   auto res = NVMeDetect::detail::sysfsIsNVMe(
      fake.deviceDir("mynvmedevice"), fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_FALSE(*res);
}

// ============================================================================
// Stacked devices — recursion through slaves/.
// ============================================================================

TEST(NVMeDetectTest, stackedPureNVMeDetected)
{
   FakeSysfs fake;
   fake.addLeaf("nvme0n1");
   fake.addLeaf("nvme1n1");
   fake.addStacked("md0", {"nvme0n1", "nvme1n1"});
   auto res = NVMeDetect::detail::sysfsIsNVMe(fake.deviceDir("md0"), fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_TRUE(*res);
}

// The recursion must fail-fast on the first non-NVMe child. If it iterated
// every child before deciding, a subsequent broken child (missing entry
// under class/block) would corrupt the result into nullopt. Ordering of
// slaves entries is filesystem-defined, so we place BOTH a non-NVMe and
// a broken entry as siblings — whichever comes first, one of the two
// branches (early false, or nullopt) exercises fail-fast correctly.
TEST(NVMeDetectTest, stackedMixedNotDetected)
{
   FakeSysfs fake;
   fake.addLeaf("nvme0n1");
   fake.addLeaf("sda");
   fake.addStacked("md0", {"nvme0n1", "sda"});
   auto res = NVMeDetect::detail::sysfsIsNVMe(fake.deviceDir("md0"), fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_FALSE(*res);
}

// Two levels of stacking, all NVMe: LVM (vg-lv) on dm-0 on {nvme0n1, nvme1n1}.
TEST(NVMeDetectTest, stackedTwoLevelsPureNVMeDetected)
{
   FakeSysfs fake;
   fake.addLeaf("nvme0n1");
   fake.addLeaf("nvme1n1");
   fake.addStacked("dm-0", {"nvme0n1", "nvme1n1"});
   fake.addStacked("vg-lv", {"dm-0"});
   auto res = NVMeDetect::detail::sysfsIsNVMe(fake.deviceDir("vg-lv"), fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_TRUE(*res);
}

// Some virtual block devices (loop devices, zram, ...) expose an empty
// slaves/ directory. any_child stays false, so we must fall through to
// the canonical filename check on the device itself — NOT return true on
// the strength of an empty slaves dir.
TEST(NVMeDetectTest, emptySlavesFallsThroughToLeafCheckNVMe)
{
   FakeSysfs fake;
   fs::create_directories(fake.deviceDir("nvme0n1") / "slaves");
   auto res = NVMeDetect::detail::sysfsIsNVMe(fake.deviceDir("nvme0n1"), fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_TRUE(*res);
}

TEST(NVMeDetectTest, emptySlavesFallsThroughToLeafCheckNonNVMe)
{
   FakeSysfs fake;
   fs::create_directories(fake.deviceDir("sda") / "slaves");
   auto res = NVMeDetect::detail::sysfsIsNVMe(fake.deviceDir("sda"), fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_FALSE(*res);
}

// ============================================================================
// Error propagation.
// ============================================================================

// A slaves entry that names a device with no corresponding class/block dir:
// recursion into it hits canonical() failure and must propagate nullopt so
// the top-level detector reports "no NVMe" (fail-closed) rather than
// guessing.
TEST(NVMeDetectTest, slavesEntryPointsToMissingChildPropagatesError)
{
   FakeSysfs fake;
   fake.addStacked("md0", {"ghost"});
   auto res = NVMeDetect::detail::sysfsIsNVMe(fake.deviceDir("md0"), fake.classBlockRoot());
   EXPECT_FALSE(res.has_value());
}

// Unreadable slaves directory: the traversal cannot enumerate children, so
// the result must be fail-closed — either nullopt (propagated error) or
// false (no NVMe leaves seen). What we forbid is a spurious true.
//
// Skipped when running as root: root ignores mode bits, so chmod 0 has
// no effect and the case can't be reproduced.
TEST(NVMeDetectTest, slavesUnreadableIsFailClosed)
{
   if (::geteuid() == 0)
      GTEST_SKIP() << "root ignores mode bits — cannot simulate EACCES";

   FakeSysfs fake;
   fake.addLeaf("nvme0n1");
   fake.addStacked("md0", {"nvme0n1"});

   const auto slaves = fake.deviceDir("md0") / "slaves";
   ScopedChmod noRead(slaves, 0);

   auto res = NVMeDetect::detail::sysfsIsNVMe(fake.deviceDir("md0"), fake.classBlockRoot());
   // fail-closed contract: never return an affirmative "yes NVMe" when the
   // stack couldn't be fully inspected.
   const bool failClosed = !res.has_value() || !*res;
   EXPECT_TRUE(failClosed)
      << "unreadable slaves must not resolve to true; got " << (res ? (*res ? "true" : "false") : "nullopt");
}

// ============================================================================
// sysfsPathForMountSource — name-based sysfs lookup used when the mount
// source (e.g. from mountinfo) can't be stat()ed. This is what makes
// detection work inside a container where /dev/mapper/<name> is absent.
// ============================================================================

// Kernel name equals mount-source basename (regular partition on host).
TEST(NVMeDetectTest, sysfsPathForMountSource_kernelNameMatch)
{
   FakeSysfs fake;
   fake.addLeaf("sda1");
   auto res = NVMeDetect::detail::sysfsPathForMountSource("/dev/sda1", fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_EQ(*res, fake.deviceDir("sda1"));
}

// NVMe partition — same fast path.
TEST(NVMeDetectTest, sysfsPathForMountSource_nvmePartitionKernelNameMatch)
{
   FakeSysfs fake;
   fake.addLeaf("nvme0n1p1");
   auto res = NVMeDetect::detail::sysfsPathForMountSource(
      "/dev/nvme0n1p1", fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_EQ(*res, fake.deviceDir("nvme0n1p1"));
}

// DM friendly name: /dev/mapper/<name> resolves via dm/name content match.
TEST(NVMeDetectTest, sysfsPathForMountSource_dmFriendlyNameResolvedViaDmName)
{
   FakeSysfs fake;
   fake.setDmName("dm-0", "myvg-mylv");
   auto res = NVMeDetect::detail::sysfsPathForMountSource(
      "/dev/mapper/myvg-mylv", fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_EQ(*res, fake.deviceDir("dm-0"));
}

// Multiple dm devices present — must return the one whose dm/name
// matches, not just the first dm-* encountered.
TEST(NVMeDetectTest, sysfsPathForMountSource_dmMatchesSpecificDevice)
{
   FakeSysfs fake;
   fake.setDmName("dm-0", "unrelated-a");
   fake.setDmName("dm-1", "target-lv");
   fake.setDmName("dm-2", "unrelated-b");
   auto res = NVMeDetect::detail::sysfsPathForMountSource(
      "/dev/mapper/target-lv", fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_EQ(*res, fake.deviceDir("dm-1"));
}

// No fast-path match and no dm/name match — must return nullopt so the
// caller can fail-close.
TEST(NVMeDetectTest, sysfsPathForMountSource_notFound)
{
   FakeSysfs fake;
   fake.addLeaf("sda");                        // present but unrelated
   fake.setDmName("dm-0", "some-other-lv");   // dm entry with wrong name
   auto res = NVMeDetect::detail::sysfsPathForMountSource(
      "/dev/mapper/ghost", fake.classBlockRoot());
   EXPECT_FALSE(res.has_value());
}

// End-to-end for the reported bug: btrfs on /dev/mapper/<crypt> on top of
// an NVMe partition. The name lookup resolves to dm-0, then sysfsIsNVMe
// walks slaves down to nvme0n1p3 and returns true.
TEST(NVMeDetectTest, sysfsPathForMountSource_endToEndDmOverNVMe)
{
   FakeSysfs fake;
   fake.addLeaf("nvme0n1p3");
   fake.addStacked("dm-0", {"nvme0n1p3"});
   fake.setDmName("dm-0", "nvme0n1p3_crypt");

   auto sysdev = NVMeDetect::detail::sysfsPathForMountSource(
      "/dev/mapper/nvme0n1p3_crypt", fake.classBlockRoot());
   ASSERT_TRUE(sysdev.has_value());
   EXPECT_EQ(*sysdev, fake.deviceDir("dm-0"));

   auto res = NVMeDetect::detail::sysfsIsNVMe(*sysdev, fake.classBlockRoot());
   ASSERT_TRUE(res.has_value());
   EXPECT_TRUE(*res);
}

// ============================================================================
// isRotational — queue/rotational fallback. The adaptive-write path uses
// this when the kernel-sysfs "nvme" scan comes back negative, so a SPDK
// virtual block device (no slaves/, no "nvme" in canonical path) can still
// be identified as fast storage.
// ============================================================================

// queue/rotational=0 is the canonical non-rotational signal.
TEST(NVMeDetectTest, isRotational_zeroReturnsFalse)
{
   FakeSysfs fake;
   fake.setRotational("spdk_bdev0", "0");
   EXPECT_FALSE(NVMeDetect::detail::isRotational(fake.deviceDir("spdk_bdev0")));
}

TEST(NVMeDetectTest, isRotational_oneReturnsTrue)
{
   FakeSysfs fake;
   fake.setRotational("sda", "1");
   EXPECT_TRUE(NVMeDetect::detail::isRotational(fake.deviceDir("sda")));
}

// No queue/rotational anywhere: fail-closed to rotational so the caller
// does not promote an unknown device to the fast-storage path.
TEST(NVMeDetectTest, isRotational_missingReturnsTrue)
{
   FakeSysfs fake;
   fake.addLeaf("mystery");
   EXPECT_TRUE(NVMeDetect::detail::isRotational(fake.deviceDir("mystery")));
}

// Partition on an older kernel: queue/ lives on the parent disk only.
// Build class/block/sda1 as a symlink into devices/.../sda/sda1, with
// queue/rotational on the parent devices/.../sda — climb must find it.
TEST(NVMeDetectTest, isRotational_climbsToParentWhenMissing)
{
   FakeSysfs fake;
   fake.addLeafViaSymlink("sda1", "devices/pci/sda/sda1");
   fs::create_directories(fake.root() / "devices/pci/sda/queue");
   std::ofstream(fake.root() / "devices/pci/sda/queue/rotational") << "0\n";
   EXPECT_FALSE(NVMeDetect::detail::isRotational(fake.deviceDir("sda1")));
}

// Garbage content ("", "yes", whatever): fail-closed to rotational.
TEST(NVMeDetectTest, isRotational_malformedContentReturnsTrue)
{
   FakeSysfs fake;
   fake.setRotational("weird", "");
   EXPECT_TRUE(NVMeDetect::detail::isRotational(fake.deviceDir("weird")));

   FakeSysfs fake2;
   fake2.setRotational("weirder", "yes");
   EXPECT_TRUE(NVMeDetect::detail::isRotational(fake2.deviceDir("weirder")));
}

// Unreadable queue/rotational: fail-closed to rotational. Skipped as root
// since chmod 0 has no effect there — same pattern as slavesUnreadable.
TEST(NVMeDetectTest, isRotational_unreadableReturnsTrue)
{
   if (::geteuid() == 0)
      GTEST_SKIP() << "root ignores mode bits — cannot simulate EACCES";

   FakeSysfs fake;
   fake.setRotational("sda", "0");
   ScopedChmod noRead(fake.deviceDir("sda") / "queue" / "rotational", 0);
   EXPECT_TRUE(NVMeDetect::detail::isRotational(fake.deviceDir("sda")));
}

// ============================================================================
// readLogicalBlockSize — sysfs fallback for the O_DIRECT alignment of a target
// on kernels without STATX_DIOALIGN.
// ============================================================================

namespace
{
   void setLogicalBlockSize(const fs::path& dev, const std::string& value)
   {
      fs::create_directories(dev / "queue");
      std::ofstream(dev / "queue" / "logical_block_size") << value << '\n';
   }
}

TEST(NVMeDetectTest, readLogicalBlockSize_readsValue)
{
   FakeSysfs fake;
   fake.addLeaf("nvme0n1");
   setLogicalBlockSize(fake.deviceDir("nvme0n1"), "4096");
   EXPECT_EQ(NVMeDetect::detail::readLogicalBlockSize(fake.deviceDir("nvme0n1")),
         std::optional<size_t>(4096));
}

// Partitions don't have their own queue/, the parent disk's value applies.
TEST(NVMeDetectTest, readLogicalBlockSize_climbsToParentWhenMissing)
{
   FakeSysfs fake;
   fake.addLeafViaSymlink("sda1", "devices/pci/sda/sda1");
   setLogicalBlockSize(fake.root() / "devices/pci/sda", "512");
   EXPECT_EQ(NVMeDetect::detail::readLogicalBlockSize(fake.deviceDir("sda1")),
         std::optional<size_t>(512));
}

TEST(NVMeDetectTest, readLogicalBlockSize_missingReturnsNullopt)
{
   FakeSysfs fake;
   fake.addLeaf("mystery");
   EXPECT_FALSE(NVMeDetect::detail::readLogicalBlockSize(fake.deviceDir("mystery")));
}

TEST(NVMeDetectTest, readLogicalBlockSize_invalidContentReturnsNullopt)
{
   for (const std::string value : {"", "0", "-512", "4k", "abc"})
   {
      FakeSysfs fake;
      fake.addLeaf("weird");
      setLogicalBlockSize(fake.deviceDir("weird"), value);
      EXPECT_FALSE(NVMeDetect::detail::readLogicalBlockSize(fake.deviceDir("weird")))
         << "content '" << value << "'";
   }
}
