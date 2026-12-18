// Tests for MsgHelperIO::writeDirect: a sub-block TAIL whose block crosses EOF is written
// buffered, so the file never grows past the end of the write. RLIMIT_FSIZE set to the expected
// final size makes any zero-padded O_DIRECT TAIL block fail with EFBIG.
//
// Needs a filesystem that supports O_DIRECT (set TMPDIR to a disk-backed FS); skipped otherwise.

#include <net/msghelpers/MsgHelperIO.h>
#include <session/FdModeSwitch.h>

#include <gtest/gtest.h>

#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
   constexpr size_t kBlockSize = 4096;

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
         ::sigemptyset(&newAction.sa_mask);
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
      struct rlimit origLimit{};
      struct sigaction origAction{};
   };

   class DirectWriteEOFTail : public ::testing::Test
   {
   protected:
      void SetUp() override
      {
         const char* tmpdir = ::getenv("TMPDIR");
         if (!tmpdir || !*tmpdir)
            tmpdir = "/tmp";
         char tmpl[256];
         ::snprintf(tmpl, sizeof(tmpl), "%s/beegfs-eof-tail-test.XXXXXX", tmpdir);
         const int tmpFd = ::mkstemp(tmpl);
         ASSERT_GE(tmpFd, 0);
         ::close(tmpFd);
         path = tmpl;

         const int probe = ::open(path.c_str(), O_RDWR | O_DIRECT);
         if (probe < 0)
            GTEST_SKIP() << "O_DIRECT not supported on scratch filesystem (set TMPDIR to a disk-backed FS)";
         ::close(probe);

         fd = ::open(path.c_str(), O_RDWR);
         ASSERT_GE(fd, 0);
         modeSwitch.setInitialMode(false);
      }

      void TearDown() override
      {
         if (fd >= 0)
            ::close(fd);
         if (!path.empty())
            ::unlink(path.c_str());
      }

      // Fills the file with `size` bytes of the 'o' pattern and returns the expected content.
      std::vector<char> prefill(size_t size)
      {
         std::vector<char> content(size, 'o');
         EXPECT_EQ(::pwrite(fd, content.data(), size, 0), static_cast<ssize_t>(size));
         return content;
      }

      // Writes `count` bytes of 'x' at `offset` through writeDirect, updating `expected`.
      ssize_t write(off_t offset, size_t count, std::vector<char>& expected, int& err)
      {
         const size_t headOff = offset % kBlockSize;
         const size_t allocLen = ((headOff + count + kBlockSize - 1) / kBlockSize) * kBlockSize;
         void* p = nullptr;
         if (::posix_memalign(&p, kBlockSize, allocLen) != 0)
            std::abort();
         std::unique_ptr<void, decltype(&std::free)> buf(p, &std::free);
         std::memset(static_cast<char*>(p) + headOff, 'x', count);

         if (expected.size() < offset + count)
            expected.resize(offset + count, '\0');
         std::memset(expected.data() + offset, 'x', count);

         return MsgHelperIO::writeDirect(modeSwitch, fd, static_cast<char*>(p), count, offset,
            kBlockSize, err);
      }

      void expectContent(const std::vector<char>& expected)
      {
         struct stat st;
         ASSERT_EQ(::fstat(fd, &st), 0);
         ASSERT_EQ(static_cast<size_t>(st.st_size), expected.size());

         const int rfd = ::open(path.c_str(), O_RDONLY);
         ASSERT_GE(rfd, 0);
         std::vector<char> actual(expected.size());
         EXPECT_EQ(::pread(rfd, actual.data(), actual.size(), 0),
            static_cast<ssize_t>(actual.size()));
         ::close(rfd);
         EXPECT_TRUE(actual == expected);
      }

      bool fdIsDirect() const { return (::fcntl(fd, F_GETFL) & O_DIRECT) != 0; }

      std::string path;
      int fd = -1;
      FdModeSwitch modeSwitch;
   };
}

// The shape from the field report: unaligned at both ends, extending the file.
TEST_F(DirectWriteEOFTail, shiftedExtendingWriteNeverPadsPastWriteEnd)
{
   auto expected = prefill(8292);
   int err = 0;
   ssize_t res;
   {
      FileSizeLimit limit(16434 + 133127);
      res = write(16434, 133127, expected, err);
   }
   ASSERT_EQ(res, 133127) << ::strerror(err);
   expectContent(expected);
   EXPECT_FALSE(fdIsDirect());
}

TEST_F(DirectWriteEOFTail, alignedExtendingWriteNeverPadsPastWriteEnd)
{
   auto expected = prefill(8192);
   int err = 0;
   ssize_t res;
   {
      FileSizeLimit limit(16384 + 133127);
      res = write(16384, 133127, expected, err);
   }
   ASSERT_EQ(res, 133127) << ::strerror(err);
   expectContent(expected);
   EXPECT_FALSE(fdIsDirect());
}

// Write stays within one block (no merged MIDDLE): written buffered as a whole.
TEST_F(DirectWriteEOFTail, singleBlockExtendingWriteIsBuffered)
{
   auto expected = prefill(100);
   int err = 0;
   ssize_t res;
   {
      FileSizeLimit limit(150);
      res = write(100, 50, expected, err);
   }
   ASSERT_EQ(res, 50) << ::strerror(err);
   expectContent(expected);
   EXPECT_FALSE(fdIsDirect());
}

// The write ends before EOF, but its TAIL block crosses EOF: a padded block would still grow the
// file.
TEST_F(DirectWriteEOFTail, tailBlockCrossingEOFKeepsFileSize)
{
   auto expected = prefill(150000);
   int err = 0;
   ssize_t res;
   {
      FileSizeLimit limit(150000);
      res = write(16434, 133127, expected, err);
   }
   ASSERT_EQ(res, 133127) << ::strerror(err);
   expectContent(expected);
}

// TAIL block lies within the file: the O_DIRECT RMW stays in place.
TEST_F(DirectWriteEOFTail, tailBlockWithinFileStaysDirect)
{
   auto expected = prefill(200000);
   int err = 0;
   const ssize_t res = write(16434, 133127, expected, err);
   ASSERT_EQ(res, 133127) << ::strerror(err);
   expectContent(expected);
   EXPECT_TRUE(fdIsDirect());
}

// Block-multiple write: nothing goes buffered.
TEST_F(DirectWriteEOFTail, blockMultipleExtendingWriteStaysDirect)
{
   auto expected = prefill(8192);
   int err = 0;
   const ssize_t res = write(8192, 4 * kBlockSize, expected, err);
   ASSERT_EQ(res, static_cast<ssize_t>(4 * kBlockSize)) << ::strerror(err);
   expectContent(expected);
   EXPECT_TRUE(fdIsDirect());
}

// Zero-length write at an unaligned offset past EOF: no IO, no mode flip, file unchanged.
TEST_F(DirectWriteEOFTail, zeroLengthPastEOFChangesNothing)
{
   auto expected = prefill(100);
   int err = 0;
   const ssize_t res = write(5000, 0, expected, err);
   ASSERT_EQ(res, 0) << ::strerror(err);
   expected.resize(100);
   expectContent(expected);
   EXPECT_FALSE(fdIsDirect());
}
