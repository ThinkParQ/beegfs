#include "FdModeSwitch.h"

#include <cerrno>
#include <fcntl.h>

FdModeSwitch::Guard::Guard(FdModeSwitch& modeSwitch, int fd, bool wantDio) :
   modeSwitch(&modeSwitch)
{
   modeSwitch.lock.readLock();

   if (modeSwitch.currentDio == wantDio)
      return;

   // RWLock can't upgrade, so another flip may get in between; currentDio is rechecked below
   modeSwitch.lock.unlock();
   modeSwitch.lock.writeLock();
   exclusive = true;

   if (modeSwitch.currentDio == wantDio)
      return; // another flip got there first; keep the write lock for this IO (no downgrade)

   const int cur = ::fcntl(fd, F_GETFL);
   if (cur == -1)
   {
      fcntlFailed = true;
      fcntlErrno = errno;
      return;
   }

   const int desired = wantDio ? (cur | O_DIRECT) : (cur & ~O_DIRECT);
   if (::fcntl(fd, F_SETFL, desired) == -1)
   {
      fcntlFailed = true;
      fcntlErrno = errno;
      return;
   }

   modeSwitch.currentDio = wantDio;
}

FdModeSwitch::Guard::Guard(Guard&& other) noexcept :
   modeSwitch(other.modeSwitch), exclusive(other.exclusive), fcntlFailed(other.fcntlFailed),
   fcntlErrno(other.fcntlErrno)
{
   other.modeSwitch = nullptr;
}

FdModeSwitch::Guard::~Guard()
{
   if (modeSwitch)
      modeSwitch->lock.unlock();
}
