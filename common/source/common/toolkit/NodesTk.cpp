#include <common/net/message/control/AuthenticateChannelMsg.h>
#include <common/net/message/nodes/GetMirrorBuddyGroupsMsg.h>
#include <common/net/message/nodes/GetMirrorBuddyGroupsRespMsg.h>
#include <common/net/message/nodes/GetNodesMsg.h>
#include <common/net/message/nodes/GetNodesRespMsg.h>
#include <common/net/message/nodes/GetStatesAndBuddyGroupsMsg.h>
#include <common/net/message/nodes/GetStatesAndBuddyGroupsRespMsg.h>
#include <common/net/message/nodes/GetTargetMappingsMsg.h>
#include <common/net/message/nodes/GetTargetMappingsRespMsg.h>
#include <common/net/message/nodes/GetTargetStatesMsg.h>
#include <common/net/message/nodes/GetTargetStatesRespMsg.h>
#include <common/net/message/nodes/HeartbeatRequestMsg.h>
#include <common/net/message/nodes/HeartbeatMsg.h>
#include <common/net/message/nodes/storagepools/GetStoragePoolsMsg.h>
#include <common/net/message/nodes/storagepools/GetStoragePoolsRespMsg.h>
#include <common/threading/PThread.h>
#include <common/toolkit/MessagingTk.h>
#include <common/toolkit/Random.h>
#include <exception>
#include <sys/socket.h>
#include "NodesTk.h"
#include "common/net/sock/IPAddress.h"

#define NODESTK_REQUEST_NODE_INFO_TIMEOUT_MS 3000

/**
 * Request the mgmt node info via TCP and add the mgmt node to the management nodes store.
 *
 * @param currentThread the calling thread (used to catch self-terminate order, may be NULL)
 * @param hostname hostname of mgmtd service
 * @param port tcp port of mgmtd service
 * @param timeoutMS 0 for infinite
 * @param nameResolutionRetries number of times to try resolving the hostname of the
 *                              management node. 0 for infinite.
 * @return true if mgmt node was added, false if cancelled because of termination order, timeout
 *    or name resolution failure
 */
bool NodesTk::waitForMgmtNode(PThread* currentThread, NodeStoreServers* mgmtNodes,
   const std::string& hostname, uint16_t port, uint64_t connAuthHash,
   AbstractNetMessageFactory* netMessageFactory, const NicAddressList& localNicList,
   unsigned timeoutMS, unsigned nameResolutionRetries)
{
   const int waitSleepMS = 750;
   Time startTime;
   Time lastRetryTime;
   unsigned nextRetryDelayMS = 0;
   bool requestFailureLogged = false;

   while(!currentThread || !currentThread->getSelfTerminate() )
   {
      if(lastRetryTime.elapsedMS() >= nextRetryDelayMS)
      { // time to send request again
         std::shared_ptr<Node> node;

         try
         {
            const auto addr = IPAddress::resolve(hostname);
            node = requestNodeInfo(SocketAddress(addr, port), connAuthHash,
               netMessageFactory, NODETYPE_Mgmt, NODESTK_REQUEST_NODE_INFO_TIMEOUT_MS);
         }
         catch (const SocketException& e)
         {
            if (!requestFailureLogged)
            {
               LOG(COMMUNICATION, WARNING, "Failed to request mgmt node info.", hostname,
                  e.what());
               requestFailureLogged = true;
            }
            else
               LOG(COMMUNICATION, DEBUG, "Failed to request mgmt node info.", hostname, e.what());
         }
         catch (const std::exception& e)
         {
            LOG(COMMUNICATION, ERR, "Failed to resolve hostname.", hostname, e.what());
            if (nameResolutionRetries != 0 && --nameResolutionRetries == 0)
               break;
         }

         if (node)
         {
            NicAddressList localNicListCopy(localNicList);
            NicListCapabilities localNicCaps;

            NetworkInterfaceCard::supportedCapabilities(&localNicListCopy, &localNicCaps);
            node->getConnPool()->setLocalNicList(localNicListCopy, localNicCaps);

            mgmtNodes->addOrUpdateNode(std::move(node));
            return true;
         }

         lastRetryTime.setToNow();
         nextRetryDelayMS = getRetryDelayMS(startTime.elapsedMS() );
      }

      if(timeoutMS && (startTime.elapsedMS() >= timeoutMS) )
         break; // caller-given timeout expired

      if (currentThread)
         currentThread->waitForSelfTerminateOrder(waitSleepMS);
      else
         ::usleep(waitSleepMS * 1000);
   }

   return false;
}

