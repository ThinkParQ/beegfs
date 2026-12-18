#ifndef BEEGFS_BEECHANNEL_H_
#define BEEGFS_BEECHANNEL_H_

#include <common/Common.h>
#include <common/threading/Mutex.h>
#include <common/threading/Condition.h>

enum
{
   BeeChannel_Subscriptions = 1,
   BeeChannel_Invalidations = 2,
   BeeChannel_Count
};

typedef void BeeChannelNotify(void *context);

typedef struct BeeChannel BeeChannel;
struct BeeChannel
{
   BeeChannelNotify *notify;
   void *context;
   Mutex mutex;
   Condition datacond;
   char *buffer;
   uint32_t capacity;
   uint32_t mask;
   uint32_t read_cursor;
   uint32_t write_cursor;
   bool terminate;
};

void BeeChannel_init(BeeChannel *chan, BeeChannelNotify *notify, void *context,
   char *buffer, uint32_t capacity);
void BeeChannel_uninit(BeeChannel *chan);
bool BeeChannel_trywrite(BeeChannel *chan, const char *data, uint64_t len);
// Slices stay valid until the next BeeChannel_consume().
uint32_t BeeChannel_peekReadable(BeeChannel *chan, void **buf1, void **buf2,
   uint32_t *len1, uint32_t *len2);
uint32_t BeeChannel_waitReadable(BeeChannel *chan, void **buf1, void **buf2,
   uint32_t *len1, uint32_t *len2);
void BeeChannel_consume(BeeChannel *chan, uint64_t len);
void BeeChannel_terminate(BeeChannel *chan);

static inline uint32_t BeeChannel_bytesWriteable(BeeChannel *chan)
{
   // This function only make sense assuming a single writer.
   // This is a quick hack -- we would probably want ringbuffer semantics
   // and not require mutex unless there are multiple readers or multiple
   // writers.
   uint32_t bytesWriteable;
   Mutex_lock(&chan->mutex);
   bytesWriteable = chan->capacity - (chan->write_cursor - chan->read_cursor);
   Mutex_unlock(&chan->mutex);
   return bytesWriteable;
}

#endif /*BEEGFS_BEECHANNEL_H_*/
