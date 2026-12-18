#include "QuotaData.h"

void QuotaData::quotaDataMapToString(const QuotaDataMap& map, QuotaDataType quotaDataType,
   std::ostringstream* outStream)
{
   std::string quotaDataTypeStr;

   if(quotaDataType == QuotaDataType_USER)
      quotaDataTypeStr = "user";
   else
   if(quotaDataType == QuotaDataType_GROUP)
      quotaDataTypeStr = "group";


   *outStream << map.size() << " used quota for " << quotaDataTypeStr << " IDs: " << std::endl;

   for(const auto& el : map)
      *outStream << "ID: " << el.second.getID()
                << " size: " << el.second.getSize()
                << " inodes: " << el.second.getInodes()
                << std::endl;
}

void QuotaData::quotaDataEntriesToString(const QuotaDataMap& map, std::ostringstream* outStream)
{
   for(const auto& el : map)
      *outStream << "ID: " << el.second.getID()
                << " size: " << el.second.getSize()
                << " inodes: " << el.second.getInodes()
                << std::endl;
}
