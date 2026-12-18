// Multi-segment iovec parallel of TestDirectIORMW.cpp.
//
// TestDirectIORMW.cpp exercises writeDirectRMW(fd, buf, count, offset, blockSize),
// which since the writeDirectRMWv refactor is a thin wrapper that dispatches
// through a single-entry iovec. This file exercises writeDirectRMWv directly
// with multi-segment iovecs — the shape produced by the zero-copy borrow path,
// where each segment points into a distinct RDMA-registered receive buffer and
// segment boundaries can fall anywhere in the write.
//
// The invariants checked here — final file contents equal to the logical byte
// stream at the requested offsets, surrounding bytes preserved, return value
// equal to the client `count` — are identical to the contiguous case. Only the
// input shape changes, so a divergence between these tests and the contiguous
// suite localises to the iovec-cursor plumbing (iovCopyOut, the middle[] slice
// construction, or pwritevAll's short-write advance).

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
#include <sys/uio.h>
#include <unistd.h>

#include <initializer_list>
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

      const int fd = ::mkstemp(tmpl);
      if (fd < 0)
         return {};
      ::close(fd);
      return tmpl;
   }

   // All tests in this file exercise orchestration logic — iovCopyOut, MIDDLE
   // slice construction, cursor advance, short-write semantics — which does not
   // depend on O_DIRECT. Opening without O_DIRECT keeps the tests portable to
   // enforcing filesystems (ext4/xfs): Linux rejects pwritev under O_DIRECT when
   // iov segment lengths aren't multiples of the block device's logical block
   // size (typically 512 B), and several tests here use segment sizes (100,
   // 6000, 2192 B, ...) chosen for cursor coverage, not for DIO alignment.
   // Per-byte DIO alignment behaviour is covered by TestDirectIORMW.cpp's
   // oDirect* integration tests.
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

   /// Assemble a multi-segment iovec whose *logical* byte stream (segments
   /// concatenated in order) equals makeClientPattern(sum(segmentLens), seed).
   /// The builder owns the segment storage so pointers stay valid for the
   /// lifetime of the object.
   ///
   /// Byte `i` of the logical stream — regardless of which segment holds it
   /// — has value `static_cast<char>(seed + i)`. This lets the assertions
   /// read exactly like the contiguous-buf tests: expect byte `i` at file
   /// offset `writeOffset + i` to equal `seed + i`.
   class IovecBuilder
   {
   public:
      IovecBuilder(std::initializer_list<size_t> segmentLens, uint8_t seed)
      {
         size_t logicalOff = 0;
         for (const size_t len : segmentLens)
         {
            storage_.emplace_back(len);
            for (size_t i = 0; i < len; ++i)
               storage_.back()[i] = static_cast<char>(seed + logicalOff + i);
            logicalOff += len;
         }
         iov_.reserve(storage_.size());
         for (auto& seg : storage_)
         {
            struct iovec e = { seg.data(), seg.size() };
            iov_.push_back(e);
         }
         total_ = logicalOff;
      }

      const struct iovec* iov() const { return iov_.data(); }
      int iovcnt() const { return static_cast<int>(iov_.size()); }
      size_t total() const { return total_; }

   private:
      std::vector<std::vector<char>> storage_;
      std::vector<struct iovec> iov_;
      size_t total_ = 0;
   };

   /// RAII wrapper for RLIMIT_FSIZE, matching TestDirectIORMW.cpp:FileSizeLimit.
   /// Used to induce short writes deterministically without a real EIO device.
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

   /// Expect that the file window [readStart, readStart+readLen) holds:
   ///   - `preserveBytes` bytes of the pre-write pattern (`fileSeed + i`)
   ///     from readStart up to writeOffset,
   ///   - `clientBytes` bytes of the client pattern (`clientSeed + j`)
   ///     from writeOffset to writeOffset + clientBytes,
   ///   - the rest of the window is the pre-write pattern again.
   ///
   /// Consolidates the per-byte content assertions common to every
   /// composition test in this file.
   void expectFileWindow(int fd, off_t readStart, size_t readLen,
      uint8_t fileSeed, off_t writeOffset, size_t clientBytes, uint8_t clientSeed)
   {
      std::vector<char> readBack(readLen);
      ASSERT_EQ(::pread(fd, readBack.data(), readLen, readStart),
         static_cast<ssize_t>(readLen));

      for (size_t i = 0; i < readLen; ++i)
      {
         const off_t absOff = readStart + static_cast<off_t>(i);
         if (absOff >= writeOffset
            && absOff < writeOffset + static_cast<off_t>(clientBytes))
         {
            const size_t j = static_cast<size_t>(absOff - writeOffset);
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
// Composition tests — writeDirectRMWv with multi-segment iovec inputs. Every
// test uses a segment layout that puts an iovec boundary inside a region we
// care about, so a bug in iovCopyOut, the MIDDLE slice construction, or
// pwritevAll's short-write advance surfaces immediately.
// ============================================================================

// MIDDLE only, iov boundary at exactly one block boundary. The middle[] slice
// construction must consume the first segment entirely, then the second.
TEST(DirectIORMWvTest, middleOnlySplitAtBlockBoundary)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   writeFilePattern(fd, 0, 3 * kBlockSize, /*seed=*/0x20);

   // 2 blocks of client data, split cleanly at the block boundary.
   IovecBuilder builder({kBlockSize, kBlockSize}, /*seed=*/0xA1);

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWv(fd, builder.iov(), builder.iovcnt(),
      builder.total(), /*offset=*/static_cast<off_t>(kBlockSize), kBlockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(builder.total()));
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(3 * kBlockSize));

   expectFileWindow(fd, 0, 3 * kBlockSize, /*fileSeed=*/0x20,
      /*writeOffset=*/static_cast<off_t>(kBlockSize),
      /*clientBytes=*/2 * kBlockSize, /*clientSeed=*/0xA1);

   ::close(fd);
   ::unlink(path.c_str());
}

// MIDDLE only, iov boundary inside a block. Trimming has to split the second
// segment: middle[0]=first entry, middle[1]=partial second entry. Note this
// shape isn't produced by the RDMA borrow path (which only hands out
// block-aligned segments) but writeDirectRMWv must still handle it correctly
// because it's a general iovec-source helper.
TEST(DirectIORMWvTest, middleOnlySplitMidBlock)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   writeFilePattern(fd, 0, 3 * kBlockSize, /*seed=*/0x21);

   // 2 blocks, split at 6000 bytes (mid-block-2).
   IovecBuilder builder({6000, 2 * kBlockSize - 6000}, /*seed=*/0xA1);

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWv(fd, builder.iov(), builder.iovcnt(),
      builder.total(), /*offset=*/static_cast<off_t>(kBlockSize), kBlockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(builder.total()));
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(3 * kBlockSize));

   expectFileWindow(fd, 0, 3 * kBlockSize, /*fileSeed=*/0x21,
      /*writeOffset=*/static_cast<off_t>(kBlockSize),
      /*clientBytes=*/2 * kBlockSize, /*clientSeed=*/0xA1);

   ::close(fd);
   ::unlink(path.c_str());
}

