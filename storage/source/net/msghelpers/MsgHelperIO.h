#pragma once

#include <common/Common.h>
#include <session/FdModeSwitch.h>

#include <filesystem>

#include <sys/uio.h>

/* The kernel has a weird read-ahead size limitation, but from userspace only. If this ever will
 * be abondoned, we need to make a config option for those future kernels. */
#define MAX_KERNEL_READAHEAD (2 * 1024 * 1024)

/* Upper bound on iovec entries any helper in this file accepts or produces. A socket borrow
   coalesces adjacent receive buffers, which arrive in posting order, so it typically yields one or
   two entries (two when it wraps around the end of the buffer ring), and it stops early rather
   than exceed this. */
#define MSGHELPER_MAX_IOVCNT 64

/* Largest O_DIRECT alignment the RMW helpers support; their stack scratch block has this size. */
#define MSGHELPER_MAX_DIO_ALIGN 4096

namespace MsgHelperIO
{
      // True if `align` is a power of two in [512, MSGHELPER_MAX_DIO_ALIGN].
      inline bool isSupportedDIOAlign(size_t align)
      {
         return align >= 512 && align <= MSGHELPER_MAX_DIO_ALIGN && !(align & (align - 1));
      }

      /**
       * O_DIRECT alignment (max of offset and memory alignment) of the file system holding the
       * directory `dirFD`, 0 if O_DIRECT is unsupported or the alignment can't be determined.
       *
       * STATX_DIOALIGN (Linux >= 6.1) is only reported for regular files, so an O_TMPFILE in the
       * directory is queried. Without it, the logical block size of the block device underlying
       * `dirPath` is used.
       */
      size_t detectDirectIOAlignment(int dirFD, const std::filesystem::path& dirPath);

      /**
       * Sync a given range of the given fd.
       *
       * Note: This is a linux specific call, which appeared in linux-2.6.17 and glibc 2.6.
       * Should be available in all of our supported platforms.
       */
      inline int syncFileRange(int fd, off64_t offset, off64_t nbytes)
      {
         return sync_file_range(fd, offset, nbytes, SYNC_FILE_RANGE_WRITE);
      }

      /**
       * Advise the kernel to read-ahead the given amount of data. Especially for block based
       * file systems this is an asynchronous call one the IO has reached the bio layer.
       */
      inline int readAhead(int fd, off_t offset, off_t remainingLen)
      {
         int raRes = 0;

         while (remainingLen > 0)
         {
            size_t readSize = BEEGFS_MIN(MAX_KERNEL_READAHEAD, remainingLen);

            raRes = posix_fadvise(fd, offset, readSize, POSIX_FADV_WILLNEED);
            if (unlikely(raRes) )
               break;

            offset += readSize;
            remainingLen -= readSize;

         }

         return raRes;
      }

      /**
       * Simulate non-existing truncateat()
       */
      inline int truncateAt(const int dirFD, const char *path, const off_t length)
      {
         int fd = ::openat(dirFD, path, O_WRONLY);
         if (fd == -1)
            return -1;

         int truncRes = ::ftruncate(fd, length);

         int closeRes = ::close(fd);

         int retVal = 0;

         if (truncRes == -1 || closeRes == -1)
            retVal = -1;

         return retVal;
      }

   /**
    * Synchronous write helper, handles short-writes and propagates error via outErrno.
    */
   ssize_t writeAllSync(int fd, const char* buf, size_t count, off_t offset, int& outErrno);

   /**
    * O_DIRECT write for an aligned client offsets.
    *
    * `writeDirectRMW(fd, buf, ...)` is a thin wrapper that builds a one-entry iovec.
    */
   ssize_t writeDirectRMWv(int fd, const struct iovec* iov, int iovcnt, size_t count,
      off_t offset, const size_t blockSize, int& outErrno);

   ssize_t writeDirectRMW(int fd, char* buf, size_t count, off_t offset,
      const size_t blockSize, int& outErrno);

   /**
    * O_DIRECT write for a misaligned client offset.
    *
    * HEAD-block prefix and any aligned middle blocks are merged into a single caller-provided staging buffer;
    * with the client data pre-placed at [headOff..headOff+count) so this helper can patch the HEAD prefix in place.
    *
    * Return value semantics match writeDirectRMW: client bytes written, or -1 on
    * failure-before-any-byte-landed with outErrno set. Partial returns set outErrno
    * via writeAllSync's contract.
    */
   ssize_t writeDirectRMWShifted(int fd, char* buf, size_t count, off_t offset,
      const size_t blockSize, int& outErrno);

   /**
    * Direct write of `count` client bytes at `offset`, with the client bytes at
    * buf[offset % blockSize ..]. Dispatches to writeDirectRMW or writeDirectRMWShifted, except
    * for a sub-block TAIL whose block crosses EOF: that one is written buffered, so the file
    * never grows past the end of the write.
    *
    * Takes the fd mode guards itself. The caller must hold the chunk lock exclusively whenever
    * the write ends mid-block, so EOF cannot move between the fstat and the TAIL write.
    */
   ssize_t writeDirect(FdModeSwitch& modeSwitch, int fd, char* buf, size_t count,
      off_t offset, const size_t blockSize, int& outErrno);
};
