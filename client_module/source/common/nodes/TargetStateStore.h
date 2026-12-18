#ifndef TARGETSTATESTORE_H_
#define TARGETSTATESTORE_H_

#include <app/App.h>
#include <common/Common.h>
#include <common/Types.h>
#include <common/nodes/MirrorBuddyGroupMapper.h>
#include <common/threading/RWLock.h>
#include <common/toolkit/StringTk.h>
#include <common/toolkit/list/UInt8ListIter.h>
#include <common/toolkit/list/UInt16ListIter.h>

struct TargetStateStore;
typedef struct TargetStateStore TargetStateStore;

void TargetStateStore_init(TargetStateStore* this);
TargetStateStore* TargetStateStore_construct(void);
void TargetStateStore_uninit(TargetStateStore* this);
void TargetStateStore_destruct(TargetStateStore* this);

void TargetStateStore_syncStatesAndGroupsFromLists(TargetStateStore* this, Config* config,
   MirrorBuddyGroupMapper* buddyGroups, struct list_head* states, struct list_head* groups);
void TargetStateStore_getStatesAsLists(TargetStateStore* this, UInt16List* outTargetIDs,
   UInt8List* outReachabilityStates, UInt8List* outConsistencyStates);
const char* TargetStateStore_reachabilityStateToStr(TargetReachabilityState state);
const char* TargetStateStore_consistencyStateToStr(TargetConsistencyState state);
bool TargetStateStore_setAllStates(TargetStateStore* this,
   TargetReachabilityState state);

void __TargetStateStore_syncStatesUnlocked(TargetStateStore* this, struct list_head* states);

bool TargetStateStore_getState(TargetStateStore* this, uint16_t targetID,
   CombinedTargetState* state);

struct TargetStateStore
{
   RWLock rwlock;
   struct rb_root states; /* struct TargetStateInfo */
};

#endif /* TARGETSTATESTORE_H_ */
