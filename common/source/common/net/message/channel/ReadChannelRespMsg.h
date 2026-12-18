#pragma once

#include <common/net/message/NetMessage.h>
#include <common/net/message/channel/ReadChannelMsg.h>
#include <common/Common.h>
#include <common/app/log/LogContext.h>

#include <components/InvalWatch.h>

enum
{
   ReadChannel_InvalidReadPos        = 1 << 0,
   ReadChannel_QueueOverflow         = 1 << 1,
   ReadChannel_Disabled              = 1 << 2,
   ReadChannel_Unavailable           = 1 << 3,
   ReadChannel_ResyncNeeded          = 1 << 4,
};

// Budget for the *entire* serialized response: the 40-byte message header, the three
// fixed uint32 fields (error_flags, end_pos, bytes_read) and the byte payload
// must all fit within this. Must stay within the messaging limits on BOTH sides:
//   - the worker buffer (WORKER_BUF*_SIZE by default), and
//   - the meta send buffer  = tuneWorkerBufSize (default 1 MB), and
//   - the client recv buffer = tuneMsgBufSize (default 1 MB, pooled msgBufStore).
// MUST be kept in sync with the client-side ReadChannelRespMsg.h.
#define READCHANNEL_MAX_RESP_BYTES    (512 * 1024)
#define READCHANNEL_PAYLOAD_OVERHEAD  (NETMSG_HEADER_LENGTH + 3 * sizeof(uint32_t))
#define READCHANNEL_MAX_PAYLOAD_BYTES \
   (READCHANNEL_MAX_RESP_BYTES - READCHANNEL_PAYLOAD_OVERHEAD)

struct RawBlockDeser
{
   void *ptr;
   size_t size;

   RawBlockDeser(void *ptr, size_t size) : ptr(ptr), size(size) {}

   friend Serializer& operator%(Serializer& ser, RawBlockDeser const& obj)
   {
      ser.putBlock(obj.ptr, obj.size);
      return ser;
   }
   friend Deserializer& operator%(Deserializer& deser, RawBlockDeser const& obj)
   {
      deser.getBlock(obj.ptr, obj.size);
      return deser;
   }
};

class ReadChannelRespMsg : public NetMessageSerdes<ReadChannelRespMsg>
{
   public:
      Watcher *watcher;
      ReadChannelRequest request;

      ReadChannelRespMsg(Watcher *watcher, ReadChannelRequest request) :
         BaseType(NETMSGTYPE_ReadChannelResp), watcher(watcher), request(request)
      {
         // note, due to current code organization we accept NULL watcher and handle that later.
      }

      template<typename This, typename Ctx>
      static void serialize(This obj, Ctx& ctx)
      {
         // Size the payload so that the full message (header + fixed fields + payload)
         // stays within READCHANNEL_MAX_RESP_BYTES (512 KB) and can never overflow the
         // 1 MB network buffer. we could avoid heap allocations but let's save some lines
         // of code for now.
         std::vector<uint8_t> buffer;
         buffer.resize(READCHANNEL_MAX_PAYLOAD_BYTES);
         uint32_t error_flags = 0;

         InvalidationReadRequest irreq = {};
         irreq.watcher = obj->watcher;
         irreq.buffer = buffer.data();
         irreq.bufferSize = std::min<uint32_t>(buffer.size(), obj->request.readSize);
         irreq.readPos = obj->request.readPos;
         irreq.resync = obj->request.resync;
         irreq.waitMicrosecondsNonEmpty = 1000000ul;
         irreq.waitMicrosecondsFillBuffer = 5000;

         InvalidationReadResult result = {};
         read_invalidations(&irreq, &result);

         if (result.invalid_read_pos)
         {
            LogContext("ReadChannel").log(Log_ERR, "Invalid read pos in channel read request");
            error_flags |= ReadChannel_InvalidReadPos;
         }
         if (result.queue_overflow)
         {
            LogContext("ReadChannel").log(Log_WARNING, "Client lost sync: channel queue overflowed");
            error_flags |= ReadChannel_QueueOverflow;
         }
         if (result.disabled)
         {
            error_flags |= ReadChannel_Disabled;
         }
         if (result.unavailable)
         {
            error_flags |= ReadChannel_Unavailable;
         }
         if (result.resync_needed)
         {
            LogContext("ReadChannel").log(Log_NOTICE, "Reader lost sync");
            error_flags |= ReadChannel_ResyncNeeded;
         }

         uint32_t end_pos = result.end_pos;

         ctx % error_flags;
         ctx % end_pos;
         ctx % result.bytes_read;
         ctx % RawBlockDeser(buffer.data(), result.bytes_read);
      }
};