// MIDDLE-only shape with many small non-block-aligned segments. Stresses
// middle[] construction across many entries.
TEST(DirectIORMWvTest, middleOnlyManySmallSegments)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   writeFilePattern(fd, 0, 3 * kBlockSize, /*seed=*/0x22);

   // 2 blocks split into 8 equal chunks of 1024 bytes each. blockSize=4096
   // → boundaries at 1024, 2048, 3072, 4096 (block boundary), 5120, ...
   IovecBuilder builder({1024, 1024, 1024, 1024, 1024, 1024, 1024, 1024},
      /*seed=*/0xA2);

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWv(fd, builder.iov(), builder.iovcnt(),
      builder.total(), /*offset=*/static_cast<off_t>(kBlockSize), kBlockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(builder.total()));
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(3 * kBlockSize));

   expectFileWindow(fd, 0, 3 * kBlockSize, /*fileSeed=*/0x22,
      /*writeOffset=*/static_cast<off_t>(kBlockSize),
      /*clientBytes=*/2 * kBlockSize, /*clientSeed=*/0xA2);

   ::close(fd);
   ::unlink(path.c_str());
}

// TAIL only, iov boundary inside the TAIL bytes. iovCopyOut for the tail
// linearisation crosses a segment boundary.
TEST(DirectIORMWvTest, tailOnlySplitInTail)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   writeFilePattern(fd, 0, kBlockSize, /*seed=*/0x30);

   // 200 tail bytes at offset 0, split at 75.
   IovecBuilder builder({75, 125}, /*seed=*/0xA3);

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWv(fd, builder.iov(), builder.iovcnt(),
      builder.total(), /*offset=*/0, kBlockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(builder.total()));
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(kBlockSize));

   expectFileWindow(fd, 0, kBlockSize, /*fileSeed=*/0x30,
      /*writeOffset=*/0, /*clientBytes=*/200, /*clientSeed=*/0xA3);

   ::close(fd);
   ::unlink(path.c_str());
}

// MIDDLE + TAIL, iov boundary at the MIDDLE→TAIL transition. Verifies the
// cursor advances through the MIDDLE slice back to (idx=1, skip=0) before
// TAIL linearisation.
TEST(DirectIORMWvTest, middlePlusTailSplitAtMiddleEnd)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   writeFilePattern(fd, 0, 2 * kBlockSize, /*seed=*/0x50);

   const size_t middleBytes = kBlockSize;
   const size_t tailBytes = 100;
   IovecBuilder builder({middleBytes, tailBytes}, /*seed=*/0xA5);

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWv(fd, builder.iov(), builder.iovcnt(),
      builder.total(), /*offset=*/0, kBlockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(builder.total()));
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(2 * kBlockSize));

   expectFileWindow(fd, 0, 2 * kBlockSize, /*fileSeed=*/0x50,
      /*writeOffset=*/0, /*clientBytes=*/builder.total(), /*clientSeed=*/0xA5);

   ::close(fd);
   ::unlink(path.c_str());
}

