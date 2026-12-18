// Tests for FdModeSwitch, the lock behind SessionLocalFile::withFdMode() that keeps a session
// fd's O_DIRECT flag stable during IO and serializes toggling it.
//
// - Lock semantics: IOs in the fd's current mode share the lock, a mode flip is exclusive, and a
//   pending flip holds back new same-mode IOs. These tests do not need O_DIRECT support: the
//   guard keeps its (exclusive) ownership even if fcntl fails, e.g. on tmpfs.
// - Flip test: the fd's O_DIRECT flag actually follows the requested mode.
// - Race test: two threads hammer the same fd with alternating buffered / O_DIRECT writes. A flip
//   while the other thread's IO is in flight shows up as EINVAL (unaligned buffered write on an
//   O_DIRECT fd) or as clobbered data. Best run under TSan.
//
// The flip and race tests need a filesystem that supports O_DIRECT with a detectable alignment
// (set TMPDIR to a disk-backed FS); they are skipped otherwise.
//
// Blocking is asserted by "did not acquire within kBlockedWait". sameModeWaitsBehindPendingFlip
// additionally relies on the flipping thread having registered as waiter within kBlockedWait, so
// it could fail spuriously on an extremely overloaded machine.

#include <net/msghelpers/MsgHelperIO.h>
#include <session/FdModeSwitch.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
   constexpr auto kBlockedWait = std::chrono::milliseconds(100);
   constexpr auto kAcquireTimeout = std::chrono::milliseconds(5000);

   /// Poll until flag is set or the timeout elapses. Returns the final flag value.
   bool waitFor(const std::atomic<bool>& flag, std::chrono::milliseconds timeout)
   {
      const auto deadline = std::chrono::steady_clock::now() + timeout;
      while (!flag.load() && std::chrono::steady_clock::now() < deadline)
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
      return flag.load();
   }

   std::string makeTempPath()
   {
      const char* tmpdir = ::getenv("TMPDIR");
      if (!tmpdir || !*tmpdir)
         tmpdir = "/tmp";

      char tmpl[256];
      ::snprintf(tmpl, sizeof(tmpl), "%s/beegfs-fdmodeguard.XXXXXX", tmpdir);
      const int fd = ::mkstemp(tmpl);
      if (fd < 0)
         return {};
      ::close(fd);
      return tmpl;
   }

   /// Buffered temp file for the lock-semantics tests.
   struct TempFile
   {
      std::string path = makeTempPath();
      int fd = path.empty() ? -1 : ::open(path.c_str(), O_RDWR);

      ~TempFile()
      {
         if (fd >= 0)
            ::close(fd);
         if (!path.empty())
            ::unlink(path.c_str());
      }
   };

   // Page-aligned RAII buffer filled with a seed-based pattern.
   struct AlignedPattern
   {
      std::unique_ptr<void, decltype(&std::free)> raw{nullptr, &std::free};
      size_t bytes = 0;

      static AlignedPattern make(size_t bytes, uint8_t seed)
      {
         AlignedPattern p;
         void* r = nullptr;
         if (::posix_memalign(&r, ::sysconf(_SC_PAGESIZE), bytes) != 0)
            return p;
         p.raw.reset(r);
         p.bytes = bytes;
         for (size_t i = 0; i < bytes; ++i)
            static_cast<char*>(r)[i] = static_cast<char>(seed + i);
         return p;
      }

      const void* data() const { return raw.get(); }
      size_t size() const { return bytes; }
      bool empty() const { return raw == nullptr; }
   };

   struct DirectSupport
   {
      bool supported;
      size_t blockSize;
      std::string path;
      int fd = -1;
   };

   // Open an O_DIRECT-capable temp file, returned with O_DIRECT cleared. Returns
   // supported=false when the scratch FS refuses O_DIRECT or its alignment is unknown/unsupported.
   DirectSupport openDirectCapable()
   {
      const std::string path = makeTempPath();
      if (path.empty())
         return {false, 0, {}, -1};

      const int fd = ::open(path.c_str(), O_RDWR | O_DIRECT);
      if (fd < 0)
      {
         ::unlink(path.c_str());
         return {false, 0, {}, -1};
      }

      // O_DIRECT alignment detected like a storage target does
      const std::filesystem::path dir = std::filesystem::path(path).parent_path();
      const int dirFD = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY);
      const size_t blockSize = dirFD < 0 ? 0 : MsgHelperIO::detectDirectIOAlignment(dirFD, dir);
      if (dirFD >= 0)
         ::close(dirFD);
      if (!MsgHelperIO::isSupportedDIOAlign(blockSize))
      {
         ::close(fd);
         ::unlink(path.c_str());
         return {false, 0, {}, -1};
      }

      const int flags = ::fcntl(fd, F_GETFL);
      ::fcntl(fd, F_SETFL, flags & ~O_DIRECT);

      return {true, blockSize, path, fd};
   }

   bool fdHasDirect(int fd)
   {
      return (::fcntl(fd, F_GETFL) & O_DIRECT) != 0;
   }
}


