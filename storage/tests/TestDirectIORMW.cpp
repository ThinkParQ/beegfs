#include <net/msghelpers/MsgHelperIO.h>

#include <gtest/gtest.h>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <filesystem>
#include <string>
#include <vector>

namespace
{
   constexpr size_t kBlockSize = 4096;

   std::string makeTempFile()
   {
      const char* tmpdir = ::getenv("TMPDIR");
      if (!tmpdir || !*tmpdir)
        tmpdir = "/tmp";
      char tmpl[256]; 
      ::snprintf(tmpl, sizeof(tmpl), "%s/beegfs-rmw-test.XXXXXX", tmpdir);

      int fd = ::mkstemp(tmpl);
      if (fd < 0)
         return {};
      ::close(fd);
      return tmpl;
   }

   /// Returns fd opened RDWR, or -1 on failure. The tests intentionally do
   /// NOT request O_DIRECT — the RMW logic is independent of the kernel's
   /// alignment enforcement and the helpers must give the same result on a
   /// regular fd. O_DIRECT correctness is the job of integration tests.
   int openRDWR(const std::string& path)
   {
      return ::open(path.c_str(), O_RDWR);
   }

   /// Pre-fill a file with deterministic bytes so we can detect when the RMW
   /// preserves existing block content vs. clobbering it with zeros.
   void writeFilePattern(int fd, off_t offset, size_t len, uint8_t seed)
   {
      std::vector<char> buf(len);
      for (size_t i = 0; i < len; ++i)
         buf[i] = static_cast<char>(seed + i);
      ASSERT_EQ(::pwrite(fd, buf.data(), len, offset), static_cast<ssize_t>(len));
   }

   off_t fileSize(int fd)
   {
      struct stat st;
      if (::fstat(fd, &st) != 0)
         return -1;
      return st.st_size;
   }

   /// Build a client-side buffer with a deterministic pattern (mirror of
   /// writeFilePattern) so the writeDirectRMW composition tests can verify
   /// that each region wrote the correct slice of the client buffer.
   std::vector<char> makeClientPattern(size_t size, uint8_t seed)
   {
      std::vector<char> buf(size);
      for (size_t i = 0; i < size; ++i)
         buf[i] = static_cast<char>(seed + i);
      return buf;
   }

   /// Open a fresh temp file with O_DIRECT. Returns fd on success, -1 if
   /// the underlying filesystem does not support O_DIRECT (typical for
   /// tmpfs). Sets pathOut to the temp path so the caller can unlink and
   /// re-open for content verification via a non-O_DIRECT fd. Honors
   /// TMPDIR so CI can redirect to a disk-backed filesystem when /tmp is
   /// tmpfs.
   int openDirectIfSupported(std::string& pathOut)
   {
      const char* tmpdir = ::getenv("TMPDIR");
      if (!tmpdir || !*tmpdir)
         tmpdir = "/tmp";

      char tmpl[256];
      ::snprintf(tmpl, sizeof(tmpl), "%s/beegfs-rmw-odirect.XXXXXX", tmpdir);

      const int seedFd = ::mkstemp(tmpl);
      if (seedFd < 0)
         return -1;
      ::close(seedFd);

      pathOut = tmpl;
      const int fd = ::open(pathOut.c_str(), O_RDWR | O_DIRECT);
      if (fd < 0)
      {
         ::unlink(pathOut.c_str());
         pathOut.clear();
      }
      return fd;
   }

