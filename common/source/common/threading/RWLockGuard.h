#pragma once

#include <common/threading/RWLock.h>

class RWLockGuard
{
   public:
      RWLockGuard(RWLock& lock, SafeRWLockType type)
         : lock(&lock)
      {
         if (type == SafeRWLock_READ)
            lock.readLock();
         else
            lock.writeLock();
      }

      ~RWLockGuard()
      {
         lock->unlock();
      }

      RWLockGuard(const RWLockGuard&) = delete;
      RWLockGuard(RWLockGuard&&) = delete;
      RWLockGuard& operator=(const RWLockGuard&) = delete;
      RWLockGuard& operator=(RWLockGuard&&) = delete;

   private:
      RWLock* lock;
};

