// Tests for writeDirectRMWShifted — the misaligned-direct helper that stages
// client bytes through a caller-provided block-aligned buffer and merges the
// HEAD-block RMW with any aligned MIDDLE blocks into a single pwrite.
//
// Precondition the function assumes:
//   buf is block-aligned;
//   buf[headOff..headOff+count) contains the client data;
//   buf[0..headOff) is caller-owned scratch (patched in by the function).
//
// Like TestDirectIORMW.cpp, these tests do NOT request O_DIRECT on the fd —
// the orchestration logic (pread/overlay/pwrite + return value
// semantics) is independent of the kernel's O_DIRECT enforcement. Integration
// tests cover alignment on real backends.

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

#include <memory>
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
      ::snprintf(tmpl, sizeof(tmpl), "%s/beegfs-rmw-shifted-test.XXXXXX", tmpdir);

      const int fd = ::mkstemp(tmpl);
      if (fd < 0)
         return {};
      ::close(fd);
      return tmpl;
   }

   int openRDWR(const std::string& path)
   {
      return ::open(path.c_str(), O_RDWR);
   }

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

   /// Block-aligned RAII buffer sized to headOff + count, with the client bytes
   /// (clientSeed-based pattern) placed at buf[headOff..headOff+count). buf[0..headOff)
   /// is uninitialised scratch — writeDirectRMWShifted overwrites it with the pread'd
   /// HEAD block prefix, so test code must not rely on its contents.
   struct ShiftedBuf
   {
      size_t len;
      std::unique_ptr<void, decltype(&std::free)> raw{nullptr, &std::free};
      char* data = nullptr;

      ShiftedBuf(size_t headOff, size_t count, uint8_t clientSeed)
      {
         len = headOff + count;
         // Pad to block multiple so posix_memalign always succeeds (size must be
         // a multiple of alignment in older glibcs).
         const size_t allocLen = ((len + kBlockSize - 1) / kBlockSize) * kBlockSize;
         void* p = nullptr;
         if (::posix_memalign(&p, kBlockSize, allocLen) != 0)
            std::abort();
         raw.reset(p);
         data = static_cast<char*>(p);
         for (size_t i = 0; i < count; ++i)
            data[headOff + i] = static_cast<char>(clientSeed + i);
      }
   };

   /// RLIMIT_FSIZE guard — identical pattern to TestDirectIORMW.cpp's FileSizeLimit.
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

   /// Assert that bytes [readStart, readStart+readLen) of fd match:
   ///   fileSeed+i for i outside [writeOff, writeOff+clientBytes),
   ///   clientSeed+(i-writeOff) for i inside.
   void expectFileWindow(int fd, off_t readStart, size_t readLen,
      uint8_t fileSeed, off_t writeOff, size_t clientBytes, uint8_t clientSeed)
   {
      std::vector<char> readBack(readLen);
      ASSERT_EQ(::pread(fd, readBack.data(), readLen, readStart),
         static_cast<ssize_t>(readLen));

      for (size_t i = 0; i < readLen; ++i)
      {
         const off_t absOff = readStart + static_cast<off_t>(i);
         if (absOff >= writeOff && absOff < writeOff + static_cast<off_t>(clientBytes))
         {
            const size_t j = static_cast<size_t>(absOff - writeOff);
            EXPECT_EQ(readBack[i], static_cast<char>(clientSeed + j))
               << "client byte " << j << " at file offset " << absOff;
         }
         else
         {
            EXPECT_EQ(readBack[i], static_cast<char>(fileSeed + absOff))
               << "pre-existing byte at file offset " << absOff;
         }
      }
   }
}

// ============================================================================
// Happy paths — covering the three branches:
//   mergeLen > 0, tailBytes > 0  (HEAD + merged middle + TAIL)
//   mergeLen > 0, tailBytes == 0 (HEAD + merged middle, exact block end)
//   mergeLen == 0                (HEAD-only, degenerate single-block RMW)
// ============================================================================

