#include <net/msghelpers/MsgHelperIO.h>

#include <common/app/log/Logger.h>
#include <common/toolkit/FDHandle.h>
#include <toolkit/NVMeDetect.h>

#include <cassert>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>


size_t MsgHelperIO::detectDirectIOAlignment(int dirFD, const std::filesystem::path& dirPath)
{
#ifdef STATX_DIOALIGN
   const FDHandle tmpFile(::openat(dirFD, ".", O_TMPFILE | O_RDWR, S_IRUSR | S_IWUSR));
   struct statx stx;
   if (tmpFile.valid()
         && ::statx(*tmpFile, "", AT_EMPTY_PATH, STATX_DIOALIGN, &stx) == 0
         && (stx.stx_mask & STATX_DIOALIGN))
   {
      // stx_dio_offset_align == 0 means the file system does not support O_DIRECT
      if (stx.stx_dio_offset_align == 0 || stx.stx_dio_mem_align > MSGHELPER_MAX_DIO_ALIGN)
         return 0;
      return BEEGFS_MAX(stx.stx_dio_offset_align, stx.stx_dio_mem_align);
   }
#endif

   return NVMeDetect::logicalBlockSize(dirPath).value_or(0);
}

/**
 * Write `count` bytes with pwrite, retrying on short writes until done or an error occurs.
 *
 * Return value:
 *   == count       : full success (including count == 0, which is a no-op);
 *                    outErrno untouched.
 *   >= 0, < count  : partial success — a prior iteration wrote some bytes, then a
 *                    pwrite failed. outErrno is set to the error that stopped
 *                    the loop. Callers that only check for `-1` will miss this
 *                    case; any `return != count` MUST consult outErrno.
 *   -1             : the first pwrite failed before any byte was written. outErrno set.
 */
ssize_t MsgHelperIO::writeAllSync(int fd, const char* buf, size_t count, off_t offset, int& outErrno)
{
   // e.g. buddy resync sends zero-length messages at EOF; must succeed like a plain pwrite
   if (count == 0)
      return 0;

   ssize_t sumWriteRes = 0;

   do
   {
      ssize_t writeRes =
         ::pwrite(fd, buf + sumWriteRes, count - sumWriteRes, offset + sumWriteRes);

      if (unlikely(writeRes <= 0))
      {
         // pwrite of count > 0 is not supposed to return 0 on a regular file;
         // treat as EIO to avoid spinning forever on non-conformant kernels/FSes.
         outErrno = (writeRes == 0) ? EIO : errno;
         return sumWriteRes > 0 ? sumWriteRes : -1;
      }

      sumWriteRes += writeRes;

   } while (static_cast<size_t>(sumWriteRes) != count);

   return sumWriteRes;
}

namespace
{
   /**
    * Copy `bytes` from the iovec starting at (idx, skip) into `dest`; advance (idx, skip) past
    * the copied bytes. Returns false if the iovec ends before `bytes` were copied.
    */
   bool iovCopyOut(const struct iovec* iov, int iovcnt, int& idx, size_t& skip,
      char* dest, size_t bytes)
   {
      while (bytes)
      {
         if (unlikely(idx >= iovcnt))
            return false;

         const size_t entryLeft = iov[idx].iov_len - skip;
         const size_t take = entryLeft < bytes ? entryLeft : bytes;
         ::memcpy(dest, static_cast<const char*>(iov[idx].iov_base) + skip, take);
         dest += take;
         bytes -= take;
         skip += take;
         if (skip == iov[idx].iov_len)
         {
            idx++;
            skip = 0;
         }
      }

      return true;
   }

