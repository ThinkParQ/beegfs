#ifndef MIRRORBUDDYGROUPMAPPER_H_
#define MIRRORBUDDYGROUPMAPPER_H_

#include <app/config/Config.h>
#include <common/nodes/TargetMapper.h>
#include <common/nodes/MirrorBuddyGroup.h>
#include <common/threading/RWLock.h>
#include <common/toolkit/list/UInt16ListIter.h>
#include <common/toolkit/StringTk.h>
#include <common/storage/StorageErrors.h>

struct MirrorBuddyGroupMapper;
typedef struct MirrorBuddyGroupMapper MirrorBuddyGroupMapper;

void MirrorBuddyGroupMapper_init(MirrorBuddyGroupMapper* this);
MirrorBuddyGroupMapper* MirrorBuddyGroupMapper_construct(void);
void MirrorBuddyGroupMapper_uninit(MirrorBuddyGroupMapper* this);
void MirrorBuddyGroupMapper_destruct(MirrorBuddyGroupMapper* this);

uint16_t MirrorBuddyGroupMapper_getPrimaryTargetID(MirrorBuddyGroupMapper* this,
   uint16_t mirrorBuddyGroupID);
uint16_t MirrorBuddyGroupMapper_getSecondaryTargetID(MirrorBuddyGroupMapper* this,
   uint16_t mirrorBuddyGroupID);
int MirrorBuddyGroupMapper_acquireSequenceNumber(MirrorBuddyGroupMapper* this,
   uint16_t mirrorBuddyGroupID, uint64_t* seqNo, uint64_t* finishedSeqNo, bool* isSelective,
   struct BuddySequenceNumber** handle, struct MirrorBuddyGroup** group);

void MirrorBuddyGroupMapper_syncGroups(MirrorBuddyGroupMapper* this,
   Config* config, struct list_head* groups);
FhgfsOpsErr MirrorBuddyGroupMapper_addGroup(MirrorBuddyGroupMapper* this,
   Config* config, TargetMapper* targetMapper, uint16_t buddyGroupID, uint16_t primaryTargetID,
   uint16_t secondaryTargetID, bool allowUpdate);

uint16_t MirrorBuddyGroupMapper_getBuddyGroupID(MirrorBuddyGroupMapper* this,
   uint16_t targetID);
uint16_t __MirrorBuddyGroupMapper_getBuddyGroupIDUnlocked(MirrorBuddyGroupMapper* this,
   uint16_t targetID);
void __MirrorBuddyGroupMapper_syncGroupsUnlocked(MirrorBuddyGroupMapper* this,
   Config* config, struct list_head* groups);

struct MirrorBuddyGroupMapper
{
   // friend class TargetStateStore; // for atomic update of state change plus mirror group switch

   RWLock rwlock;
   struct rb_root mirrorBuddyGroups; /* struct MirrorBuddyGroup */
};

#endif /* MIRRORBUDDYGROUPMAPPER_H_ */
