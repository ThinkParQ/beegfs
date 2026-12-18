#pragma once

#include <common/threading/RWLock.h>
#include <common/threading/RWLockGuard.h>

/**
 * Serializes toggling O_DIRECT on a shared fd (fcntl F_SETFL) against the IO syscalls issued on
 * that fd.
 *
 * An IO must hold a Guard for its whole duration: if the flag flipped while the IO runs,
 * an unaligned buffered IO could hit an O_DIRECT fd (EINVAL) or vice versa.
 *
 * Only a mode flip takes the write lock.
 * RWLock prefers writers, so a stream of same-mode IOs cannot starve a flip.
 *
 * Not reentrant: a thread must not acquire a second Guard on the same FdModeSwitch. A Guard must
 * be released by the thread that acquired it.
 */
class FdModeSwitch
{
   public:
      /**
       * Holds the mode of the fd stable until destruction. On fcntl failure the lock is still
       * held, failed() is set and the fd's O_DIRECT flag is indeterminate; callers decide
       * whether to proceed.
       */
      class Guard
      {
         friend class FdModeSwitch;

         public:
            ~Guard();

            Guard(Guard&& other) noexcept;
            Guard(const Guard&) = delete;
            Guard& operator=(const Guard&) = delete;
            Guard& operator=(Guard&&) = delete;

            bool failed() const { return fcntlFailed; }
            int lastErrno() const { return fcntlErrno; }
            bool isExclusive() const { return exclusive; }

         private:
            Guard(FdModeSwitch& modeSwitch, int fd, bool wantDio);

            FdModeSwitch* modeSwitch;
            bool exclusive = false;
            bool fcntlFailed = false;
            int fcntlErrno = 0;
      };

      Guard acquire(int fd, bool wantDio) { return Guard(*this, fd, wantDio); }

      /**
       * Record the O_DIRECT state the fd was opened with. Must be called before the fd is used
       * through acquire(). If the recorded state is wrong, the next acquire() flips the fd
       * explicitly, so a stale value only costs a redundant fcntl.
       */
      void setInitialMode(bool dio)
      {
         RWLockGuard const guard(lock, SafeRWLock_WRITE);
         currentDio = dio;
      }

   private:
      RWLock lock;
      bool currentDio = false; // mirrors the O_DIRECT flag of the fd; written under the write lock
};
