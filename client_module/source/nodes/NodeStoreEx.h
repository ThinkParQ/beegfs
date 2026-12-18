#ifndef NODESTOREEX_H_
#define NODESTOREEX_H_

#include <app/log/Logger.h>
#include <app/App.h>
#include <common/toolkit/list/NumNodeIDList.h>
#include <common/toolkit/list/UInt16List.h>
#include <common/storage/EntryInfo.h>
#include <common/storage/StorageErrors.h>
#include <common/threading/Condition.h>
#include <common/threading/RWLock.h>
#include <common/toolkit/StringTk.h>
#include <common/nodes/Node.h>
#include <common/nodes/NodeList.h>
#include <common/nodes/NodeTree.h>
#include <common/nodes/TargetMapper.h>
#include <common/Common.h>
#include <linux/completion.h>
#include <linux/rwsem.h>


struct NodeStoreEx;
typedef struct NodeStoreEx NodeStoreEx;


void NodeStoreEx_init(NodeStoreEx* this, App* app, NodeType storeType);
NodeStoreEx* NodeStoreEx_construct(App* app, NodeType storeType);
void NodeStoreEx_uninit(NodeStoreEx* this);
void NodeStoreEx_destruct(NodeStoreEx* this);

bool NodeStoreEx_addOrUpdateNode(NodeStoreEx* this, Node** node);
Node* NodeStoreEx_referenceNode(NodeStoreEx* this, NumNodeID id);
Node* NodeStoreEx_referenceRootNode(NodeStoreEx* this, NodeOrGroup* rootID);
Node* NodeStoreEx_referenceNodeByTargetID(NodeStoreEx* this, uint16_t targetID,
   TargetMapper* targetMapper, FhgfsOpsErr* outErr);
bool NodeStoreEx_deleteNode(NodeStoreEx* this, NumNodeID nodeID);
unsigned NodeStoreEx_getSize(NodeStoreEx* this);

Node* NodeStoreEx_referenceFirstNode(NodeStoreEx* this);
Node* NodeStoreEx_referenceNextNode(NodeStoreEx* this, NumNodeID nodeID);
Node* NodeStoreEx_referenceNextNodeAndReleaseOld(NodeStoreEx* this, Node* oldNode);

NodeOrGroup NodeStoreEx_getRootOwner(NodeStoreEx* this);
bool NodeStoreEx_setRootOwner(NodeStoreEx* this, NodeOrGroup owner,
   bool ignoreExistingRoot);

bool NodeStoreEx_waitForFirstNode(NodeStoreEx* this, int waitTimeoutMS);

void NodeStoreEx_syncNodes(NodeStoreEx* this, NodeList* masterList, NumNodeIDList* outAddedIDs,
   NumNodeIDList* outRemovedIDs, Node* localNode);


void __NodeStoreEx_handleNodeVersion(NodeStoreEx* this, Node* node);


// getters & setters
static inline NodeType NodeStoreEx_getStoreType(NodeStoreEx* this);


/**
 * This is the corresponding class for NodeStoreServers in userspace.
 */
struct NodeStoreEx
{
   App* app;

   RWLock rwLock;
   struct completion* newNodeAppeared; /* signalled when nodes are added (NULL without waiters) */

   NodeTree nodeTree;

   NodeOrGroup _rootOwner;

   NodeType storeType; // will be applied to nodes on addOrUpdate()
};

NodeType NodeStoreEx_getStoreType(NodeStoreEx* this)
{
   return this->storeType;
}

#endif /*NODESTOREEX_H_*/