std::shared_ptr<Node> NodesTk::requestNodeInfo(const SocketAddress& addr,
   uint64_t connAuthHash, AbstractNetMessageFactory* netMessageFactory, NodeType nodeType,
   int timeoutMS)
{
   StandardSocket socket(SOCK_STREAM);
   socket.connect(addr);

   if (connAuthHash)
   {
      AuthenticateChannelMsg msg(connAuthHash);
      auto msgBuf = MessagingTk::createMsgVec(msg);
      socket.send(&msgBuf[0], msgBuf.size(), 0);
   }

   {
      HeartbeatRequestMsg msg;
      auto msgBuf = MessagingTk::createMsgVec(msg);
      socket.send(&msgBuf[0], msgBuf.size(), 0);
   }

   auto respBuf = MessagingTk::recvMsgBufT(socket, timeoutMS);
   if (respBuf.empty())
      return nullptr;

   auto respMsg = netMessageFactory->createFromBuf(std::move(respBuf));
   if (respMsg->getMsgType() != NETMSGTYPE_Heartbeat)
      return nullptr;

   auto& hb = static_cast<HeartbeatMsg&>(*respMsg.get());
   if (hb.getNodeType() != nodeType)
      return nullptr;

   return std::make_shared<Node>(hb.getNodeType(), hb.getNodeID(), hb.getNodeNumID(),
      hb.getPortUDP(), hb.getPortTCP(), hb.getNicList());
}

/**
 * @param hostname hostname of node
 * @param port tcp port of node
 * @param timeoutMS -1 for infinite
 */
std::shared_ptr<Node> NodesTk::downloadNodeInfo(const std::string& hostname,
   uint16_t port, uint64_t connAuthHash, AbstractNetMessageFactory* netMessageFactory,
   NodeType nodeType, int timeoutMS)
{
   const Time started;

   const int attemptTimeoutMS = timeoutMS < 0
      ? NODESTK_REQUEST_NODE_INFO_TIMEOUT_MS
      : std::min(NODESTK_REQUEST_NODE_INFO_TIMEOUT_MS, timeoutMS);

   while (timeoutMS < 0 || started.elapsedMS() < (unsigned) timeoutMS)
   {
      try
      {
         const auto addr = IPAddress::resolve(hostname);

         return requestNodeInfo(SocketAddress(addr, port), connAuthHash, netMessageFactory,
            nodeType, attemptTimeoutMS);
      }
      catch (const std::exception& e)
      {
         // ignore error, try again until timeout elapses. sleep for a bit to avoid busy-looping
         // when connect returns immediatly.
         ::usleep(100 * 1000);
      }
   }

   return nullptr;
}

/**
 * Downloads node list from given sourceNode.
 *
 * Note: If you intend to connect to these nodes, you probably want to call
 * NodesTk::applyLocalNicListToList() on the result list before connecting.
 *
 * @param sourceNode the node from which node you want to download
 * @param nodeType which type of node list you want to download
 * @param outNodeList caller is responsible for the deletion of the received nodes
 * @param outRootNumID numeric ID of root mds, may be NULL if caller is not interested
 * @param outRootIsBuddyMirrored is root directory on mds buddy mirrored, may be NULL if caller is
 * not interested
 * @return true if download successful
 */
bool NodesTk::downloadNodes(Node& sourceNode, NodeType nodeType, std::vector<NodeHandle>& outNodes,
   bool silenceLog, NumNodeID* outRootNumID, bool* outRootIsBuddyMirrored)
{
   GetNodesMsg msg(nodeType);
   RequestResponseArgs rrArgs(&sourceNode, &msg, NETMSGTYPE_GetNodesResp);

#ifndef BEEGFS_DEBUG
   if (silenceLog)
      rrArgs.logFlags |= REQUESTRESPONSEARGS_LOGFLAG_CONNESTABLISHFAILED
                       | REQUESTRESPONSEARGS_LOGFLAG_RETRY;
#endif // BEEGFS_DEBUG

   // connect & communicate
   bool commRes = MessagingTk::requestResponse(&rrArgs);
   if(!commRes)
      return false;

   // handle result
   GetNodesRespMsg* respMsgCast = static_cast<GetNodesRespMsg*>(rrArgs.outRespMsg.get());

   respMsgCast->getNodeList().swap(outNodes);

   if(outRootNumID)
      *outRootNumID = respMsgCast->getRootNumID();

   if(outRootIsBuddyMirrored)
      *outRootIsBuddyMirrored = respMsgCast->getRootIsBuddyMirrored();

   return true;
}

/**
 * Downloads target mappings from given sourceNode.
 *
 * @param sourceNode     - the node to query about targets (usually management)
 * @return true if download successful
 */