// The reproducer shape: offset=100, count spans HEAD, 3 MIDDLE blocks, and
// 100 TAIL bytes. All 16284 client bytes must land; pre-existing bytes outside
// the write window stay intact; file end sits at offset + count.
TEST(DirectRMWShiftedTest, headMergedMiddleAndTail)
{
   const std::string path = makeTempFile();
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   constexpr uint8_t fileSeed   = 0xA0;
   constexpr uint8_t clientSeed = 0x51;
   constexpr off_t  writeOff    = 100;
   constexpr size_t count       = 16284; // = HEAD(3996) + 3*blockSize + TAIL(100)

   writeFilePattern(fd, 0, 4 * kBlockSize, fileSeed);
   ShiftedBuf buf(writeOff, count, clientSeed);

   int errCode = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWShifted(fd, buf.data, count,
      writeOff, kBlockSize, errCode);

   EXPECT_EQ(res, static_cast<ssize_t>(count));
   EXPECT_EQ(errCode, 0);
   EXPECT_EQ(fileSize(fd), writeOff + static_cast<off_t>(count));

   expectFileWindow(fd, /*readStart=*/0, /*readLen=*/writeOff + count,
      fileSeed, writeOff, count, clientSeed);

   ::close(fd);
   ::unlink(path.c_str());
}

// HEAD + merged middle, no TAIL: headOff + count lands exactly on a block
// boundary. Only the merged pwrite runs; the TAIL branch is skipped. File end
// = offset + count, matched by the merged pwrite.
TEST(DirectRMWShiftedTest, headMergedMiddleNoTail)
{
   const std::string path = makeTempFile();
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   constexpr uint8_t fileSeed   = 0xB0;
   constexpr uint8_t clientSeed = 0x61;
   constexpr off_t  writeOff    = 100;
   // HEAD(3996) + 2*blockSize so totalBytes = 12288 = 3*blockSize, tailBytes = 0.
   constexpr size_t count       = kBlockSize - 100 + 2 * kBlockSize;

   writeFilePattern(fd, 0, 3 * kBlockSize, fileSeed);
   ShiftedBuf buf(writeOff, count, clientSeed);

   int errCode = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWShifted(fd, buf.data, count,
      writeOff, kBlockSize, errCode);

   EXPECT_EQ(res, static_cast<ssize_t>(count));
   EXPECT_EQ(errCode, 0);
   EXPECT_EQ(fileSize(fd), writeOff + static_cast<off_t>(count));

   expectFileWindow(fd, 0, writeOff + count, fileSeed, writeOff, count, clientSeed);

   ::close(fd);
   ::unlink(path.c_str());
}

// HEAD-only (mergeLen == 0): count + headOff < blockSize. Degenerates to a
// single-block RMW. Client bytes overlay at [headOff, headOff+count) within
// block 0; pre-existing bytes elsewhere in the block stay intact.
TEST(DirectRMWShiftedTest, headOnlyFitsInFirstBlock)
{
   const std::string path = makeTempFile();
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   constexpr uint8_t fileSeed   = 0xC0;
   constexpr uint8_t clientSeed = 0x71;
   constexpr off_t  writeOff    = 100;
   constexpr size_t count       = 200; // 100 + 200 < 4096

   writeFilePattern(fd, 0, kBlockSize, fileSeed);
   ShiftedBuf buf(writeOff, count, clientSeed);

   int errCode = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWShifted(fd, buf.data, count,
      writeOff, kBlockSize, errCode);

   EXPECT_EQ(res, static_cast<ssize_t>(count));
   EXPECT_EQ(errCode, 0);
   // Pre-existing file was full blockSize; HEAD-only write didn't extend it.
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(kBlockSize));

   expectFileWindow(fd, 0, kBlockSize, fileSeed, writeOff, count, clientSeed);

   ::close(fd);
   ::unlink(path.c_str());
}

// HEAD-only on an empty file: the TAIL block crosses EOF, so the RMW must refuse with EINVAL
// instead of writing a zero-padded block (writeDirect writes such a TAIL buffered).
TEST(DirectRMWShiftedTest, tailBlockCrossingEOFIsRejected)
{
   const std::string path = makeTempFile();
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   constexpr off_t  writeOff    = 100;
   constexpr size_t count       = 200;

   ShiftedBuf buf(writeOff, count, /*clientSeed=*/0x81);

   int errCode = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWShifted(fd, buf.data, count,
      writeOff, kBlockSize, errCode);

   EXPECT_EQ(res, -1);
   EXPECT_EQ(errCode, EINVAL);
   EXPECT_EQ(fileSize(fd), 0);

   ::close(fd);
   ::unlink(path.c_str());
}