   /// O_DIRECT alignment of the directory holding `path`, detected like a storage target does.
   /// Returns 0 if unknown or unsupported by the RMW helpers.
   size_t queryDirectIOAlignment(const std::string& path)
   {
      const std::filesystem::path dir = std::filesystem::path(path).parent_path();
      const int dirFD = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY);
      if (dirFD < 0)
         return 0;
      const size_t align = MsgHelperIO::detectDirectIOAlignment(dirFD, dir);
      ::close(dirFD);
      return MsgHelperIO::isSupportedDIOAlign(align) ? align : 0;
   }

   /// RAII wrapper for a page-aligned buffer, matching the alignment the
   /// production Worker uses when allocating message buffers
   /// (Worker.cpp:135, posix_memalign(_SC_PAGESIZE, ...)). O_DIRECT
   /// requires the buffer address to be a multiple of the device logical
   /// block size;
   class AlignedBuffer
   {
   public:
      explicit AlignedBuffer(size_t bytes) : size_(bytes)
      {
         if (::posix_memalign(reinterpret_cast<void**>(&ptr_),
                              ::sysconf(_SC_PAGESIZE), bytes) != 0)
            ptr_ = nullptr;
      }
      ~AlignedBuffer() { ::free(ptr_); }
      AlignedBuffer(const AlignedBuffer&) = delete;
      AlignedBuffer& operator=(const AlignedBuffer&) = delete;

      char* data() { return ptr_; }
      size_t size() const { return size_; }

      void fillPattern(uint8_t seed)
      {
         for (size_t i = 0; i < size_; ++i)
            ptr_[i] = static_cast<char>(seed + i);
      }

   private:
      char* ptr_ = nullptr;
      size_t size_;
   };

   /// RAII helper that shrinks RLIMIT_FSIZE for the current process so that
   /// pwrite calls extending a file past `bytes` return -1 EFBIG (or a
   /// truncated positive count when the write straddles the limit). SIGXFSZ
   /// is ignored so the failing pwrite returns to userspace instead of
   /// killing the test process. Original limit and signal disposition are
   /// restored in the destructor.
   class FileSizeLimit
   {
   public:
      explicit FileSizeLimit(rlim_t bytes)
      {
         ::getrlimit(RLIMIT_FSIZE, &origLimit);
         struct rlimit newLimit = origLimit;
         newLimit.rlim_cur = bytes;
         ::setrlimit(RLIMIT_FSIZE, &newLimit);

         struct sigaction newAction{};
         newAction.sa_handler = SIG_IGN;
         sigemptyset(&newAction.sa_mask);
         ::sigaction(SIGXFSZ, &newAction, &origAction);
      }

      ~FileSizeLimit()
      {
         ::setrlimit(RLIMIT_FSIZE, &origLimit);
         ::sigaction(SIGXFSZ, &origAction, nullptr);
      }

      FileSizeLimit(const FileSizeLimit&) = delete;
      FileSizeLimit& operator=(const FileSizeLimit&) = delete;

   private:
      struct rlimit origLimit;
      struct sigaction origAction;
   };
}


// ============================================================================
// writeDirectRMW composition tests — exercise the HEAD / MIDDLE / TAIL region
// dispatch in the top-level orchestrator. Every test asserts:
//   * the return value equals the original client `count` (not the inflated
//     block-aligned byte count — see MsgHelperIO.cpp doc comment)
//   * pre-existing bytes outside the client range are preserved
//   * the client pattern lands at the requested file offsets
// ============================================================================

// MIDDLE only: aligned offset and count that is an exact block multiple —
// no HEAD (headOff=0), no TAIL (count reduces to 0 after fullBytes loop).
// The interior loop must write straight from the client buffer with no RMW.
TEST(DirectIORMWTest, writeDirectRMWMiddleOnly)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   writeFilePattern(fd, 0, 3 * kBlockSize, /*seed=*/0x20);
   const std::vector<char> client = makeClientPattern(kBlockSize, /*seed=*/0xA1);

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMW(fd,
      const_cast<char*>(client.data()), client.size(), /*offset=*/kBlockSize,
      kBlockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(client.size()));
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(3 * kBlockSize));

   std::vector<char> readBack(3 * kBlockSize);
   ASSERT_EQ(::pread(fd, readBack.data(), 3 * kBlockSize, 0),
             static_cast<ssize_t>(3 * kBlockSize));
   for (size_t i = 0; i < kBlockSize; ++i)
      EXPECT_EQ(readBack[i], static_cast<char>(0x20 + i)) << "block 0 byte " << i;
   for (size_t i = 0; i < kBlockSize; ++i)
      EXPECT_EQ(readBack[kBlockSize + i], client[i]) << "middle byte " << i;
   for (size_t i = 0; i < kBlockSize; ++i)
      EXPECT_EQ(readBack[2 * kBlockSize + i], static_cast<char>(0x20 + 2 * kBlockSize + i))
         << "block 2 byte " << i;

   ::close(fd);
   ::unlink(path.c_str());
}

// TAIL only: aligned offset, sub-block count. HEAD is skipped (headOff=0),
// MIDDLE contributes zero blocks, TAIL runs. Pre-existing block content
// beyond `count` must be preserved.
TEST(DirectIORMWTest, writeDirectRMWTailOnly)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   writeFilePattern(fd, 0, kBlockSize, /*seed=*/0x30);
   const std::vector<char> client = makeClientPattern(200, /*seed=*/0xA2);

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMW(fd,
      const_cast<char*>(client.data()), client.size(), /*offset=*/0,
      kBlockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(client.size()));
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(kBlockSize));

   std::vector<char> readBack(kBlockSize);
   ASSERT_EQ(::pread(fd, readBack.data(), kBlockSize, 0), static_cast<ssize_t>(kBlockSize));
   for (size_t i = 0; i < 200; ++i)
      EXPECT_EQ(readBack[i], client[i]) << "byte " << i << " not patched";
   for (size_t i = 200; i < kBlockSize; ++i)
      EXPECT_EQ(readBack[i], static_cast<char>(0x30 + i)) << "byte " << i << " clobbered";

   ::close(fd);
   ::unlink(path.c_str());
}


