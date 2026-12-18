// Tests for ChunkLockStore's shared/exclusive chunk locks.
//
// The write path takes the chunk lock shared for plain writes and exclusive for
// read-modify-write passes; resync, truncate and unlink take it exclusive. These
// tests check the mutual exclusion rules and the exclusive-preference that keeps a
// stream of shared lockers from starving an exclusive one.
//
// Blocking is asserted by "did not acquire within kBlockedWait". waitingExclusiveBlocksNewShared
// additionally relies on the exclusive locker having registered as waiter within kBlockedWait,
// so it could fail spuriously on an extremely overloaded machine.

#include <storage/ChunkLockStore.h>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

namespace
{
   constexpr uint16_t kTarget = 1;
   const std::string kChunk = "chunk-A";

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
}

TEST(ChunkLockStoreTest, sharedHoldersDoNotBlockEachOther)
{
   ChunkLockStore store;
   store.lockChunkShared(kTarget, kChunk);

   std::atomic<bool> acquired{false};
   std::thread t([&]
   {
      store.lockChunkShared(kTarget, kChunk);
      acquired = true;
      store.unlockChunkShared(kTarget, kChunk);
   });

   EXPECT_TRUE(waitFor(acquired, kAcquireTimeout));

   t.join();
   store.unlockChunkShared(kTarget, kChunk);
}

TEST(ChunkLockStoreTest, sharedBlocksExclusive)
{
   ChunkLockStore store;
   store.lockChunkShared(kTarget, kChunk);

   std::atomic<bool> acquired{false};
   std::thread t([&]
   {
      store.lockChunk(kTarget, kChunk);
      acquired = true;
      store.unlockChunk(kTarget, kChunk);
   });

   EXPECT_FALSE(waitFor(acquired, kBlockedWait));

   store.unlockChunkShared(kTarget, kChunk);

   EXPECT_TRUE(waitFor(acquired, kAcquireTimeout));
   t.join();
}

TEST(ChunkLockStoreTest, exclusiveBlocksShared)
{
   ChunkLockStore store;
   store.lockChunk(kTarget, kChunk);

   std::atomic<bool> acquired{false};
   std::thread t([&]
   {
      store.lockChunkShared(kTarget, kChunk);
      acquired = true;
      store.unlockChunkShared(kTarget, kChunk);
   });

   EXPECT_FALSE(waitFor(acquired, kBlockedWait));

   store.unlockChunk(kTarget, kChunk);

   EXPECT_TRUE(waitFor(acquired, kAcquireTimeout));
   t.join();
}

TEST(ChunkLockStoreTest, exclusiveBlocksExclusive)
{
   ChunkLockStore store;
   store.lockChunk(kTarget, kChunk);

   std::atomic<bool> acquired{false};
   std::thread t([&]
   {
      store.lockChunk(kTarget, kChunk);
      acquired = true;
      store.unlockChunk(kTarget, kChunk);
   });

   EXPECT_FALSE(waitFor(acquired, kBlockedWait));

   store.unlockChunk(kTarget, kChunk);

   EXPECT_TRUE(waitFor(acquired, kAcquireTimeout));
   t.join();
}

// Once an exclusive locker waits, new shared lockers must queue behind it, even though
// the chunk is currently only held shared.
TEST(ChunkLockStoreTest, waitingExclusiveBlocksNewShared)
{
   ChunkLockStore store;
   store.lockChunkShared(kTarget, kChunk);

   std::atomic<bool> exclusiveAcquired{false};
   std::atomic<bool> releaseExclusive{false};
   std::thread exclusive([&]
   {
      store.lockChunk(kTarget, kChunk);
      exclusiveAcquired = true;
      while (!releaseExclusive.load())
         std::this_thread::sleep_for(std::chrono::milliseconds(1));
      store.unlockChunk(kTarget, kChunk);
   });

   // give the exclusive locker time to register as waiter
   EXPECT_FALSE(waitFor(exclusiveAcquired, kBlockedWait));

   std::atomic<bool> sharedAcquired{false};
   std::thread shared([&]
   {
      store.lockChunkShared(kTarget, kChunk);
      sharedAcquired = true;
      store.unlockChunkShared(kTarget, kChunk);
   });

   EXPECT_FALSE(waitFor(sharedAcquired, kBlockedWait));

   // drop the original shared hold: the exclusive waiter goes first ...
   store.unlockChunkShared(kTarget, kChunk);
   EXPECT_TRUE(waitFor(exclusiveAcquired, kAcquireTimeout));
   EXPECT_FALSE(waitFor(sharedAcquired, kBlockedWait));

   // ... and the new shared locker only after it
   releaseExclusive = true;
   EXPECT_TRUE(waitFor(sharedAcquired, kAcquireTimeout));

   exclusive.join();
   shared.join();
}

TEST(ChunkLockStoreTest, differentChunksAndTargetsAreIndependent)
{
   ChunkLockStore store;
   store.lockChunk(kTarget, kChunk);

   std::atomic<bool> otherChunk{false};
   std::atomic<bool> otherTarget{false};
   std::thread t([&]
   {
      store.lockChunk(kTarget, "chunk-B");
      otherChunk = true;
      store.unlockChunk(kTarget, "chunk-B");

      store.lockChunk(static_cast<uint16_t>(kTarget + 1), kChunk);
      otherTarget = true;
      store.unlockChunk(static_cast<uint16_t>(kTarget + 1), kChunk);
   });

   EXPECT_TRUE(waitFor(otherChunk, kAcquireTimeout));
   EXPECT_TRUE(waitFor(otherTarget, kAcquireTimeout));

   t.join();
   store.unlockChunk(kTarget, kChunk);
}

// Lock state entries are dropped once unused; re-locking a chunk after a full
// shared/exclusive cycle must work like on a fresh store.
TEST(ChunkLockStoreTest, relockAfterRelease)
{
   ChunkLockStore store;

   for (int i = 0; i < 3; ++i)
   {
      store.lockChunkShared(kTarget, kChunk);
      store.lockChunkShared(kTarget, kChunk);
      store.unlockChunkShared(kTarget, kChunk);
      store.unlockChunkShared(kTarget, kChunk);

      store.lockChunk(kTarget, kChunk);
      store.unlockChunk(kTarget, kChunk);
   }

   std::atomic<bool> acquired{false};
   std::thread t([&]
   {
      store.lockChunk(kTarget, kChunk);
      acquired = true;
      store.unlockChunk(kTarget, kChunk);
   });

   EXPECT_TRUE(waitFor(acquired, kAcquireTimeout));
   t.join();
}
