#pragma once

#include <common/Common.h>
#include <common/toolkit/StorageTk.h>
#include <common/app/config/InvalidConfigException.h>



class MapTk
{
   public:
      static void addLineToStringMap(std::string line, StringMap* outMap);
      static void loadStringMapFromFile(const char* filename, StringMap* outMap);

   private:
      MapTk() {}

   public:
      // inliners
      static void stringMapRedefine(std::string keyStr, std::string valueStr, StringMap* outMap)
      {
         outMap->erase(keyStr);

         outMap->insert(StringMapVal(keyStr, valueStr) );
      }

};