// MIDDLE + TAIL: aligned offset, sub-block remainder. HEAD is skipped.
// Verifies MIDDLE advances buf/offset before TAIL RMW.
TEST(DirectIORMWTest, writeDirectRMWMiddlePlusTail)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   writeFilePattern(fd, 0, 2 * kBlockSize, /*seed=*/0x50);

   const size_t count = kBlockSize + 100;
   const std::vector<char> client = makeClientPattern(count, /*seed=*/0xA4);

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMW(fd,
      const_cast<char*>(client.data()), count, /*offset=*/0,
      kBlockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(count));
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(2 * kBlockSize));

   std::vector<char> readBack(2 * kBlockSize);
   ASSERT_EQ(::pread(fd, readBack.data(), 2 * kBlockSize, 0),
             static_cast<ssize_t>(2 * kBlockSize));
   for (size_t i = 0; i < count; ++i)
      EXPECT_EQ(readBack[i], client[i]) << "client byte " << i;
   for (size_t i = count; i < 2 * kBlockSize; ++i)
      EXPECT_EQ(readBack[i], static_cast<char>(0x50 + i)) << "preserved byte " << i;

   ::close(fd);
   ::unlink(path.c_str());
}

// ============================================================================
// writeDirectRMW error-path tests — return-value contract on failure.
// ============================================================================

// TAIL block crossing EOF: /dev/null preads 0 bytes, so the RMW must refuse with EINVAL instead
// of writing a zero-padded block (writeDirect writes such a TAIL buffered).
TEST(DirectIORMWTest, writeDirectRMWTailBlockCrossingEOFIsRejected)
{
   const int fd = ::open("/dev/null", O_RDWR);
   ASSERT_GE(fd, 0);

   const size_t count = 50;
   const std::vector<char> client = makeClientPattern(count, /*seed=*/0xC2);

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMW(fd,
      const_cast<char*>(client.data()), count, /*offset=*/0,
      kBlockSize, err);

   EXPECT_EQ(res, -1);
   EXPECT_EQ(err, EINVAL);

   ::close(fd);
}

// ============================================================================
// O_DIRECT integration tests — verify that writeDirectRMW's issued pwrites
// satisfy the kernel's O_DIRECT alignment invariants (offset, count, and
// buffer address all multiples of the device logical block size). These
// tests exercise the actual failure mode the RMW feature exists to
// prevent: a client-side unaligned request must translate into a
// sequence of correctly-aligned direct-IO writes with no data loss and
// no clobbering.
//
// Skipped when the scratch filesystem does not support O_DIRECT
// (e.g. tmpfs). Set TMPDIR to a disk-backed filesystem (ext4, xfs, ...)
// to enable these tests in CI.
//
// Verification uses a fresh non-O_DIRECT read-only fd — reading back
// through the same O_DIRECT fd would need aligned buffers/counts too
// and would obscure the check.
// ============================================================================

// Aligned baseline: pure MIDDLE, no HEAD or TAIL. Sanity check that this
// build's O_DIRECT + detected DIO alignment + aligned buffer combination
// actually goes through the kernel cleanly. If this fails, all other
// O_DIRECT tests below will fail spuriously — this one isolates that.
TEST(DirectIORMWTest, oDirectAlignedBaseline)
{
   std::string path;
   const int fd = openDirectIfSupported(path);
   if (fd < 0)
      GTEST_SKIP() << "O_DIRECT not supported on scratch filesystem (set TMPDIR to a disk-backed FS)";

   const size_t blockSize = queryDirectIOAlignment(path);
   if (!blockSize)
   {
      ::close(fd);
      ::unlink(path.c_str());
      GTEST_SKIP() << "O_DIRECT alignment of scratch filesystem unknown or unsupported";
   }

   AlignedBuffer client(2 * blockSize);
   ASSERT_NE(client.data(), nullptr);
   client.fillPattern(/*seed=*/0xD0);

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMW(fd, client.data(),
      client.size(), /*offset=*/0, blockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(client.size()));
   EXPECT_EQ(err, 0);

   ::close(fd);
   const int verifyFd = ::open(path.c_str(), O_RDONLY);
   ASSERT_GE(verifyFd, 0);
   std::vector<char> readBack(2 * blockSize);
   ASSERT_EQ(::pread(verifyFd, readBack.data(), 2 * blockSize, 0),
             static_cast<ssize_t>(2 * blockSize));
   for (size_t i = 0; i < readBack.size(); ++i)
      EXPECT_EQ(readBack[i], static_cast<char>(0xD0 + i)) << "byte " << i;

   ::close(verifyFd);
   ::unlink(path.c_str());
}

