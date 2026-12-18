#include <common/app/log/LogContext.h>
#include <common/toolkit/StorageTk.h>
#include <common/toolkit/StringTk.h>
#include "System.h"

#include <mutex>

#include <sys/utsname.h>
#include <sys/syscall.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <pwd.h>
#include <grp.h>
#include <boost/format.hpp>

Mutex System::strerrorMutex;

uid_t System::savedEffectiveUID = geteuid();
gid_t System::savedEffectiveGID = getegid();


std::string System::getErrString()
{
   int errcode = errno;

   const std::lock_guard<Mutex> lock(strerrorMutex);

   return strerror(errcode);
}

std::string System::getErrString(int errcode)
{
   const std::lock_guard<Mutex> lock(strerrorMutex);

   return strerror(errcode);
}

std::string System::getHostname()
{
   struct utsname utsnameBuf;

   uname(&utsnameBuf);

   std::string hostname(utsnameBuf.nodename);

   return hostname;
}

int System::getNumOnlineCPUs()
{
   long confRes = sysconf(_SC_NPROCESSORS_ONLN);
   if(confRes <= 0)
      throw InvalidConfigException("Unable to query number of online CPUs via sysconf()");

   return confRes;
}

/**
 * Returns the number of numa nodes by reading /sys/devices/system/node/nodeXY.
 *
 * @return number of NUMA nodes; this has no error return value (to keep the calling code simple)
 * if an error occurs (e.g. the numa check path not exists) then this will return 1 and a warning
 * will be printed to log.
 */
int System::getNumNumaNodes()
{
   const char* logContext = "System (get number of NUMA nodes)";
   static bool errorLogged = false; // to avoid log spamming on error

   const char* path = "/sys/devices/system/node";
   const char* searchEntry = "node";
   size_t searchEntryStrLen = strlen(searchEntry);

   int numNumaNodes = 0;

   if(!StorageTk::pathExists(path) )
   {
      if(!errorLogged)
         LogContext(logContext).log(Log_WARNING,
            "NUMA node check path not found: " + std::string(path) + ". "
            "Assuming single NUMA node.");

      errorLogged = true;
      return 1;
   }

   StringList pathEntries; // path dir entries

   StorageTk::readCompleteDir(path, &pathEntries);

   for(StringListIter iter = pathEntries.begin(); iter != pathEntries.end(); iter++)
   {
      if(!strncmp(searchEntry, iter->c_str(), searchEntryStrLen) )
         numNumaNodes++; // found a numa node
   }

   if(!numNumaNodes)
   {
      if(!errorLogged)
         LogContext(logContext).log(Log_WARNING,
            "No NUMA nodes found in path: " + std::string(path) + ". "
            "Assuming single NUMA node.");

      errorLogged = true;
      return 1;
   }

   return numNumaNodes;
}

/**
 * Returns the CPU cores that belong to the given numa node.
 *
 * @param nodeNum number of the numa node (as seen in sys/devices/system/node/nodeXY).
 * @param outCpuSet will be initialized within this method.
 * @return number of CPU cores that belong to the given NUMA node (may be 0 if an error occurs, e.g.
 * NUMA core check path not exists).
 */
int System::getNumaCoresByNode(int nodeNum, cpu_set_t* outCpuSet)
{
   const char* logContext = "System (get NUMA cores by node)";
   static bool errorLogged = false; // to avoid log spamming on error

   std::string path = "/sys/devices/system/node/node" + StringTk::intToStr(nodeNum);
   const char* searchEntry = "cpu";
   size_t searchEntryStrLen = strlen(searchEntry);

   int numCores = 0; // detected number of cores for the given numa node

   CPU_ZERO(outCpuSet); // initialize the set

   if(!StorageTk::pathExists(path) )
   {
      if(!errorLogged)
         LogContext(logContext).log(Log_WARNING, "NUMA core check path not found: " + path);

      errorLogged = true;
      return 0;
   }

   StringList pathEntries; // path dir entries

   StorageTk::readCompleteDir(path.c_str(), &pathEntries);

   for(StringListIter iter = pathEntries.begin(); iter != pathEntries.end(); iter++)
   {
      if(!strncmp(searchEntry, iter->c_str(), searchEntryStrLen) )
      { // found a core for this numa node
         numCores++;

         std::string coreNumStr = std::string(iter->c_str() ).substr(searchEntryStrLen);

         // note: there are other entries that start with "cpu" as well, so we check for digits:
         if(coreNumStr.empty() || !isdigit(coreNumStr[0] ) )
            continue;

         int coreNum = StringTk::strToInt(coreNumStr);

         CPU_SET(coreNum, outCpuSet);
      }
   }

   if(!numCores)
   {
      if(!errorLogged)
         LogContext(logContext).log(Log_WARNING, "No cores found in path: " + path);

      errorLogged = true;
      return 0;
   }

   return numCores;
}

/**
 * Set affinity of current process to given NUMA zone.
 *
 * @param nodeNum zero-based
 */