// Very high segment count with tiny segments — stresses the per-iteration
// bounded-array capacity in writeDirectRMWv's middle[] and pwritevAll's
// remaining[]. 60 segments of 100 bytes = 6000 bytes ≈ 1.5 blocks, so we hit
// HEAD (skipped, offset=0), MIDDLE (one block from ~40 segments), TAIL
// (~1904 bytes from the remaining segments).
TEST(DirectIORMWvTest, manyTinySegments)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   writeFilePattern(fd, 0, 2 * kBlockSize, /*seed=*/0x80);

   constexpr size_t kSegCount = 60;
   constexpr size_t kSegLen = 100;
   // IovecBuilder's ctor takes an initializer_list, which isn't ergonomic
   // for programmatic segment counts — construct the fragmented iovec
   // manually here.
   std::vector<std::vector<char>> storage;
   std::vector<struct iovec> iov;
   storage.reserve(kSegCount);
   iov.reserve(kSegCount);
   size_t logicalOff = 0;
   for (size_t s = 0; s < kSegCount; ++s)
   {
      storage.emplace_back(kSegLen);
      for (size_t i = 0; i < kSegLen; ++i)
         storage.back()[i] = static_cast<char>(0xA8 + logicalOff + i);
      logicalOff += kSegLen;
      struct iovec e = { storage.back().data(), kSegLen };
      iov.push_back(e);
   }
   const size_t total = kSegCount * kSegLen;

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWv(fd, iov.data(),
      static_cast<int>(iov.size()), total, /*offset=*/0, kBlockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(total));
   EXPECT_EQ(fileSize(fd), static_cast<off_t>(2 * kBlockSize));

   expectFileWindow(fd, 0, 2 * kBlockSize, /*fileSeed=*/0x80,
      /*writeOffset=*/0, /*clientBytes=*/total, /*clientSeed=*/0xA8);

   ::close(fd);
   ::unlink(path.c_str());
}

// ============================================================================
// Error paths — same failure modes as TestDirectIORMW.cpp but with fragmented
// iovec inputs to catch cursor-advance bugs on short writes and preserve-on-
// error semantics with multi-segment sources.
// ============================================================================

// MIDDLE short write across a segment boundary. Two block-aligned segments,
// aligned offset. RLIMIT_FSIZE = blockSize lets the first pwritev write
// exactly one block (consuming iov[0]); the retry crosses into iov[1] at a
// clean boundary and hits EFBIG. pwritevAll must return the partial count
// covering the first full block, and writeDirectRMWv must surface that.
TEST(DirectIORMWvTest, middleShortWriteAcrossSegmentBoundary)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   FileSizeLimit limit(kBlockSize);

   IovecBuilder builder({kBlockSize, kBlockSize}, /*seed=*/0xB1);

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWv(fd, builder.iov(), builder.iovcnt(),
      builder.total(), /*offset=*/0, kBlockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(kBlockSize));
   EXPECT_EQ(err, EFBIG);

   ::close(fd);
   ::unlink(path.c_str());
}

// TAIL RMW fails after a multi-segment MIDDLE has succeeded. Two aligned
// segments, aligned offset, count has a sub-block TAIL. RLIMIT_FSIZE lets
// MIDDLE's two blocks through; the TAIL pwrite at the next block hits EFBIG.
TEST(DirectIORMWvTest, tailFailureAfterMultiSegmentMiddleReturnsPartial)
{
   const std::string path = makeTempFile();
   ASSERT_FALSE(path.empty());
   const int fd = openRDWR(path);
   ASSERT_GE(fd, 0);

   // 3 blocks: the TAIL block must lie within EOF so the RMW reaches its pwrite.
   writeFilePattern(fd, 0, 3 * kBlockSize, /*seed=*/0xC0);

   // iov = { blockSize, blockSize + 50 }: MIDDLE consumes blockSize from each
   // (two aligned middle[] entries); TAIL takes the trailing 50 bytes out of
   // iov[1].
   constexpr size_t tailBytes = 50;
   IovecBuilder builder({kBlockSize, kBlockSize + tailBytes}, /*seed=*/0xC1);

   FileSizeLimit limit(2 * kBlockSize);

   int err = 0;
   const ssize_t res = MsgHelperIO::writeDirectRMWv(fd, builder.iov(), builder.iovcnt(),
      builder.total(), /*offset=*/0, kBlockSize, err);

   EXPECT_EQ(res, static_cast<ssize_t>(2 * kBlockSize));
   EXPECT_EQ(err, EFBIG);

   ::close(fd);
   ::unlink(path.c_str());
}