std::pair<bool, TargetMap> NodesTk::downloadTargetMappings(const Node& sourceNode, bool silenceLog)
{
   GetTargetMappingsMsg msg;
   RequestResponseArgs rrArgs(&sourceNode, &msg, NETMSGTYPE_GetTargetMappingsResp);

#ifndef BEEGFS_DEBUG
   if (silenceLog)
      rrArgs.logFlags |= REQUESTRESPONSEARGS_LOGFLAG_CONNESTABLISHFAILED
                       | REQUESTRESPONSEARGS_LOGFLAG_RETRY;
#endif // BEEGFS_DEBUG

   // connect & communicate
   bool commRes = MessagingTk::requestResponse(&rrArgs);
   if(!commRes)
      return {false, {}};

   // handle result
   GetTargetMappingsRespMsg* respMsgCast =
      static_cast<GetTargetMappingsRespMsg*>(rrArgs.outRespMsg.get());

   return {true, respMsgCast->releaseMappings()};
}

/*
 * note: outBuddyGroupIDs, outPrimaryTargetIDs and outSecondaryTargetIDs match 1:1
 *
 * @param nodeType the type of group to download.
 */
bool NodesTk::downloadMirrorBuddyGroups(const Node& sourceNode, NodeType nodeType,
   UInt16List* outBuddyGroupIDs, UInt16List* outPrimaryTargetIDs, UInt16List* outSecondaryTargetIDs,
   bool silenceLog)
{
   GetMirrorBuddyGroupsMsg msg(nodeType);
   RequestResponseArgs rrArgs(&sourceNode, &msg, NETMSGTYPE_GetMirrorBuddyGroupsResp);

#ifndef BEEGFS_DEBUG
   if (silenceLog)
      rrArgs.logFlags |= REQUESTRESPONSEARGS_LOGFLAG_CONNESTABLISHFAILED
                       | REQUESTRESPONSEARGS_LOGFLAG_RETRY;
#endif // BEEGFS_DEBUG

   // connect & communicate
   bool commRes = MessagingTk::requestResponse(&rrArgs);
   if(!commRes)
      return false;

   // handle result
   GetMirrorBuddyGroupsRespMsg* respMsgCast =
      static_cast<GetMirrorBuddyGroupsRespMsg*>(rrArgs.outRespMsg.get());

   respMsgCast->getBuddyGroupIDs().swap(*outBuddyGroupIDs);
   respMsgCast->getPrimaryTargetIDs().swap(*outPrimaryTargetIDs);
   respMsgCast->getSecondaryTargetIDs().swap(*outSecondaryTargetIDs);

   return true;
}

/*
 * note: outTargetIDs, outReachabilityStates and outConsistencyStates match 1:1
 *
 * @param nodeType the type of states which should be downloaded (meta, storage).
 */
bool NodesTk::downloadTargetStates(Node& sourceNode, NodeType nodeType, UInt16List* outTargetIDs,
   UInt8List* outReachabilityStates, UInt8List* outConsistencyStates, bool silenceLog)
{
   GetTargetStatesMsg msg(nodeType);
   RequestResponseArgs rrArgs(&sourceNode, &msg, NETMSGTYPE_GetTargetStatesResp);

#ifndef BEEGFS_DEBUG
   if (silenceLog)
      rrArgs.logFlags |= REQUESTRESPONSEARGS_LOGFLAG_CONNESTABLISHFAILED
                       | REQUESTRESPONSEARGS_LOGFLAG_RETRY;
#endif // BEEGFS_DEBUG

   bool commRes;

   // connect & communicate
   commRes = MessagingTk::requestResponse(&rrArgs);
   if(!commRes)
      return false;

   // handle result
   auto* respMsgCast = static_cast<GetTargetStatesRespMsg*>(rrArgs.outRespMsg.get());

   if (outTargetIDs)
      respMsgCast->getTargetIDs().swap(*outTargetIDs);

   if (outReachabilityStates)
      respMsgCast->getReachabilityStates().swap(*outReachabilityStates);

   if (outConsistencyStates)
      respMsgCast->getConsistencyStates().swap(*outConsistencyStates);

   return true;
}

/**
 * Note: outBuddyGroupIDs, outPrimaryTargetIDs, and outSecondaryTargetIDs match 1:1;
 *       outTargetIDs and outTargetStates match 1:1.
 */
