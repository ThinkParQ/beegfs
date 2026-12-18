#ifndef INVALREADER_H_
#define INVALREADER_H_

#include <app/config/Config.h>
#include <nodes/NodeStoreEx.h>
#include <common/net/message/channel/ReadChannelRespMsg.h>

typedef struct InvalReader InvalReader;
typedef struct InvalReaderPerMeta InvalReaderPerMeta;
typedef struct BeeCacheSession BeeCacheSession;
typedef struct CacheRegistry CacheRegistry;

void InvalReader_construct(App* app);
void InvalReader_destruct(InvalReader* inval);
void InvalReader_terminate(InvalReader* inval);
void InvalReader_updateMetaNodes(InvalReader* inval, NumNodeIDList* added, NumNodeIDList* removed);
void InvalReader_startMetaThread(InvalReader* inval, NumNodeID nodeId);
void InvalReader_stopMetaThread(InvalReader* inval, NumNodeID nodeId);

// Returns the current session object, which can be invalid.
BeeCacheSession *InvalReader_getCurrentSession(InvalReaderPerMeta *im);
// Lookup InvalReaderPerMeta and call InvalReader_getCurrentSession()
BeeCacheSession *BeeCacheSession_getForNode(InvalReader *inval, NumNodeID nodeId);
void BeeCacheSession_get(BeeCacheSession *bcs);
void BeeCacheSession_put(BeeCacheSession *bcs);
bool BeeCacheSession_checkValid(BeeCacheSession *bcs);
bool BeeCacheSession_hubIsValid(BeeCacheSession *bcs);
uint64_t BeeCacheSession_getEpoch(BeeCacheSession *bcs);
// Snapshot to take before sending a subscribing RPC. A session whose epoch is greater was
// created after the snapshot, so the reply can't belong to it.
uint64_t BeeCacheSession_currentEpoch(void);

// Returns the CacheRegistry belonging to the per-meta reader for `nodeID`,
// or NULL if none exists yet.
CacheRegistry *InvalReader_getCacheRegistryForNode(InvalReader *inval, NumNodeID nodeID);

// Returns the session currently stored in the hub, but only if it is a newer
// one (i.e. not bcs itself). Returns NULL if bcs is already the newest session.
// A non-null return value must be dropped with BeeCacheSession_put().
BeeCacheSession *BeeCacheSession_getNewerSession(BeeCacheSession *bcs);

// Tells meta: watch `cacheId` for me; I hold data as of `version`. Meta
// invalidates it immediately if the target has moved past that.
bool BeeCacheSession_subscribe(BeeCacheSession *bcs, CacheId cacheId, uint64_t version);


#endif /*INVALREADER_H_*/