// ============================================================================
// Lock semantics
// ============================================================================

TEST(FdModeGuardTest, sameModeGuardsShare)
{
   TempFile file;
   ASSERT_GE(file.fd, 0);

   FdModeSwitch modeSwitch;
   modeSwitch.setInitialMode(false);

   auto guard = modeSwitch.acquire(file.fd, false);
   EXPECT_FALSE(guard.isExclusive());
   EXPECT_FALSE(guard.failed());

   std::atomic<bool> acquired{false};
   std::thread t([&]
   {
      auto other = modeSwitch.acquire(file.fd, false);
      EXPECT_FALSE(other.isExclusive());
      acquired = true;
   });

   EXPECT_TRUE(waitFor(acquired, kAcquireTimeout));
   t.join();
}

TEST(FdModeGuardTest, flipWaitsForSharedHolders)
{
   TempFile file;
   ASSERT_GE(file.fd, 0);

   FdModeSwitch modeSwitch;
   modeSwitch.setInitialMode(false);

   std::optional<FdModeSwitch::Guard> shared;
   shared.emplace(modeSwitch.acquire(file.fd, false));

   std::atomic<bool> acquired{false};
   std::thread t([&]
   {
      // fcntl(O_DIRECT) may fail here (e.g. tmpfs); ownership is exclusive either way
      auto flip = modeSwitch.acquire(file.fd, true);
      EXPECT_TRUE(flip.isExclusive());
      acquired = true;
   });

   EXPECT_FALSE(waitFor(acquired, kBlockedWait));

   shared.reset();

   EXPECT_TRUE(waitFor(acquired, kAcquireTimeout));
   t.join();
}

// Once a flip waits, new IOs in the current mode must queue behind it, even though the lock is
// only held shared, so a stream of same-mode IOs cannot starve the flip.
TEST(FdModeGuardTest, sameModeWaitsBehindPendingFlip)
{
   TempFile file;
   ASSERT_GE(file.fd, 0);

   FdModeSwitch modeSwitch;
   modeSwitch.setInitialMode(false);

   std::optional<FdModeSwitch::Guard> shared;
   shared.emplace(modeSwitch.acquire(file.fd, false));

   std::atomic<bool> flipAcquired{false};
   std::atomic<bool> releaseFlip{false};
   std::thread flipper([&]
   {
      auto flip = modeSwitch.acquire(file.fd, true);
      flipAcquired = true;
      while (!releaseFlip.load())
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
   });

   // give the flipper time to register as waiter
   EXPECT_FALSE(waitFor(flipAcquired, kBlockedWait));

   std::atomic<bool> sameModeAcquired{false};
   std::thread sameMode([&]
   {
      auto guard = modeSwitch.acquire(file.fd, false);
      sameModeAcquired = true;
   });

   EXPECT_FALSE(waitFor(sameModeAcquired, kBlockedWait));

   // drop the original shared hold: the flip goes first ...
   shared.reset();
   EXPECT_TRUE(waitFor(flipAcquired, kAcquireTimeout));
   EXPECT_FALSE(waitFor(sameModeAcquired, kBlockedWait));

   // ... and the same-mode IO only after it
   releaseFlip = true;
   EXPECT_TRUE(waitFor(sameModeAcquired, kAcquireTimeout));

   flipper.join();
   sameMode.join();
}

TEST(FdModeGuardTest, movedFromGuardDoesNotRelease)
{
   TempFile file;
   ASSERT_GE(file.fd, 0);

   FdModeSwitch modeSwitch;
   modeSwitch.setInitialMode(false);

   std::optional<FdModeSwitch::Guard> outer;
   {
      auto inner = modeSwitch.acquire(file.fd, false);
      outer.emplace(std::move(inner));
   } // moved-from inner is destroyed here and must not release the shared hold

   std::atomic<bool> acquired{false};
   std::thread t([&]
   {
      auto flip = modeSwitch.acquire(file.fd, true);
      acquired = true;
   });

   EXPECT_FALSE(waitFor(acquired, kBlockedWait));

   outer.reset();

   EXPECT_TRUE(waitFor(acquired, kAcquireTimeout));
   t.join();
}


// ============================================================================
// Flip and race tests (need O_DIRECT support)
// ============================================================================

TEST(FdModeGuardTest, flipFollowsRequestedMode)
{
   DirectSupport ds = openDirectCapable();
   if (!ds.supported)
      GTEST_SKIP() << "O_DIRECT not supported on scratch filesystem (set TMPDIR to a disk-backed FS)";

   FdModeSwitch modeSwitch;
   modeSwitch.setInitialMode(false);

   {
      auto guard = modeSwitch.acquire(ds.fd, true);
      EXPECT_FALSE(guard.failed());
      EXPECT_TRUE(guard.isExclusive());
      EXPECT_TRUE(fdHasDirect(ds.fd));
   }

   {
      auto guard = modeSwitch.acquire(ds.fd, true); // already direct => shared
      EXPECT_FALSE(guard.isExclusive());
      EXPECT_TRUE(fdHasDirect(ds.fd));
   }

   {
      auto guard = modeSwitch.acquire(ds.fd, false);
      EXPECT_FALSE(guard.failed());
      EXPECT_TRUE(guard.isExclusive());
      EXPECT_FALSE(fdHasDirect(ds.fd));
   }

   ::close(ds.fd);
   ::unlink(ds.path.c_str());
}

