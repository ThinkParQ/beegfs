#include "MapTk.h"

#include <fstream>
#include <sys/stat.h>

/**
 * Splits a line into param and value (divided by the '='-char) and adds it to
 * the map.
 */
void MapTk::addLineToStringMap(std::string line, StringMap* outMap)
{
   std::string::size_type divPos = line.find_first_of("=", 0);

   if(divPos == std::string::npos)
   {
      stringMapRedefine(StringTk::trim(line), "", outMap);
      return;
   }

   std::string param = line.substr(0, divPos);
   std::string value = line.substr(divPos + 1);

   stringMapRedefine(StringTk::trim(param), StringTk::trim(value), outMap);
}

void MapTk::loadStringMapFromFile(const char* filename, StringMap* outMap)
{
   std::ifstream fis(filename);
   if(!fis.is_open() || fis.fail() )
   {
      throw InvalidConfigException(
         std::string("Failed to load map file: ") + filename);
   }

   while(!fis.eof() && !fis.fail() )
   {
      std::string line;

      std::getline(fis, line);
      std::string trimmedLine = StringTk::trim(line);
      if(trimmedLine.length() && (trimmedLine[0] != STORAGETK_FILE_COMMENT_CHAR) )
         addLineToStringMap(trimmedLine, outMap);
   }

   fis.close();
}
