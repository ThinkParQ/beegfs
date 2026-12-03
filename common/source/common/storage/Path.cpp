#include "Path.h"

bool Path::isValidPathComponent(const std::string& component)
{
   if (component.empty() || component == "." || component == "..")
      return false;

   return component.find('/') == std::string::npos
       && component.find('\0') == std::string::npos;
}

bool Path::isValidRelativePath(const std::string& path)
{
   if (path.empty())
      return false;

   size_t start = 0;
   while (true)
   {
      const size_t slash = path.find('/', start);
      const size_t end = (slash == std::string::npos) ? path.size() : slash;

      if (!isValidPathComponent(path.substr(start, end - start) ) )
         return false;

      if (slash == std::string::npos)
         break;

      start = slash + 1;
   }

   return true;
}

bool Path::isNonEscapingPath(const std::string& path)
{
   if (!path.empty() && path[0] == '/')
      return false;

   if (path.find('\0') != std::string::npos)
      return false;

   size_t start = 0;
   while (true)
   {
      const size_t slash = path.find('/', start);
      const size_t end = (slash == std::string::npos) ? path.size() : slash;

      if (path.compare(start, end - start, "..") == 0)
         return false;

      if (slash == std::string::npos)
         return true;

      start = slash + 1;
   }
}
