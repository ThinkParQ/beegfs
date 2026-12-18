#ifndef MGMTNODEEX_H_
#define MGMTNODEEX_H_

#include <common/nodes/Node.h>
#include <common/Common.h>

class MgmtNodeEx : public Node
{
   public:
      MgmtNodeEx(std::string nodeID, NumNodeID nodeNumID,  unsigned short portUDP,
            unsigned short portTCP, NicAddressList& nicList);
};

#endif /*MGMTNODEEX_H_*/