bool System::bindToNumaNode(int nodeNum)
{
   const char* logContext = "PThread (start on NUMA node)";
   static bool errorLogged = false; // to avoid log spamming on error

   // init cpuSet with cores of give numa node

   cpu_set_t cpuSet;

   int numCores = System::getNumaCoresByNode(nodeNum, &cpuSet);
   if(!numCores)
   { // something went wrong with core retrieval, so fall back to running on all cores
      if(!errorLogged)
         LogContext(logContext).log(Log_WARNING,
            "Failed to detect CPU cores for NUMA zone. Falling back to allowing all cores. "
            "Failed zone: " + StringTk::intToStr(nodeNum) );

      errorLogged = true;
      return false;
   }

   int affinityRes = sched_setaffinity(getPID(), sizeof(cpuSet), &cpuSet);
   if(affinityRes)
   { // failed to set affinity
      if(!errorLogged)
         LogContext(logContext).log(Log_WARNING,
            "Failed to set process affinity to NUMA zone. "
            "Failed zone: " + StringTk::intToStr(nodeNum) + "; "
            "SysErr: " + System::getErrString() );

      errorLogged = true;
      return false;
   }

   return true;
}

/**
 * @return linux thread ID (this is not the POSIX thread ID!)
 */
pid_t System::getTID()
{ // note: gettid() man page says "use syscall()" for this
   return syscall(SYS_gettid);
}

/**
 * Increase the process limit for number of open file descriptors (also includes sockets etc).
 *
 * Note: This is increase only, so it will do nothing if the new limit is lower than the old one.
 *
 * @param outOldLimit may be NULL
 * @return false on error (and errno is set on error)
 */
bool System::incProcessFDLimit(uint64_t newLimit, uint64_t* outOldLimit)
{
   const char* logContext = "Increase process FD limit";

   struct rlimit oldRLimitData;

   int getLimitRes = getrlimit(RLIMIT_NOFILE, &oldRLimitData);
   if(getLimitRes == -1)
   {
      LogContext(logContext).log(Log_WARNING,
         std::string("Unable to get rlimit for number of files. SysErr: ") +
         System::getErrString() );

      if(outOldLimit)
         *outOldLimit = 0;

      return false;
   }
   else
   if(newLimit > oldRLimitData.rlim_cur)
   { // check current limit and raise if necessary
      struct rlimit newRLimitData = oldRLimitData;

      newRLimitData.rlim_cur = BEEGFS_MAX(newLimit, oldRLimitData.rlim_cur);
      newRLimitData.rlim_max = BEEGFS_MAX(newLimit, oldRLimitData.rlim_max);

      LOG_DEBUG(logContext, Log_SPAM,
         std::string("Setting rlimit for number of files... ") +
         std::string("soft old: ") + StringTk::uint64ToStr(oldRLimitData.rlim_cur) + "; " +
         std::string("soft new: ") + StringTk::uint64ToStr(newRLimitData.rlim_cur) + "; " +
         std::string("hard old: ") + StringTk::uint64ToStr(oldRLimitData.rlim_max) + "; " +
         std::string("hard new: ") + StringTk::uint64ToStr(newRLimitData.rlim_max) );

      if(outOldLimit)
         *outOldLimit = oldRLimitData.rlim_cur;

      int setLimitRes = setrlimit(RLIMIT_NOFILE, &newRLimitData);
      if(setLimitRes == -1)
         return false;
   }

   return true;
}

/*
 * Public method to get the device path for a file system mounted at mountpoint
 *
 * @param mountpoint the mountpoint to get the file system UUID for
 * @return string the device path for the device that holds the file system mounted at mountpoint
 */
 std::string System::getDevicePathFromMountpoint(std::string mountpoint) {
   // Find out device numbers of underlying device
   struct stat st;

   if (stat(mountpoint.c_str(), &st)) {
      throw InvalidConfigException("Could not stat mountpoint directory: " + mountpoint);
   }

   // look for the device path
   std::ifstream mountInfo("/proc/self/mountinfo");

   if (!mountInfo) {
      throw InvalidConfigException("Could not open /proc/self/mountinfo");
   }

   auto majmin_f = boost::format("%1%:%2%") % major(st.st_dev) % minor(st.st_dev);

   std::string line, device_path, device_majmin;
   while (std::getline(mountInfo, line)) {
      std::istringstream is(line);
      std::string dummy;
      is >> dummy >> dummy >> device_majmin >> dummy >> dummy >> dummy >> dummy >> dummy >> dummy >> device_path;

      if (majmin_f.str() == device_majmin)
         break;

      device_path = "";
   }

   if (device_path.empty()) {
      throw InvalidConfigException("Determined the underlying device for directory " + mountpoint + " is " + majmin_f.str() + " but could not find that device in /proc/self/mountinfo");
   }

   return device_path;
}


/*
 * set the UID and the GID for file-system access, the following file system access of the thread
 * will be done with the given user and group, this method must be called again with the previousUID
 * and previousGID to reset the UID and GID
 *
 * @param uid user ID to use for the file system operations which will be done after this method
 * @param gid group ID to use for the file system operations which will be done after this method
 * @param outPreviousUID the user ID which was used before this method was called (return value)
 * @param outPreviousGID the group ID which was used before this method was called (return value)
 */
void System::setFsIDs(unsigned uid, unsigned gid, unsigned *outPreviousUID,
   unsigned *outPreviousGID)
{
   *outPreviousUID = setfsuid(uid);
   *outPreviousGID = setfsgid(gid);
}

/**
 * Elevate the effective user and group FS ID to the saved (originally effective) user and group ID.
 *
 * Note: You probably want to call setFsIDs() when you are through with the privileged code part.
 */
void System::elevateUserAndGroupFsID(unsigned* outPreviousUID, unsigned* outPreviousGID)
{
   setFsIDs(savedEffectiveUID, savedEffectiveGID, outPreviousUID, outPreviousGID);
}