// HEAD + merged middle on an empty file, ending on a block boundary: the merged pwrite alone
// extends the file to offset + count.
TEST(DirectRMWShiftedTest, headMergedMiddleTailGrowsEmptyFile)
{
   const std::string path = makeTempFile();
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   constexpr uint8_t clientSeed = 0x91;
   constexpr off_t  writeOff    = 100;
   constexpr size_t count       = 16284;

   ShiftedBuf buf(writeOff, count, clientSeed);

   int errCode = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWShifted(fd, buf.data, count,
      writeOff, kBlockSize, errCode);

   EXPECT_EQ(res, static_cast<ssize_t>(count));
   EXPECT_EQ(errCode, 0);
   EXPECT_EQ(fileSize(fd), writeOff + static_cast<off_t>(count));

   ::close(fd);
   ::unlink(path.c_str());
}

// ============================================================================
// Partial progress — short pwrite via RLIMIT_FSIZE. The merged pwrite accepts
// some blocks before EFBIG; writeAllSync's loop surfaces the terminal errno;
// writeDirectRMWShifted credits only the client bytes actually written and
// propagates the partial return without running TAIL.
// ============================================================================

TEST(DirectRMWShiftedTest, mergedPwriteShortCreditsOnlyLandedClientBytes)
{
   const std::string path = makeTempFile();
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   constexpr off_t  writeOff    = 100;
   // Merged region will be 3*blockSize; TAIL would be 100 bytes if we reached it.
   constexpr size_t count       = 16284;

   ShiftedBuf buf(writeOff, count, /*clientSeed=*/0xA2);

   int errCode = 0;
   ssize_t res;
   {
      // Allow 2 blocks of merged pwrite to succeed before EFBIG.
      FileSizeLimit limit(2 * kBlockSize);
      res = MsgHelperIO::writeDirectRMWShifted(fd, buf.data, count,
         writeOff, kBlockSize, errCode);
   }

   // Merged pwrite wrote exactly 2*blockSize bytes. First `headOff` of those
   // was HEAD-block scratch; the rest is client bytes.
   const ssize_t expected = 2 * kBlockSize - writeOff;
   EXPECT_EQ(res, expected);
   EXPECT_EQ(errCode, EFBIG);
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(2 * kBlockSize));

   ::close(fd);
   ::unlink(path.c_str());
}

// ============================================================================
// TAIL failure after merged pwrite succeeded — the client gets back a
// positive short count covering HEAD + merged middle. outErrno is set to
// whatever stopped the TAIL (EFBIG here).
// ============================================================================

TEST(DirectRMWShiftedTest, tailPwriteFailureCreditsHeadAndMergedMiddle)
{
   const std::string path = makeTempFile();
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   constexpr off_t  writeOff = 100;
   // HEAD(3996) + 1 middle block + TAIL(200) = 8292. mergeLen = 2*blockSize = 8192.
   // Allow mergeLen to succeed; TAIL must fail.
   constexpr size_t count = kBlockSize - writeOff + kBlockSize + 200;

   // TAIL block must lie within EOF so the RMW reaches its pwrite.
   writeFilePattern(fd, 0, 3 * kBlockSize, /*seed=*/0xC0);
   ShiftedBuf buf(writeOff, count, /*clientSeed=*/0xC2);

   int errCode = 0;
   ssize_t res;
   {
      FileSizeLimit limit(2 * kBlockSize); // merged (2 blocks) fits; TAIL at offset 8192 does not.
      res = MsgHelperIO::writeDirectRMWShifted(fd, buf.data, count,
         writeOff, kBlockSize, errCode);
   }

   // Expected: merged pwrite wrote blockSize + blockSize = 2*blockSize bytes.
   // Client bytes credited = 2*blockSize - headOff = 8092. TAIL failed → no TAIL credit.
   const ssize_t expected = 2 * kBlockSize - writeOff;
   EXPECT_EQ(res, expected);
   EXPECT_EQ(errCode, EFBIG);

   ::close(fd);
   ::unlink(path.c_str());
}

// ============================================================================
// pread failures — HEAD or TAIL block pread fails. HEAD failure returns -1
// before anything is written; TAIL failure returns the clientWritten from the
// merged pwrite.
// ============================================================================