// TAIL only on an empty file, aligned offset: the TAIL block crosses EOF, so writeDirect writes
// it buffered and the file ends at count.
TEST(DirectIORMWTest, oDirectTailOnly)
{
   std::string path;
   const int fd = openDirectIfSupported(path);
   if (fd < 0)
      GTEST_SKIP() << "O_DIRECT not supported on scratch filesystem";

   const size_t blockSize = queryDirectIOAlignment(path);
   if (!blockSize)
   {
      ::close(fd);
      ::unlink(path.c_str());
      GTEST_SKIP() << "O_DIRECT alignment of scratch filesystem unknown or unsupported";
   }

   const size_t count = 200;
   AlignedBuffer client(count);
   ASSERT_NE(client.data(), nullptr);
   client.fillPattern(/*seed=*/0xD2);

   FdModeSwitch modeSwitch;
   modeSwitch.setInitialMode(true);
   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirect(modeSwitch, fd, client.data(),
      count, /*offset=*/0, blockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(count));
   EXPECT_EQ(err, 0);
   EXPECT_EQ(fileSize(fd), count) << "Resulting file size must be count";

   ::close(fd);
   const int verifyFd = ::open(path.c_str(), O_RDONLY);
   ASSERT_GE(verifyFd, 0);
   std::vector<char> readBack(count);
   ASSERT_EQ(::pread(verifyFd, readBack.data(), count, 0), static_cast<ssize_t>(count));
   for (size_t i = 0; i < count; ++i)
      EXPECT_EQ(readBack[i], static_cast<char>(0xD2 + i)) << "byte " << i;

   ::close(verifyFd);
   ::unlink(path.c_str());
}

// MIDDLE + TAIL on an empty file, aligned start: MIDDLE goes O_DIRECT straight from the client
// buffer, the TAIL block crosses EOF and is written buffered.
TEST(DirectIORMWTest, oDirectMiddlePlusTail)
{
   std::string path;
   const int fd = openDirectIfSupported(path);
   if (fd < 0)
      GTEST_SKIP() << "O_DIRECT not supported on scratch filesystem";

   const size_t blockSize = queryDirectIOAlignment(path);
   if (!blockSize)
   {
      ::close(fd);
      ::unlink(path.c_str());
      GTEST_SKIP() << "O_DIRECT alignment of scratch filesystem unknown or unsupported";
   }

   const size_t count = blockSize + 100;
   AlignedBuffer client(count);
   ASSERT_NE(client.data(), nullptr);
   client.fillPattern(/*seed=*/0xD3);

   FdModeSwitch modeSwitch;
   modeSwitch.setInitialMode(true);
   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirect(modeSwitch, fd, client.data(),
      count, /*offset=*/0, blockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(count));
   EXPECT_EQ(err, 0);
   EXPECT_EQ(fileSize(fd), count) << "Resulting file size must be count";

   ::close(fd);
   const int verifyFd = ::open(path.c_str(), O_RDONLY);
   ASSERT_GE(verifyFd, 0);
   std::vector<char> readBack(count);
   ASSERT_EQ(::pread(verifyFd, readBack.data(), count, 0), static_cast<ssize_t>(count));
   for (size_t i = 0; i < count; ++i)
      EXPECT_EQ(readBack[i], static_cast<char>(0xD3 + i)) << "byte " << i;

   ::close(verifyFd);
   ::unlink(path.c_str());
}


// ============================================================================
// writeAllSync tests
// ============================================================================

