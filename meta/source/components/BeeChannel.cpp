#include <chrono>

#include <components/BeeChannel.h>

void BeeChannel_init(BeeChannel *chan, BeeChannelNotify *notify, void *context,
      uint64_t maxBytes)
{
   chan->notify = notify;
   chan->context = context;
   chan->maxBytes = maxBytes;
   chan->buffer.reserve(maxBytes);
}

bool BeeChannel_write(BeeChannel *chan, const char *data, uint64_t len, int timeoutMS,
      uint64_t *outWindow)
{
   bool ok = true;
   std::unique_lock<std::mutex> lock(chan->mutex);
   auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMS);
   while (chan->buffer.size() + len > chan->maxBytes)
   {
      if (chan->spacecond.wait_until(lock, deadline) == std::cv_status::timeout)
      {
         ok = false;
         break;
      }
   }
   bool startDrain = false;
   if (ok && len)
   {
      chan->buffer.insert(chan->buffer.end(), data, data + len);
      startDrain = chan->notify && ! chan->draining;
      if (startDrain)
         chan->draining = true;
   }
   *outWindow = chan->maxBytes - chan->buffer.size();
   lock.unlock();
   if (startDrain && chan->notify)
      chan->notify(chan->context);
   return ok;
}

void BeeChannel_consume(BeeChannel *chan, uint64_t len)
{
   std::lock_guard<std::mutex> lock(chan->mutex);
   chan->buffer.erase(chan->buffer.begin(), chan->buffer.begin() + len);
   chan->spacecond.notify_all();
}
