#include "TestConfig.h"

void TestConfig::SetUp()
{
   emptyConfigFile = DUMMY_EMPTY_CONFIG_FILE;
   this->dummyConfigFile = DUMMY_NOEXIST_CONFIG_FILE;
}

void TestConfig::TearDown()
{
   // delete generated config file
   if ( StorageTk::pathExists(this->emptyConfigFile) )
   {
      // return value of remove is ignored now
      remove(this->emptyConfigFile.c_str());
   }
}

/**
 * Smoke-test that the shipped default client config template parses into a Config.
 *
 * beegfs-fsck reuses the BeeGFS client config, so the file under test is the packaged
 * dist/etc/beegfs-client.conf (CMake copies it next to the test binary). This guards against a
 * malformed template - a bad value or key would make Config construction throw here.
 *
 * The config is loaded with connection authentication disabled: constructing a Config as root
 * otherwise reads the connAuthFile the template references (/etc/beegfs/conn.auth), which is not
 * part of the fixture. Disabling it keeps the test deterministic regardless of the host's
 * /etc/beegfs contents or whether it runs as root.
 */
TEST_F(TestConfig, defaultConfigFile)
{
   log.log(Log_DEBUG, "testDefaultConfigFile started");

   // get the path where the binary resides
   int BUFSIZE = 255;
   char exePathBuf[BUFSIZE];
   // read only BUFSIZE-1, as we need to terminate the string manually later
   ssize_t len = readlink("/proc/self/exe", exePathBuf, BUFSIZE-1);

   /* In case of an error, failure will indicate the error */
   if (len < 0)
      FAIL() << "Internal error";

   /* in case of insufficient buffer size, failure will indicate the error */
   if (len >= BUFSIZE)
      FAIL() << "Internal error";

   // readlink does NOT null terminate the string, so we do it here to be safe
   exePathBuf[len] = '\0';

   // construct the path to the default config file
   std::string defaultFileName = std::string(dirname(exePathBuf))
      + "/" + DEFAULT_CONFIG_FILE_RELATIVE;

   // Build the config from the default file. Config keys on the command line must include the
   // leading dashes to be honored (a dash-less key is silently ignored), and we disable connection
   // authentication as described above.
   int argc = 3;
   char* argv[3];

   std::string appNameStr = APP_NAME;
   appNameStr += '\0';

   std::string cfgLineStr = "--cfgFile=" + defaultFileName;
   cfgLineStr += '\0';

   std::string authLineStr = "--connDisableAuthentication=true";
   authLineStr += '\0';

   argv[0] = &appNameStr[0];
   argv[1] = &cfgLineStr[0];
   argv[2] = &authLineStr[0];

   Config config(argc, argv);

   // the requested file must actually have been loaded (proves the --cfgFile arg was honored,
   // rather than silently falling back to the system default config path)
   ASSERT_EQ(config.getCfgFile(), defaultFileName);

   log.log(Log_DEBUG, "testDefaultConfigFile finished");
}