// Zero-length write must succeed as a no-op, like a plain pwrite(fd, buf, 0, off).
// Buddy resync (ChunkFileResyncer) sends count=0 ResyncLocalFileMsgs for empty
// chunks and at EOF of chunks sized to a multiple of SYNC_BLOCK_SIZE; treating
// pwrite's 0 return as EIO there marked the secondary target BAD.
TEST(DirectIORMWTest, writeAllSyncZeroCountIsNoop)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   writeFilePattern(fd, 0, kBlockSize, /*seed=*/0x30);

   const char dummy = 0;
   int err = 0x7EADBEEF; // sentinel: outErrno must stay untouched on success

   // inside the file
   EXPECT_EQ(MsgHelperIO::writeAllSync(fd, &dummy, 0, /*offset=*/0, err), 0);
   // at EOF (resync's final message for a block-multiple chunk)
   EXPECT_EQ(MsgHelperIO::writeAllSync(fd, &dummy, 0, /*offset=*/kBlockSize, err), 0);
   // beyond EOF: must not extend the file
   EXPECT_EQ(MsgHelperIO::writeAllSync(fd, &dummy, 0, /*offset=*/4 * kBlockSize, err), 0);

   EXPECT_EQ(err, 0x7EADBEEF);
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(kBlockSize));

   std::vector<char> readBack(kBlockSize);
   ASSERT_EQ(::pread(fd, readBack.data(), kBlockSize, 0), static_cast<ssize_t>(kBlockSize));
   for (size_t i = 0; i < kBlockSize; ++i)
      EXPECT_EQ(readBack[i], static_cast<char>(0x30 + i)) << "byte " << i;

   ::close(fd);
   ::unlink(path.c_str());
}

// Empty chunk file, count=0 at offset 0 — the first and only resync message
// for an empty chunk.
TEST(DirectIORMWTest, writeAllSyncZeroCountOnEmptyFile)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   const char dummy = 0;
   int err = 0;
   EXPECT_EQ(MsgHelperIO::writeAllSync(fd, &dummy, 0, /*offset=*/0, err), 0);
   EXPECT_EQ(err, 0);
   EXPECT_EQ(fileSize(fd), 0);

   ::close(fd);
   ::unlink(path.c_str());
}

// ============================================================================
// Block size validation
// ============================================================================

TEST(DirectIORMWTest, isSupportedDIOAlign)
{
   EXPECT_TRUE(MsgHelperIO::isSupportedDIOAlign(512));
   EXPECT_TRUE(MsgHelperIO::isSupportedDIOAlign(1024));
   EXPECT_TRUE(MsgHelperIO::isSupportedDIOAlign(4096));

   EXPECT_FALSE(MsgHelperIO::isSupportedDIOAlign(0));
   EXPECT_FALSE(MsgHelperIO::isSupportedDIOAlign(256));
   EXPECT_FALSE(MsgHelperIO::isSupportedDIOAlign(3072));
   EXPECT_FALSE(MsgHelperIO::isSupportedDIOAlign(8192));
   EXPECT_FALSE(MsgHelperIO::isSupportedDIOAlign(128 << 10)); // ZFS default recordsize
   EXPECT_FALSE(MsgHelperIO::isSupportedDIOAlign(16 << 20));  // ZFS large blocks
}

// A block size above the scratch buffer (e.g. a ZFS recordsize) used to size a stack VLA and
// overflow the worker stack. It must now fail with EINVAL before touching the file.
TEST(DirectIORMWTest, unsupportedBlockSizeIsRejected)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   writeFilePattern(fd, 0, kBlockSize, /*seed=*/0x40);

   auto client = makeClientPattern(100, /*seed=*/0x90);
   std::vector<char> shiftBuf(2 * kBlockSize);

   for (const size_t blockSize : {size_t(0), size_t(8192), size_t(16 << 20)})
   {
      int err = 0;
      EXPECT_EQ(MsgHelperIO::writeDirectRMW(fd, client.data(), client.size(), /*offset=*/0,
            blockSize, err), -1) << "blockSize " << blockSize;
      EXPECT_EQ(err, EINVAL) << "blockSize " << blockSize;

      err = 0;
      EXPECT_EQ(MsgHelperIO::writeDirectRMWShifted(fd, shiftBuf.data(), client.size(),
            /*offset=*/7, blockSize, err), -1) << "blockSize " << blockSize;
      EXPECT_EQ(err, EINVAL) << "blockSize " << blockSize;
   }

   EXPECT_EQ(fileSize(fd), static_cast<off_t>(kBlockSize));

   std::vector<char> readBack(kBlockSize);
   ASSERT_EQ(::pread(fd, readBack.data(), kBlockSize, 0), static_cast<ssize_t>(kBlockSize));
   for (size_t i = 0; i < kBlockSize; ++i)
      EXPECT_EQ(readBack[i], static_cast<char>(0x40 + i)) << "byte " << i;

   ::close(fd);
   ::unlink(path.c_str());
}