   /**
    * pwritev() until `count` bytes are written or an error occurs. Short-writes handled by
    * rebuilding a trimmed iovec and re-submitting from the cursor.
    *
    * Return value:
    *   == count       : full success; outErrno untouched.
    *   >= 0, < count  : partial success — a prior iteration wrote some bytes, then a
    *                    pwritev failed. outErrno is set to the error that stopped
    *                    the loop. Callers that only check for `-1` will miss this
    *                    case; any `return != count` MUST consult outErrno.
    *   -1             : the first pwritev failed before any byte was written. outErrno set.
    */
   ssize_t pwritevAll(int fd, const struct iovec* iov, int iovcnt, size_t count, off_t offset,
      int& outErrno)
   {
      struct iovec remaining[MSGHELPER_MAX_IOVCNT];
      size_t sumWriteRes = 0;
      int idx = 0;
      size_t skip = 0;

      while (sumWriteRes != count)
      {
         int numRemaining = 0;

         for (int i = idx; (i < iovcnt) && (numRemaining < MSGHELPER_MAX_IOVCNT); i++)
         {
            const size_t entrySkip = (i == idx) ? skip : 0;
            remaining[numRemaining].iov_base = static_cast<char*>(iov[i].iov_base) + entrySkip;
            remaining[numRemaining].iov_len = iov[i].iov_len - entrySkip;
            numRemaining++;
         }

         if (unlikely(!numRemaining))
            break;

         const ssize_t writeRes = ::pwritev(fd, remaining, numRemaining, offset + sumWriteRes);
         if (unlikely(writeRes <= 0))
         {
            outErrno = (writeRes == 0) ? EIO : errno;
            return sumWriteRes ? static_cast<ssize_t>(sumWriteRes) : -1;
         }

         sumWriteRes += writeRes;

         // advance cursor
         size_t advance = writeRes;
         while (advance && (idx < iovcnt))
         {
            const size_t entryLeft = iov[idx].iov_len - skip;
            if (advance >= entryLeft)
            {
               advance -= entryLeft;
               skip = 0;
               idx++;
            }
            else
            {
               skip += advance;
               advance = 0;
            }
         }
      }

      return static_cast<ssize_t>(sumWriteRes);
   }

   /**
    * TAIL RMW: pread the existing block, overlay client bytes at [0, tailBytes),
    * pwrite the full block back. Used by writeDirectRMWv's TAIL branch for aligned writes with
    * sub-block counts. The block must lie within EOF, else EINVAL (see writeDirect).
    */
   bool RMWtailImpl(int fd, const struct iovec* iov, int iovcnt, int& idx, size_t& skip,
      size_t tailBytes, size_t blockSize, off_t blockStart, int& outErrno)
   {
      alignas(MSGHELPER_MAX_DIO_ALIGN) char scratch[MSGHELPER_MAX_DIO_ALIGN];

      const ssize_t bytesRead = ::pread(fd, scratch, blockSize, blockStart);
      if (bytesRead < 0)
      {
         outErrno = errno;
         LOG(GENERAL, ERR, "RMW pread failed; aborting write to avoid clobbering "
                           "existing block content ",
             ("error ", ::strerror(outErrno)),
             ("blockStart ", blockStart));
         return false;
      }

      if (bytesRead != static_cast<ssize_t>(blockSize))
      {
         outErrno = EINVAL;
         LOG(GENERAL, ERR, "RMW TAIL block crosses EOF; aborting write",
             ("blockStart ", blockStart), ("bytesRead ", bytesRead));
         return false;
      }

      if (unlikely(!iovCopyOut(iov, iovcnt, idx, skip, scratch, tailBytes)))
      {
         outErrno = EIO;
         LOG(GENERAL, ERR, "RMW TAIL: iov cursor exhausted before tail complete",
             ("tailBytes ", tailBytes), ("iovcnt ", iovcnt));
         return false;
      }

      const ssize_t written = MsgHelperIO::writeAllSync(fd, scratch, blockSize, blockStart, outErrno);
      if (written != static_cast<ssize_t>(blockSize))
      {
         LOG(GENERAL, ERR, "RMW pwrite failed or short-wrote; block partially updated",
            ("written ", written),
            ("expected ", blockSize),
            ("blockStart ", blockStart));
         return false;
      }

      return true;
   }
} // anonymous namespace


/**
 * Iovec-source variant of writeDirectRMW. Aligned-offset only; MIDDLE issues one
 * pwritev directly from the trimmed iovec slice (no copy), TAIL handles any
 * sub-block tail via RMWtailImpl.
 *
 * Returns the number of client bytes written (never the expanded block-aligned count).
 */
