#include "BeeChannel.h"

void BeeChannel_init(BeeChannel *chan, BeeChannelNotify *notify, void *context,
   char *buffer, uint32_t capacity)
{
   BUG_ON((capacity & (capacity - 1)) != 0);  // power of 2
   chan->notify = notify;
   chan->context = context;
   Mutex_init(&chan->mutex);
   Condition_init(&chan->datacond);
   chan->buffer = buffer;
   chan->capacity = capacity;
   chan->mask = capacity - 1;
   chan->read_cursor = 0;
   chan->write_cursor = 0;
   chan->terminate = false;
}

void BeeChannel_uninit(BeeChannel *chan)
{
   Mutex_uninit(&chan->mutex);
}

bool BeeChannel_trywrite(BeeChannel *chan, const char *data, uint64_t len)
{
   uint32_t mask = chan->mask;
   uint32_t toend;
   Mutex_lock(&chan->mutex);
   if (chan->capacity - (chan->write_cursor - chan->read_cursor) < len)
   {
      Mutex_unlock(&chan->mutex);
      return false;
   }
   toend = chan->capacity - (chan->write_cursor & mask);
   if (toend < len)
   {
      memcpy(chan->buffer + (chan->write_cursor & mask), data, toend);
      memcpy(chan->buffer, (const char *) data + toend, len - toend);
   }
   else
   {
      memcpy(chan->buffer + (chan->write_cursor & mask), data, len);
   }
   chan->write_cursor += len;
   Condition_signal(&chan->datacond);
   Mutex_unlock(&chan->mutex);
   if (chan->notify)
      chan->notify(chan->context);
   return true;
}

static void __BeeChannel_slices(BeeChannel *chan, uint32_t cursor, uint32_t count,
   void **buf1, void **buf2, uint32_t *len1, uint32_t *len2)
{
   uint32_t offset = cursor & chan->mask;
   uint32_t toend = chan->capacity - offset;

   *buf1 = chan->buffer + offset;
   if (toend < count)
   {
      *len1 = toend;
      *buf2 = chan->buffer;
      *len2 = count - toend;
   }
   else
   {
      *len1 = count;
      *buf2 = NULL;
      *len2 = 0;
   }
}

// Single reader: only consume() moves read_cursor, and write_cursor only grows.
uint32_t BeeChannel_peekReadable(BeeChannel *chan, void **buf1, void **buf2,
   uint32_t *len1, uint32_t *len2)
{
   uint32_t read_cursor;
   uint32_t write_cursor;
   Mutex_lock(&chan->mutex);
   read_cursor = chan->read_cursor;
   write_cursor = chan->write_cursor;
   Mutex_unlock(&chan->mutex);
   __BeeChannel_slices(chan, read_cursor, write_cursor - read_cursor, buf1, buf2, len1, len2);
   return write_cursor - read_cursor;
}

uint32_t BeeChannel_waitReadable(BeeChannel *chan, void **buf1, void **buf2,
   uint32_t *len1, uint32_t *len2)
{
   uint32_t read_cursor;
   uint32_t write_cursor;
   Mutex_lock(&chan->mutex);
   while (chan->write_cursor == chan->read_cursor && ! chan->terminate)
   {
      if (Condition_waitKillable(&chan->datacond, &chan->mutex) == COND_WAIT_SIGNAL)
         break;
   }
   read_cursor = chan->read_cursor;
   write_cursor = chan->write_cursor;
   Mutex_unlock(&chan->mutex);
   __BeeChannel_slices(chan, read_cursor, write_cursor - read_cursor, buf1, buf2, len1, len2);
   return write_cursor - read_cursor;
}

void BeeChannel_consume(BeeChannel *chan, uint64_t len)
{
   Mutex_lock(&chan->mutex);
   BUG_ON(len > chan->write_cursor - chan->read_cursor);
   chan->read_cursor += len;
   Mutex_unlock(&chan->mutex);
}

void BeeChannel_terminate(BeeChannel *chan)
{
   Mutex_lock(&chan->mutex);
   chan->terminate = true;
   Condition_broadcast(&chan->datacond);
   Mutex_unlock(&chan->mutex);
}
