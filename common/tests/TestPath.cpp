#include <common/fsck/FsckContDir.h>
#include <common/storage/EntryInfo.h>
#include <common/storage/Path.h>

#include <gtest/gtest.h>

TEST(Path, path)
{
   std::vector<std::string> origPathElems = {
      "xyz",
      "subdir",
      "file",
   };

   std::string pathStr;
   for (auto iter = origPathElems.begin(); iter != origPathElems.end(); iter++)
      pathStr += "/" + *iter;

   Path path(pathStr);

   ASSERT_EQ(path.size(), origPathElems.size());

   for (size_t i = 0; i < path.size(); i++)
      ASSERT_EQ(path[i], origPathElems[i]);
}

TEST(Path, isValidPathComponent)
{
   EXPECT_TRUE(Path::isValidPathComponent("abc"));
   EXPECT_TRUE(Path::isValidPathComponent("file.txt"));
   EXPECT_TRUE(Path::isValidPathComponent("1A2B-3C4D-5"));
   EXPECT_TRUE(Path::isValidPathComponent(".hidden"));
   EXPECT_TRUE(Path::isValidPathComponent("..."));
   EXPECT_TRUE(Path::isValidPathComponent("..a"));
   EXPECT_TRUE(Path::isValidPathComponent("a.."));
   EXPECT_TRUE(Path::isValidPathComponent("a b"));
   EXPECT_TRUE(Path::isValidPathComponent("root"));

   EXPECT_FALSE(Path::isValidPathComponent(""));
   EXPECT_FALSE(Path::isValidPathComponent("."));
   EXPECT_FALSE(Path::isValidPathComponent(".."));
   EXPECT_FALSE(Path::isValidPathComponent("a/b"));
   EXPECT_FALSE(Path::isValidPathComponent("/"));
   EXPECT_FALSE(Path::isValidPathComponent("a/"));
   EXPECT_FALSE(Path::isValidPathComponent("/a"));
   EXPECT_FALSE(Path::isValidPathComponent("../x"));
   EXPECT_FALSE(Path::isValidPathComponent(std::string("a\0b", 3)));
   EXPECT_FALSE(Path::isValidPathComponent(std::string("\0", 1)));
}

TEST(Path, isValidRelativePath)
{
   EXPECT_TRUE(Path::isValidRelativePath("a"));
   EXPECT_TRUE(Path::isValidRelativePath("a/b/c"));
   EXPECT_TRUE(Path::isValidRelativePath("u0/2026/01/parentID/entryID"));
   EXPECT_TRUE(Path::isValidRelativePath("a.b/c-d"));
   EXPECT_TRUE(Path::isValidRelativePath(".hidden/x"));
   EXPECT_TRUE(Path::isValidRelativePath("..."));
   EXPECT_TRUE(Path::isValidRelativePath("a/.../b"));

   EXPECT_FALSE(Path::isValidRelativePath(""));
   EXPECT_FALSE(Path::isValidRelativePath(".."));
   EXPECT_FALSE(Path::isValidRelativePath("../x"));
   EXPECT_FALSE(Path::isValidRelativePath("a/../b"));
   EXPECT_FALSE(Path::isValidRelativePath("a/.."));
   EXPECT_FALSE(Path::isValidRelativePath("../../OUTSIDE/x"));
   EXPECT_FALSE(Path::isValidRelativePath("../../../OUTSIDE/y"));

   EXPECT_FALSE(Path::isValidRelativePath("/"));
   EXPECT_FALSE(Path::isValidRelativePath("/abs/path"));
   EXPECT_FALSE(Path::isValidRelativePath("/a/../b"));

   EXPECT_FALSE(Path::isValidRelativePath("a//b"));
   EXPECT_FALSE(Path::isValidRelativePath("a/"));
   EXPECT_FALSE(Path::isValidRelativePath("./a"));
   EXPECT_FALSE(Path::isValidRelativePath("a/./b"));
   EXPECT_FALSE(Path::isValidRelativePath("."));

   EXPECT_FALSE(Path::isValidRelativePath(std::string("a/\0/b", 5)));
   EXPECT_FALSE(Path::isValidRelativePath(std::string("a\0b", 3)));
}

TEST(Path, isNonEscapingPath)
{
   EXPECT_TRUE(Path::isNonEscapingPath(""));
   EXPECT_TRUE(Path::isNonEscapingPath("1A2B-3C4D-5"));
   EXPECT_TRUE(Path::isNonEscapingPath("a/b"));
   EXPECT_TRUE(Path::isNonEscapingPath("./a//b/"));
   EXPECT_TRUE(Path::isNonEscapingPath("..."));
   EXPECT_TRUE(Path::isNonEscapingPath("..a/b.."));

   EXPECT_FALSE(Path::isNonEscapingPath(".."));
   EXPECT_FALSE(Path::isNonEscapingPath("../x"));
   EXPECT_FALSE(Path::isNonEscapingPath("a/../../x"));
   EXPECT_FALSE(Path::isNonEscapingPath("a/.."));
   EXPECT_FALSE(Path::isNonEscapingPath("/etc"));
   EXPECT_FALSE(Path::isNonEscapingPath(std::string("..\0x", 4)));
}

static bool entryInfoValid(const std::string& parentID, const std::string& entryID,
   const std::string& fileName)
{
   return EntryInfo(NumNodeID(1), parentID, entryID, fileName, DirEntryType_REGULARFILE, 0)
      .hasNonEscapingIDs();
}

TEST(Path, entryInfoNonEscapingIDs)
{
   EXPECT_TRUE(entryInfoValid("", "root", ""));
   EXPECT_TRUE(entryInfoValid("root", "1A2B-3C4D-5", "file.txt"));
   EXPECT_TRUE(entryInfoValid("root", "1A2B-3C4D-5", "a/b"));

   EXPECT_FALSE(entryInfoValid("../x", "1A2B-3C4D-5", "file"));
   EXPECT_FALSE(entryInfoValid("root", "../../../etc", "file"));
   EXPECT_FALSE(entryInfoValid("root", "1A2B-3C4D-5", ".."));
   EXPECT_FALSE(entryInfoValid("root", "1A2B-3C4D-5", "/"));
   EXPECT_FALSE(entryInfoValid("root", std::string("..\0/y", 5), "file"));
}

TEST(Path, fsckContDirPathComponents)
{
   EXPECT_TRUE(FsckContDir("1A2B-3C4D-5", NumNodeID(1), false).hasValidPathComponents());

   EXPECT_FALSE(FsckContDir("../../../etc", NumNodeID(1), false).hasValidPathComponents());
   EXPECT_FALSE(FsckContDir("/etc", NumNodeID(1), false).hasValidPathComponents());
}