ssize_t MsgHelperIO::writeDirectRMWv(int fd, const struct iovec* iov, int iovcnt,
   size_t count, off_t offset, const size_t blockSize, int& outErrno)
{
   if (unlikely(!isSupportedDIOAlign(blockSize)))
   {
      outErrno = EINVAL;
      return -1;
   }

   // catch precondition violations early in debug builds
   assert(offset % static_cast<off_t>(blockSize) == 0);

   ssize_t clientWritten = 0;
   int idx = 0;
   size_t skip = 0;

   // MIDDLE: full aligned blocks — pwritev straight from the iovec slice, no copy
   const size_t fullBytes = (count / blockSize) * blockSize;
   if (fullBytes > 0)
   {
      // Build a trimmed iovec covering `fullBytes` bytes, advancing (idx, skip)
      // past the consumed bytes so TAIL picks up where MIDDLE left off.
      struct iovec middle[MSGHELPER_MAX_IOVCNT];
      int mcnt = 0;
      size_t remain = fullBytes;

      while (remain && idx < iovcnt && mcnt < MSGHELPER_MAX_IOVCNT)
      {
         const size_t entryLeft = iov[idx].iov_len - skip;
         const size_t take = entryLeft < remain ? entryLeft : remain;
         middle[mcnt].iov_base = static_cast<char*>(iov[idx].iov_base) + skip;
         middle[mcnt].iov_len = take;
         mcnt++;
         remain -= take;
         skip += take;
         if (skip == iov[idx].iov_len)
         {
            idx++;
            skip = 0;
         }
      }

      // Defensive: `remain != 0` means a precondition was violated - either iov
      // didn't actually sum to `count`, or we ran out of middle[] slots.
      if (unlikely(remain != 0))
      {
         LOG(GENERAL, ERR,
            "writeDirectRMWv: iov cursor exhausted before middle slice complete",
            ("remain ", remain), ("mcnt ", mcnt), ("iovcnt ", iovcnt));
         outErrno = EIO;
         return -1;
      }

      const ssize_t res = pwritevAll(fd, middle, mcnt, fullBytes, offset, outErrno);
      if (res < 0)
         return -1;

      clientWritten += res;
      if (static_cast<size_t>(res) < fullBytes)
         return clientWritten; // short write — propagate partial result

      offset += static_cast<off_t>(fullBytes);
      count  -= fullBytes;
   }

   // TAIL: remaining bytes < blockSize, offset now block-aligned
   if (count > 0)
   {
      if (!RMWtailImpl(fd, iov, iovcnt, idx, skip, count, blockSize, offset, outErrno))
         return clientWritten > 0 ? clientWritten : -1;

      clientWritten += static_cast<ssize_t>(count);
   }

   return clientWritten;
}

/**
 * O_DIRECT write for an aligned client offset, contiguous-buffer form. Thin wrapper around
 * writeDirectRMWv that builds a one-entry iovec. 
 *
 * Returns the number of client bytes written (original count).
 */
ssize_t MsgHelperIO::writeDirectRMW(int fd, char* buf,
   size_t count, off_t offset, const size_t blockSize, int& outErrno)
{
   struct iovec iov = { buf, count };
   return writeDirectRMWv(fd, &iov, 1, count, offset, blockSize, outErrno);
}

ssize_t MsgHelperIO::writeDirectRMWShifted(int fd, char* buf, size_t count, off_t offset,
   const size_t blockSize, int& outErrno)
{
   if (unlikely(!isSupportedDIOAlign(blockSize)))
   {
      outErrno = EINVAL;
      return -1;
   }

   if (count == 0)
      return 0;

   const size_t headOff    = static_cast<size_t>(offset % static_cast<off_t>(blockSize));
   const off_t  blockStart = offset - static_cast<off_t>(headOff);
   const size_t totalBytes = headOff + count;
   const size_t mergeLen   = (totalBytes / blockSize) * blockSize;
   const size_t tailBytes  = totalBytes - mergeLen;

   ssize_t clientWritten = 0;
   alignas(MSGHELPER_MAX_DIO_ALIGN) char scratch[MSGHELPER_MAX_DIO_ALIGN];

   if (mergeLen > 0)
   {
      memset(scratch, 0, blockSize);
      const ssize_t bytesRead = ::pread(fd, scratch, blockSize, blockStart);
      if (bytesRead < 0)
      {
         outErrno = errno;
         LOG(GENERAL, ERR, "shifted RMW pread (HEAD) failed; aborting write ",
             ("error ", ::strerror(outErrno)), ("blockStart ", blockStart));
         return -1;
      }

      // Fold the HEAD block's pre-existing prefix into the caller's scratch window
      // so the merged pwrite can cover block 0 + any aligned middle blocks in one go.
      memcpy(buf, scratch, headOff);

      const ssize_t w = MsgHelperIO::writeAllSync(fd, buf, mergeLen, blockStart, outErrno);
      if (w < 0)
         return -1;

      // Credit only the bytes past the HEAD-block scratch prefix. If the write was
      // shorter than headOff, no client bytes landed.
      const ssize_t clientBytes = (w > static_cast<ssize_t>(headOff))
         ? w - static_cast<ssize_t>(headOff)
         : 0;
      clientWritten += clientBytes;

      if (static_cast<size_t>(w) < mergeLen)
         return clientWritten > 0 ? clientWritten : -1; // short write, outErrno set by writeAllSync
   }

   if (tailBytes > 0)
   {
      // When mergeLen > 0, the tail block starts at blockStart + mergeLen and the
      // client bytes land at [0, tailBytes). When mergeLen == 0 the write never
      // leaves block 0, so client bytes land at [headOff, headOff+count) within it.
      const off_t  tailBlockStart = blockStart + static_cast<off_t>(mergeLen);
      const size_t srcOffInBuf    = (mergeLen > 0) ? mergeLen : headOff;
      const size_t dstOffInBlock  = (mergeLen > 0) ? 0        : headOff;
      const size_t srcLen         = (mergeLen > 0) ? tailBytes : count;

      const ssize_t bytesRead = ::pread(fd, scratch, blockSize, tailBlockStart);
      if (bytesRead < 0)
      {
         outErrno = errno;
         LOG(GENERAL, ERR, "shifted RMW pread (TAIL) failed; aborting write ",
             ("error ", ::strerror(outErrno)), ("blockStart ", tailBlockStart));
         return clientWritten > 0 ? clientWritten : -1;
      }
      if (bytesRead != static_cast<ssize_t>(blockSize))
      {
         outErrno = EINVAL;
         LOG(GENERAL, ERR, "shifted RMW TAIL block crosses EOF; aborting write",
             ("blockStart ", tailBlockStart), ("bytesRead ", bytesRead));
         return clientWritten > 0 ? clientWritten : -1;
      }
      memcpy(scratch + dstOffInBlock, buf + srcOffInBuf, srcLen);

      const ssize_t w = MsgHelperIO::writeAllSync(fd, scratch, blockSize, tailBlockStart,
         outErrno);
      if (w != static_cast<ssize_t>(blockSize))
      {
         LOG(GENERAL, ERR, "shifted RMW pwrite (TAIL) failed or short-wrote",
             ("written ", w), ("expected ", blockSize),
             ("blockStart ", tailBlockStart));
         return clientWritten > 0 ? clientWritten : -1;
      }

      clientWritten += static_cast<ssize_t>(srcLen);
   }

   return clientWritten;
}

