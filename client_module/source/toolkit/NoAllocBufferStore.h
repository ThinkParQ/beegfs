#ifndef NOALLOCBUFFERSTORE_H_
#define NOALLOCBUFFERSTORE_H_

#include <common/threading/Mutex.h>
#include <common/threading/Condition.h>
#include <common/threading/Thread.h>
#include <common/Common.h>

/**
 * This BufferStore does not use any kind of memory allocation during its normal
 * operation. However, it does (de)allocate the requested number of buffers
 * during (de)initialization.
 */

struct NoAllocBufferStore;
typedef struct NoAllocBufferStore NoAllocBufferStore;

__must_check bool NoAllocBufferStore_init(NoAllocBufferStore* this, size_t numBufs,
   size_t bufSize);
NoAllocBufferStore* NoAllocBufferStore_construct(size_t numBufs, size_t bufSize);
void NoAllocBufferStore_uninit(NoAllocBufferStore* this);
void NoAllocBufferStore_destruct(NoAllocBufferStore* this);

char* NoAllocBufferStore_waitForBuf(NoAllocBufferStore* this);
char* NoAllocBufferStore_instantBuf(NoAllocBufferStore* this);
void NoAllocBufferStore_addBuf(NoAllocBufferStore* this, char* buf);

// getters & setters
size_t NoAllocBufferStore_getNumAvailable(NoAllocBufferStore* this);
size_t NoAllocBufferStore_getBufSize(NoAllocBufferStore* this);

#endif /*NOALLOCBUFFERSTORE_H_*/