// HEAD pread fails (e.g. closed fd for read, EBADF): no bytes written, return -1.
TEST(DirectRMWShiftedTest, headPreadFailureReturnsMinusOne)
{
   const std::string path = makeTempFile();
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   // Open a WRITE-ONLY fd so pread fails EBADF.
   const int woFd = ::open(path.c_str(), O_WRONLY);
   ASSERT_GE(woFd, 0);

   constexpr off_t  writeOff = 100;
   constexpr size_t count    = 16284;

   writeFilePattern(fd, 0, 4 * kBlockSize, /*fileSeed=*/0xD0);
   ShiftedBuf buf(writeOff, count, /*clientSeed=*/0xD2);

   int errCode = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWShifted(woFd, buf.data, count,
      writeOff, kBlockSize, errCode);

   EXPECT_EQ(res, -1);
   EXPECT_EQ(errCode, EBADF);

   ::close(woFd);
   ::close(fd);
   ::unlink(path.c_str());
}

// ============================================================================
// Precondition — buf[0..headOff) IS overwritten by the function. Callers
// must not treat those bytes as live.
// ============================================================================

TEST(DirectRMWShiftedTest, prefixOfBufIsOverwrittenWithPreExistingBytes)
{
   const std::string path = makeTempFile();
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   constexpr uint8_t fileSeed   = 0xE0;
   constexpr uint8_t clientSeed = 0xE2;
   constexpr off_t  writeOff    = 100;
   // count large enough to force mergeLen > 0 (the sub-block degenerate case
   // never issues the merged pwrite and so never patches buf's prefix).
   constexpr size_t count       = 2 * kBlockSize;

   writeFilePattern(fd, 0, 3 * kBlockSize, fileSeed);
   ShiftedBuf buf(writeOff, count, clientSeed);
   // Fill the "scratch" prefix with garbage so we can detect that it was replaced.
   for (size_t i = 0; i < writeOff; ++i)
      buf.data[i] = static_cast<char>(0xFF);

   int errCode = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWShifted(fd, buf.data, count,
      writeOff, kBlockSize, errCode);
   EXPECT_EQ(res, static_cast<ssize_t>(count));

   // After the call, buf[0..writeOff) must match the pre-existing file bytes
   // the function pread'd. Not 0xFF.
   for (size_t i = 0; i < writeOff; ++i)
      EXPECT_EQ(buf.data[i], static_cast<char>(fileSeed + i))
         << "buf prefix byte " << i << " not patched from pread";

   ::close(fd);
   ::unlink(path.c_str());
}

// ============================================================================
// Zero-length writes must not touch the file, neither past EOF nor inside it.
// ============================================================================

TEST(DirectRMWShiftedTest, zeroLengthPastEofDoesNotExtend)
{
   const std::string path = makeTempFile();
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   writeFilePattern(fd, 0, 100, /*fileSeed=*/0xF0);
   ShiftedBuf buf(/*headOff=*/5000 % kBlockSize, /*count=*/0, /*clientSeed=*/0);

   int errCode = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWShifted(fd, buf.data, 0,
      /*offset=*/5000, kBlockSize, errCode);

   EXPECT_EQ(res, 0);
   EXPECT_EQ(errCode, 0);
   EXPECT_EQ(fileSize(fd), 100);

   ::close(fd);
   ::unlink(path.c_str());
}

TEST(DirectRMWShiftedTest, zeroLengthInsideFileChangesNothing)
{
   const std::string path = makeTempFile();
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   constexpr uint8_t fileSeed = 0xF1;
   writeFilePattern(fd, 0, 2 * kBlockSize, fileSeed);
   ShiftedBuf buf(/*headOff=*/100, /*count=*/0, /*clientSeed=*/0);

   int errCode = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWShifted(fd, buf.data, 0,
      /*offset=*/100, kBlockSize, errCode);

   EXPECT_EQ(res, 0);
   EXPECT_EQ(errCode, 0);
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(2 * kBlockSize));
   expectFileWindow(fd, 0, 2 * kBlockSize, fileSeed, /*writeOff=*/100, /*clientBytes=*/0,
      /*clientSeed=*/0);

   ::close(fd);
   ::unlink(path.c_str());
}
