#ifndef FSFILEINFO_H_
#define FSFILEINFO_H_

#include <common/Common.h>
#include <filesystem/FhgfsInode.h>
#include "FsObjectInfo.h"


#define FSFILEINFO_CACHE_HITS_INITIAL       (3) /* some cache-optimistic initial hits value */
#define FSFILEINFO_CACHE_HITS_THRESHOLD     (5) /* hits won't ever get higher than this number */
#define FSFILEINFO_CACHE_MISS_THRESHOLD     (-5) /* hits won't ever get lower than this number */
#define FSFILEINFO_CACHE_SLOWSTART_READLEN  (64*1024) /* smaller read-ahead for offset==0, e.g. if
                                                         some process looks only at file starts */


enum FileBufferType; // forward declaration
struct StripePattern; // forward declaration
struct FhgfsInode; // forward declaration
struct RemotingIOInfo; // forward declaration

struct FsFileInfo;
typedef struct FsFileInfo FsFileInfo;


void FsFileInfo_init(FsFileInfo* this, App* app, unsigned accessFlags,
   FileHandleType handleType);
FsFileInfo* FsFileInfo_construct(App* app, unsigned accessFlags, FileHandleType handleType);
void FsFileInfo_uninit(FsObjectInfo* this);

void FsFileInfo_incCacheHits(FsFileInfo* this);
void FsFileInfo_decCacheHits(FsFileInfo* this);

// getters & setters
unsigned FsFileInfo_getAccessFlags(FsFileInfo* this);
FileHandleType FsFileInfo_getHandleType(FsFileInfo* this);
void FsFileInfo_setAppending(FsFileInfo* this, bool appending);
bool FsFileInfo_getAppending(FsFileInfo* this);
ssize_t FsFileInfo_getCacheHits(FsFileInfo* this);
void FsFileInfo_setAllowCaching(FsFileInfo* this, bool allowCaching);
bool FsFileInfo_getAllowCaching(FsFileInfo* this);
void FsFileInfo_setLastReadOffset(FsFileInfo* this, loff_t lastReadOffset);
loff_t FsFileInfo_getLastReadOffset(FsFileInfo* this);
void FsFileInfo_setLastWriteOffset(FsFileInfo* this, loff_t lastWriteOffset);
loff_t FsFileInfo_getLastWriteOffset(FsFileInfo* this);
void FsFileInfo_getIOInfo(FsFileInfo* this, struct FhgfsInode* fhgfsInode,
   struct RemotingIOInfo* outIOInfo);
void FsFileInfo_setUsedEntryLocking(FsFileInfo* this);
bool FsFileInfo_getUsedEntryLocking(FsFileInfo* this);


#endif /*FSFILEINFO_H_*/
