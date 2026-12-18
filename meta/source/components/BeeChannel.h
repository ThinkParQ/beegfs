#pragma once

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

enum
{
   BeeChannel_Subscriptions = 1,
   BeeChannel_Invalidations = 2,
   BeeChannel_Count
};

struct BeeChannel;
typedef void BeeChannelNotify(void *context);

struct BeeChannel
{
   BeeChannelNotify *notify = NULL;
   void *context = NULL;
   uint64_t maxBytes = 0;
   bool draining = false;  // exactly one consumer in flight; guards the single-consumer contract
   std::mutex mutex;
   std::condition_variable spacecond;
   std::vector<char> buffer;
};

void BeeChannel_init(BeeChannel *chan, BeeChannelNotify *notify, void *context,
      uint64_t maxBytes);
bool BeeChannel_write(BeeChannel *chan, const char *data, uint64_t len, int timeoutMS,
      uint64_t *outWindow);
void BeeChannel_consume(BeeChannel *chan, uint64_t len);