TEST(FdModeGuardTest, concurrentTogglesDoNotCorrupt)
{
   DirectSupport ds = openDirectCapable();
   if (!ds.supported)
      GTEST_SKIP() << "O_DIRECT not supported on scratch filesystem (set TMPDIR to a disk-backed FS)";

   const size_t blockSize = ds.blockSize;
   ASSERT_GT(blockSize, 0u);

   FdModeSwitch modeSwitch;
   modeSwitch.setInitialMode(false);
   constexpr int iters = 200;

   // Per-iteration stride is one A slot + one B slot, side by side and non-overlapping:
   //     iter i  |<--- A: 1 block --->|<--- B: 2 blocks --->|
   //     offset   3*i*bs               3*i*bs + bs
   // Every byte in the file is written by exactly one thread at exactly one offset, so a byte
   // mismatch on readback can only be caused by a torn fcntl flip or a mis-issued pwrite, not
   // by A and B racing on the same range.
   //
   // A writes buffered with an unaligned length, so it fails with EINVAL if B's flip to O_DIRECT
   // is not excluded while A's pwrite runs. B writes block-aligned O_DIRECT.
   constexpr size_t smallLen = 100;
   const off_t strideBytes = static_cast<off_t>(3) * blockSize;
   auto smallBuf = AlignedPattern::make(smallLen, 0xA0);
   auto largeBuf = AlignedPattern::make(blockSize * 2, 0xB0);
   ASSERT_FALSE(smallBuf.empty());
   ASSERT_FALSE(largeBuf.empty());

   std::atomic<bool> anyError{false};

   auto writeUnder = [&](bool wantDio, const void* buf, size_t count, off_t offset, int& err)
   {
      auto guard = modeSwitch.acquire(ds.fd, wantDio);
      if (guard.failed())
      {
         err = guard.lastErrno();
         return ssize_t(-1);
      }

      const ssize_t r = ::pwrite(ds.fd, buf, count, offset);
      if (r < 0)
         err = errno;
      return r;
   };

   auto workerA = [&]() {
      for (int i = 0; i < iters; ++i)
      {
         int err = 0;
         const off_t off = static_cast<off_t>(i) * strideBytes;
         const ssize_t r = writeUnder(/*wantDio=*/false, smallBuf.data(), smallLen, off, err);
         if (r != static_cast<ssize_t>(smallLen))
         {
            anyError.store(true);
            ADD_FAILURE() << "worker A pwrite failed at iter " << i << " off " << off
                          << " res " << r << " errno " << err;
            return;
         }
      }
   };
   auto workerB = [&]() {
      for (int i = 0; i < iters; ++i)
      {
         int err = 0;
         const off_t off = static_cast<off_t>(i) * strideBytes + blockSize;
         const ssize_t r = writeUnder(/*wantDio=*/true, largeBuf.data(), blockSize * 2, off, err);
         if (r != static_cast<ssize_t>(blockSize * 2))
         {
            anyError.store(true);
            ADD_FAILURE() << "worker B pwrite failed at iter " << i << " off " << off
                          << " res " << r << " errno " << err;
            return;
         }
      }
   };

   std::thread tA(workerA), tB(workerB);
   tA.join();
   tB.join();

   ASSERT_FALSE(anyError.load());

   // Verify content via a fresh buffered fd (no alignment rules).
   ::close(ds.fd);
   const int rfd = ::open(ds.path.c_str(), O_RDONLY);
   ASSERT_GE(rfd, 0);

   std::vector<char> readback(smallLen);
   for (int i = 0; i < iters; ++i)
   {
      const off_t off = static_cast<off_t>(i) * strideBytes;
      ASSERT_EQ(::pread(rfd, readback.data(), smallLen, off), static_cast<ssize_t>(smallLen));
      for (size_t j = 0; j < smallLen; ++j)
         ASSERT_EQ(readback[j], static_cast<char>(0xA0 + j))
            << "worker A slot " << i << " byte " << j << " clobbered";
   }

   std::vector<char> readback2(blockSize * 2);
   for (int i = 0; i < iters; ++i)
   {
      const off_t off = static_cast<off_t>(i) * strideBytes + blockSize;
      ASSERT_EQ(::pread(rfd, readback2.data(), blockSize * 2, off),
                static_cast<ssize_t>(blockSize * 2));
      for (size_t j = 0; j < blockSize * 2; ++j)
         ASSERT_EQ(readback2[j], static_cast<char>(0xB0 + j))
            << "worker B block " << i << " byte " << j << " clobbered";
   }

   ::close(rfd);
   ::unlink(ds.path.c_str());
}