ssize_t MsgHelperIO::writeDirect(FdModeSwitch& modeSwitch, int fd, char* buf, size_t count,
   off_t offset, const size_t blockSize, int& outErrno)
{
   if (unlikely(!isSupportedDIOAlign(blockSize)))
   {
      outErrno = EINVAL;
      return -1;
   }

   if (count == 0)
      return 0;

   const size_t headOff = static_cast<size_t>(offset % static_cast<off_t>(blockSize));
   const size_t totalBytes = headOff + count;
   size_t bufferedCount = 0;

   if (totalBytes % blockSize)
   {
      struct stat st;
      if (::fstat(fd, &st) != 0)
      {
         outErrno = errno;
         return -1;
      }

      // compare the TAIL block's start, its end could overflow off_t near INT64_MAX
      const off_t tailBlockStart = offset - static_cast<off_t>(headOff)
         + static_cast<off_t>((totalBytes / blockSize) * blockSize);
      if (tailBlockStart > st.st_size - static_cast<off_t>(blockSize))
         bufferedCount = BEEGFS_MIN(totalBytes % blockSize, count);
   }

   const size_t directCount = count - bufferedCount;
   ssize_t clientWritten = 0;

   if (directCount)
   {
      auto fdGuard = modeSwitch.acquire(fd, true);
      if (unlikely(fdGuard.failed()))
      {
         outErrno = fdGuard.lastErrno();
         LOG(GENERAL, ERR, "fcntl(F_SETFL) failed setting O_DIRECT; aborting write.",
            ("error ", ::strerror(outErrno)));
         return -1;
      }

      clientWritten = headOff
         ? writeDirectRMWShifted(fd, buf, directCount, offset, blockSize, outErrno)
         : writeDirectRMW(fd, buf, directCount, offset, blockSize, outErrno);
      if (clientWritten != static_cast<ssize_t>(directCount))
         return clientWritten;
   }

   if (bufferedCount)
   {
      auto fdGuard = modeSwitch.acquire(fd, false);
      if (unlikely(fdGuard.failed()))
      {
         outErrno = fdGuard.lastErrno();
         LOG(GENERAL, ERR, "fcntl(F_SETFL) failed clearing O_DIRECT; aborting write.",
            ("error ", ::strerror(outErrno)));
         return clientWritten > 0 ? clientWritten : -1;
      }

      const ssize_t w = writeAllSync(fd, buf + headOff + directCount, bufferedCount,
         offset + static_cast<off_t>(directCount), outErrno);
      if (w < 0)
         return clientWritten > 0 ? clientWritten : -1;

      clientWritten += w;
   }

   return clientWritten;
}