bool NodesTk::downloadStatesAndBuddyGroups(Node& sourceNode, NodeType nodeType,
   MirrorBuddyGroupMap& outBuddyGroups, TargetStateMap& outStates, bool silenceLog)
{
   GetStatesAndBuddyGroupsMsg msg(nodeType);
   RequestResponseArgs rrArgs(&sourceNode, &msg, NETMSGTYPE_GetStatesAndBuddyGroupsResp);

#ifndef BEEGFS_DEBUG
   if (silenceLog)
      rrArgs.logFlags |= REQUESTRESPONSEARGS_LOGFLAG_CONNESTABLISHFAILED
                       | REQUESTRESPONSEARGS_LOGFLAG_RETRY;
#endif // BEEGFS_DEBUG

   bool commRes;

   // connect & communicate
   commRes = MessagingTk::requestResponse(&rrArgs);

   if (!commRes)
      return false;

   // handle result
   auto* respMsgCast = static_cast<GetStatesAndBuddyGroupsRespMsg*>(rrArgs.outRespMsg.get());

   outBuddyGroups = respMsgCast->releaseGroups();
   outStates = respMsgCast->releaseStates();

   return true;
}

bool NodesTk::downloadStoragePools(Node& sourceNode, StoragePoolPtrVec& outStoragePools,
   bool silenceLog)
{
   GetStoragePoolsMsg msg;
   RequestResponseArgs rrArgs(&sourceNode, &msg, NETMSGTYPE_GetStoragePoolsResp);

#ifndef BEEGFS_DEBUG
   if (silenceLog)
      rrArgs.logFlags |= REQUESTRESPONSEARGS_LOGFLAG_CONNESTABLISHFAILED
                       | REQUESTRESPONSEARGS_LOGFLAG_RETRY;
#endif // BEEGFS_DEBUG

   // connect & communicate
   bool commRes = MessagingTk::requestResponse(&rrArgs);
   if(!commRes)
      return false;

   // handle result
   const auto respMsgCast = static_cast<const GetStoragePoolsRespMsg*>(rrArgs.outRespMsg.get());
   StoragePoolPtrVec& storagePools = respMsgCast->getStoragePools();

   storagePools.swap(outStoragePools);

   return true;
}

/**
 * Node: This is probably only useful in very rare cases, because normally you would want to
 *    use NodeStore::syncNodes() instead of this add-only method.
 *
 * @param nodeList All the nodes will belong to the store afterwards, so don't use them anymore
 * after calling this method.
 */
void NodesTk::moveNodesFromListToStore(std::vector<NodeHandle>& nodes, AbstractNodeStore* nodeStore)
{
   for (auto iter = nodes.begin(); iter != nodes.end(); iter++)
      nodeStore->addOrUpdateNode(*iter);

   nodes.clear();
}

/**
 * Note: Useful if you got the list e.g. via downloadNodes(), because that doesn't set the
 * localNicList and localNicCaps.
 * Note: Make sure you didn't use the connPools of the nodes before calling this.
 */
void NodesTk::applyLocalNicListToList(Node& localNode, const std::vector<NodeHandle>& nodes)
{
   // set local nic capabilities
   NicAddressList localNicList(localNode.getNicList() );
   NicListCapabilities localNicCaps;
   NetworkInterfaceCard::supportedCapabilities(&localNicList, &localNicCaps);
   applyLocalNicListToList(localNicList, localNicCaps, nodes);
}

/**
 * Note: Useful if you got the list e.g. via downloadNodes(), because that doesn't set the
 * localNicList and localNicCaps.
 * Note: Make sure you didn't use the connPools of the nodes before calling this.
 */
void NodesTk::applyLocalNicListToList(const NicAddressList& localNicList,
   const NicListCapabilities& localNicCaps, const std::vector<NodeHandle>& nodes)
{
   // set local nic capabilities
   for (auto& node : nodes)
   {
      node->getConnPool()->setLocalNicList(localNicList, localNicCaps);
   }
}

/**
 * Returns the timeout to wait before the next (communication) retry based on the time that the
 * caller already spent waiting for a reply.
 * This provides a convenient way to get increasing timeouts between retries.
 *
 * @param elapsedMS the time that the caller already waited for a reply, including all previous
 * retries.
 * @return number of milliseconds to wait before the next retry.
 */
unsigned NodesTk::getRetryDelayMS(int elapsedMS)
{
   if(elapsedMS < 1000*3)
   {
      return 1000*1 + Random().getNextInRange(-100, 100);
   }
   else
   if(elapsedMS < 1000*10)
   {
      return 1000*2;
   }
   else
   if(elapsedMS < 1000*30)
   {
      return 1000*5;
   }
   else
   if(elapsedMS < 1000*60)
   {
      return 1000*7;
   }
   else
   if(elapsedMS < 1000*300)
   {
      return 1000*10;
   }
   else
   {
      return 1000*30 + Random().getNextInRange(-2000, 2000);
   }
}
