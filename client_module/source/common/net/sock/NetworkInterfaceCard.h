#ifndef NETWORKINTERFACECARD_H_
#define NETWORKINTERFACECARD_H_

#include <common/Common.h>
#include <common/toolkit/StringTk.h>
#include <common/toolkit/NicAddressFilter.h>
#include <common/net/sock/NicAddress.h>
#include <common/net/sock/NicAddressList.h>
#include <common/net/sock/NicAddressListIter.h>

void NIC_findAll(NicAddressFilter *nicAddressFilter, bool useRDMA, bool onlyRDMA, int domain,
   NicAddressList* outList);

const char* NIC_nicTypeToString(NicAddrType_t nicType);
char* NIC_nicAddrToString(NicAddress* nicAddr);

bool NIC_supportsRDMA(NicAddressList* nicList);
void NIC_supportedCapabilities(NicAddressList* nicList,
   NicListCapabilities* outCapabilities);

#endif /*NETWORKINTERFACECARD_H_*/
