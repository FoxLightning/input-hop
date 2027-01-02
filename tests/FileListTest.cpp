#include "FileList.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#include <climits>
#endif

namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace std::string_literals;
using testing::AllOf;
using testing::Each;
using testing::ElementsAre;
using testing::IsEmpty;
using testing::Ne;
using testing::UnorderedElementsAre;

FileEntry File(std::string path, uint64_t size = 1)
{
    return {.path = std::move(path), .folder = false, .program = false, .size = size, .changed = 0};
}

FileEntry Folder(std::string path)
{
    return {.path = std::move(path), .folder = true, .program = false, .size = 0, .changed = 0};
}

CopyList Files(std::vector<FileEntry> entries)
{
    return {.info = {CopyKind::Files, static_cast<uint16_t>(entries.size())},
            .from = "other",
            .leftOut = 0,
            .entries = std::move(entries)};
}

CopyList Text(std::vector<FileEntry> entries)
{
    CopyList list = Files(std::move(entries));
    list.info = {CopyKind::Text, 1};
    return list;
}

ListProblem Check(const CopyList& list, const NameRules& rules = {})
{
    std::vector<bool> takes;
    return CheckList(list, rules, takes);
}

std::vector<bool> Takes(const CopyList& list, const NameRules& rules = {})
{
    std::vector<bool> takes;
    EXPECT_EQ(CheckList(list, rules, takes), ListProblem::None);
    return takes;
}

bool Takes(const std::string& name, const NameRules& rules) { return Takes(Files({File(name)}), rules) == std::vector{true}; }

constexpr NameRules Windows{.windows = true, .longestPath = 0};

bool Always() { return true; }

// Real files in a folder that is new for every test.
class FindFilesTest : public testing::Test
{
protected:
    FindFilesTest() { fs::create_directories(files); }
    ~FindFilesTest() override
    {
        std::error_code error;
        fs::remove_all(files, error);
    }

    static void Write(const fs::path& place, std::string_view content = "x")
    {
        std::ofstream(place, std::ios::binary) << content;
        ASSERT_TRUE(fs::exists(place));
    }
    CopyList Find(const std::vector<fs::path>& copied) { return FindFiles(copied, places, Always); }
    static std::vector<std::string> Paths(const CopyList& list)
    {
        std::vector<std::string> out;
        out.reserve(list.entries.size());
        for (const FileEntry& e : list.entries) out.push_back(e.path);
        return out;
    }

    const fs::path files = fs::temp_directory_path() / ("InputHopFiles-" + std::to_string(std::random_device()()));
    std::vector<fs::path> places;
};

TEST_F(FindFilesTest, FindsAFile)
{
    Write(files / "a.txt", "content");
    fs::last_write_time(files / "a.txt", FromSeconds(1'000'000'000));
    const CopyList list = Find({files / "a.txt"});
    EXPECT_THAT(
        list.entries,
        ElementsAre(FileEntry{
            .path = "a.txt", .size = 7, .changed = 1'000'000'000, .stamp = StampOf(fs::last_write_time(files / "a.txt"))}));
    EXPECT_EQ(list.info, (CopyInfo{CopyKind::Files, 1}));
    EXPECT_EQ(list.leftOut, 0U);
    EXPECT_THAT(places, ElementsAre(files / "a.txt"));
}

TEST_F(FindFilesTest, FindsWhatIsInsideFolders)
{
    fs::create_directories(files / "folder" / "inner" / "empty");
    Write(files / "folder" / "a", "1");
    Write(files / "folder" / "inner" / "b", "22");
    Write(files / "folder" / "inner" / ".hidden", "");
    const CopyList list = Find({files / "folder"});
    EXPECT_THAT(Paths(list), UnorderedElementsAre("folder", "folder/a", "folder/inner", "folder/inner/b", "folder/inner/.hidden",
                                                  "folder/inner/empty"));
    EXPECT_EQ(TotalSize(list.entries), 3U) << "a folder itself has no size";
    EXPECT_EQ(list.info, (CopyInfo{CopyKind::Folder, 1})) << "what is inside does not count";
    EXPECT_EQ(list.leftOut, 0U);

    ASSERT_EQ(places.size(), list.entries.size());
    for (size_t i = 0; i < places.size(); ++i)
    {
        EXPECT_EQ(places[i], files / FromUtf8(list.entries[i].path));
        EXPECT_EQ(list.entries[i].folder, fs::is_directory(places[i])) << places[i];
    }
    // The other side refuses a list with a folder after what is inside it.
    EXPECT_EQ(Takes(list), std::vector<bool>(6, true));
}

TEST_F(FindFilesTest, KeepsTheOrderOfTheCopy)
{
    for (const char* name : {"c", "a", "b"}) Write(files / name);
    EXPECT_THAT(Paths(Find({files / "c", files / "a", files / "b"})), ElementsAre("c", "a", "b"));
}

TEST_F(FindFilesTest, SaysWhatWasCopied)
{
    Write(files / "file");
    fs::create_directories(files / "one");
    fs::create_directories(files / "two");
    Write(files / "one" / "inside");
    EXPECT_EQ(Find({files / "one"}).info, (CopyInfo{CopyKind::Folder, 1}));
    EXPECT_EQ(Find({files / "one", files / "two"}).info, (CopyInfo{CopyKind::Files, 2}));
    EXPECT_EQ(Find({files / "one", files / "file"}).info, (CopyInfo{CopyKind::Files, 2}));
    EXPECT_EQ(Find({}).info, (CopyInfo{CopyKind::None, 0}));
}

TEST_F(FindFilesTest, TakesAFolderWithASlashAtItsEnd)
{
    fs::create_directories(files / "folder");
    Write(files / "folder" / "a");
    const fs::path withSlash = files / "folder" / "";
    ASSERT_FALSE(withSlash.has_filename());
    const CopyList list = Find({withSlash});
    EXPECT_THAT(Paths(list), ElementsAre("folder", "folder/a"));
    ASSERT_EQ(places.size(), 2U);
    EXPECT_TRUE(fs::equivalent(places[1], files / "folder" / "a"));
}

// A file browser shows the folders as a tree, and there one can select both.
TEST_F(FindFilesTest, TakesAFolderAndAFileOfItTogether)
{
    fs::create_directories(files / "folder");
    Write(files / "folder" / "a");
    const CopyList list = Find({files / "folder", files / "folder" / "a"});
    EXPECT_THAT(Paths(list), ElementsAre("folder", "folder/a", "a"));
    EXPECT_EQ(Check(list), ListProblem::None);
}

// Somebody can select them in the results of a search. They must not make the other side refuse everything.
TEST_F(FindFilesTest, TakesTwoFilesWithTheSameNameFromDifferentFolders)
{
    fs::create_directories(files / "one");
    fs::create_directories(files / "two");
    Write(files / "one" / "a.txt");
    Write(files / "two" / "a.txt");
    const CopyList list = Find({files / "one" / "a.txt", files / "two" / "a.txt"});
    EXPECT_EQ(Check(list), ListProblem::None);
    EXPECT_EQ(list.entries.size() + list.leftOut, 2U) << "the user has to hear about it if one is missing";
}

TEST_F(FindFilesTest, CountsWhatIsNotThereAnyMore)
{
    Write(files / "a");
    const CopyList list = Find({files / "gone", files / "a", fs::path()});
    EXPECT_THAT(Paths(list), ElementsAre("a"));
    EXPECT_EQ(list.info, (CopyInfo{CopyKind::Files, 1}));
    EXPECT_EQ(list.leftOut, 2U);
    EXPECT_EQ(places.size(), 1U);
}

// It has no name that the other side could give to the folder.
TEST_F(FindFilesTest, LeavesOutAWholeDisk)
{
    const CopyList list = Find({files.root_path()});
    EXPECT_THAT(list.entries, IsEmpty());
    EXPECT_EQ(list.leftOut, 1U);
}

TEST_F(FindFilesTest, NamesAreUtf8)
{
    const fs::path folder = files / u8"Gr\u00FC\u00DFe";
    fs::create_directories(folder);
    Write(folder / u8"\U0001F600 \u4F60\u597D.txt");
    const CopyList list = Find({folder});
    EXPECT_THAT(Paths(list), ElementsAre("Gr\u00FC\u00DFe", "Gr\u00FC\u00DFe/\U0001F600 \u4F60\u597D.txt"));
    EXPECT_EQ(Takes(list, Windows), (std::vector{true, true}));
    for (const FileEntry& e : list.entries) EXPECT_TRUE(fs::exists(files / FromUtf8(e.path))) << e.path;
}

TEST_F(FindFilesTest, TimesAreInWholeSeconds)
{
    fs::create_directories(files / "folder");
    Write(files / "folder" / "new");
    Write(files / "folder" / "old");
    fs::last_write_time(files / "folder" / "new", FromSeconds(1'700'000'000) + 900ms);
    fs::last_write_time(files / "folder" / "old", FromSeconds(0) - 1500ms); // Before 1970.
    fs::last_write_time(files / "folder", FromSeconds(1'600'000'000));
    for (const FileEntry& e : Find({files / "folder"}).entries)
        EXPECT_EQ(e.changed, e.path == "folder" ? 1'600'000'000 : e.path == "folder/new" ? 1'700'000'000 : -2) << e.path;
}

TEST_F(FindFilesTest, StopsWhenNobodyWantsItAnyMore)
{
    fs::create_directories(files / "folder");
    for (const char* name : {"a", "b", "c", "d"}) Write(files / "folder" / name);
    int left = 3;
    const CopyList list = FindFiles({files / "folder"}, places, [&] { return left-- > 0; });
    EXPECT_EQ(list.entries.size(), 3U);
    EXPECT_EQ(places.size(), 3U);

    places.clear();
    EXPECT_THAT(FindFiles({files / "folder"}, places, [] { return false; }).entries, IsEmpty());
    EXPECT_THAT(places, IsEmpty());
}

// SharedClipboard sends something only now and then. So it says no once, and to the next question yes again.
TEST_F(FindFilesTest, AsksNoMoreAfterTheFirstNo)
{
    for (const char* name : {"a", "b", "c", "d"}) Write(files / name);
    int asked = 0;
    const CopyList list = FindFiles({files / "a", files / "b", files / "c", files / "d"}, places, [&] { return ++asked != 2; });
    EXPECT_THAT(Paths(list), ElementsAre("a"));
    EXPECT_EQ(asked, 2);
}

#ifndef _WIN32
// Otherwise a whole disk would be read before somebody says that it is too much. It is the same file again and again, because
// really making so many would take too long. On Windows even looking at them does.
TEST_F(FindFilesTest, StopsWhenThereAreTooMany)
{
    Write(files / "a", "");
    constexpr size_t Most = CopyLimits{}.files;
    int asked = 0;
    const CopyList list = FindFiles(std::vector(Most + 1000, files / "a"), places,
                                    [&]
                                    {
                                        ++asked;
                                        return true;
                                    });
    EXPECT_EQ(list.entries.size(), Most + 1) << "one too many, so that the caller sees it";
    EXPECT_EQ(places.size(), list.entries.size());
    EXPECT_EQ(asked, static_cast<int>(Most + 1));
    EXPECT_EQ(list.info.count, 0xFFFF);
    EXPECT_EQ(Check(list), ListProblem::TooLarge);
}

TEST_F(FindFilesTest, StopsAtTheLimitOfTheUser)
{
    for (const char* name : {"a", "b", "c"}) Write(files / name);
    const std::vector<fs::path> copied{files / "a", files / "b", files / "c"};
    const auto count = [&](int most)
    {
        std::vector<fs::path> found;
        return FindFiles(copied, found, [] { return true; }, most).entries.size();
    };
    EXPECT_EQ(count(1), 2U) << "one too many, so that the caller sees it";
    EXPECT_EQ(count(2), 3U);
    EXPECT_EQ(count(3), 3U);
}

// On Windows only an administrator may make links.
TEST_F(FindFilesTest, LeavesOutSymbolicLinks)
{
    fs::create_directories(files / "outside");
    Write(files / "outside" / "secret");
    fs::create_directories(files / "folder");
    Write(files / "folder" / "a");
    fs::create_symlink(files / "outside" / "secret", files / "folder" / "to file");
    fs::create_directory_symlink(files / "outside", files / "folder" / "to folder");
    fs::create_directory_symlink(files / "folder", files / "folder" / "to itself");
    fs::create_symlink(files / "nowhere", files / "folder" / "dangling");
    const CopyList list = Find({files / "folder"});
    EXPECT_THAT(Paths(list), ElementsAre("folder", "folder/a"));
    EXPECT_EQ(list.leftOut, 4U);

    // Also when somebody has copied the link itself.
    for (const char* name : {"to file", "to folder", "dangling"})
    {
        const CopyList link = Find({files / "folder" / name});
        EXPECT_THAT(link.entries, IsEmpty()) << name;
        EXPECT_EQ(link.leftOut, 1U) << name;
        EXPECT_EQ(link.info, CopyInfo{}) << name;
    }
}

// With the / the system looks at the folder behind the link.
TEST_F(FindFilesTest, LeavesOutALinkWithASlashAtItsEnd)
{
    fs::create_directories(files / "outside");
    Write(files / "outside" / "secret");
    fs::create_directory_symlink(files / "outside", files / "link");
    const CopyList list = Find({files / "link" / ""});
    EXPECT_THAT(Paths(list), IsEmpty());
    EXPECT_EQ(list.leftOut, 1U);
}

// Reading one of them would wait forever.
TEST_F(FindFilesTest, LeavesOutWhatIsNoFile)
{
    fs::create_directories(files / "folder");
    ASSERT_EQ(mkfifo((files / "folder" / "pipe").c_str(), 0600), 0);
    Write(files / "folder" / "a");
    const CopyList list = Find({files / "folder", "/dev/null"});
    EXPECT_THAT(Paths(list), ElementsAre("folder", "folder/a"));
    EXPECT_EQ(list.leftOut, 2U);
}

TEST_F(FindFilesTest, KnowsWhatMayBeStarted)
{
    fs::create_directories(files / "folder");
    Write(files / "folder" / "program");
    Write(files / "folder" / "text");
    fs::permissions(files / "folder" / "program", fs::perms::owner_all);
    const CopyList list = Find({files / "folder"});
    ASSERT_EQ(list.entries.size(), 3U);
    // A folder has the same bit, but there it means something else.
    for (const FileEntry& e : list.entries) EXPECT_EQ(e.program, e.path == "folder/program") << e.path;
}

TEST_F(FindFilesTest, CountsAFolderThatCannotBeRead)
{
    if (geteuid() == 0) GTEST_SKIP() << "root can read everything";
    fs::create_directories(files / "folder" / "locked");
    Write(files / "folder" / "locked" / "a");
    fs::create_directories(files / "folder" / "names only");
    Write(files / "folder" / "names only" / "b");
    fs::permissions(files / "folder" / "locked", fs::perms::none);
    fs::permissions(files / "folder" / "names only", fs::perms::owner_read);
    const CopyList list = Find({files / "folder"});
    EXPECT_THAT(Paths(list), UnorderedElementsAre("folder", "folder/locked", "folder/names only"));
    EXPECT_EQ(list.leftOut, 2U);
    for (const char* name : {"locked", "names only"}) fs::permissions(files / "folder" / name, fs::perms::owner_all);
}

// Only opening it would show that it cannot be read. Then Give skips it, and the other side counts it.
TEST_F(FindFilesTest, AFileThatCannotBeReadIsInTheList)
{
    if (geteuid() == 0) GTEST_SKIP() << "root can read everything";
    Write(files / "a", "secret");
    fs::permissions(files / "a", fs::perms::none);
    const CopyList list = Find({files / "a"});
    ASSERT_THAT(Paths(list), ElementsAre("a"));
    EXPECT_EQ(list.entries[0].size, 6U);
}

TEST_F(FindFilesTest, CountsWhatLiesTooDeep)
{
    // Nobody can make a path that is longer than PATH_MAX, but moving a folder can make one.
    fs::path deep;
    while (deep.native().size() < PATH_MAX / 2) deep /= std::string(200, 'n');
    fs::create_directories(files / "upper" / deep);
    fs::create_directories(files / "lower" / deep);
    fs::rename(files / "lower", files / "upper" / deep / "lower");
    const CopyList list = Find({files / "upper"});
    fs::rename(files / "upper" / deep / "lower", files / "lower"); // So that it can be deleted.
    EXPECT_GT(list.entries.size(), 3U);
    EXPECT_EQ(list.leftOut, 1U);
    EXPECT_EQ(Check(list), ListProblem::None);
}

// Only the one that gets the files knows which names it can have.
TEST_F(FindFilesTest, NamesThatWindowsDoesNotAllowAreInTheList)
{
    fs::create_directories(files / "a:b");
    Write(files / "a:b" / "inside");
    Write(files / "con");
    Write(files / "back\\slash");
    Write(files / "good");
    const CopyList list = Find({files / "a:b", files / "con", files / "back\\slash", files / "good"});
    EXPECT_THAT(Paths(list), ElementsAre("a:b", "a:b/inside", "con", "back\\slash", "good"));
    EXPECT_EQ(list.leftOut, 0U);
    EXPECT_EQ(Takes(list), std::vector<bool>(5, true));
    EXPECT_EQ(Takes(list, Windows), (std::vector{false, false, false, false, true}));
}
#endif

TEST(CheckListTest, TakesAnOrdinaryList)
{
    const CopyList list = Files({Folder("folder"), File("folder/a", 0), Folder("folder/inner"), File("folder/inner/b"),
                                 File("folder/c"), File("a"), File(".hidden"), File("..."), File("..a"), File("a..")});
    EXPECT_EQ(Takes(list), std::vector<bool>(10, true));
    EXPECT_EQ(Takes(Files({})), std::vector<bool>()) << "then there is nothing to insert, and the caller says so";
}

TEST(CheckListTest, RefusesPathsThatLeadOutOfTheFolder)
{
    for (const std::string& path :
         {".."s,   "."s,   ""s,     "/"s,         "//"s, "/a"s,  "/etc/passwd"s, "a/"s,   "../a"s, "./a"s,
          "a/.."s, "a/."s, "a//b"s, "a/../../b"s, "\0"s, "a\0"s, "a\0b"s,        "..\0"s, "a/\0"s, "a/b\0/.."s})
        for (const bool folder : {false, true})
            // The folders are there, so that nothing but the path itself is wrong.
            EXPECT_EQ(Check(Files({Folder("a"), Folder("b"), folder ? Folder(path) : File(path)})), ListProblem::Refused)
                << testing::PrintToString(path);
}

TEST(CheckListTest, RefusesAFileWithoutItsFolder)
{
    EXPECT_EQ(Check(Files({File("a/b")})), ListProblem::Refused);
    EXPECT_EQ(Check(Files({File("a/b"), Folder("a")})), ListProblem::Refused) << "the folder has to come before";
    EXPECT_EQ(Check(Files({Folder("a"), File("a/b/c")})), ListProblem::Refused);
    EXPECT_EQ(Check(Files({Folder("a"), File("ab/c")})), ListProblem::Refused);
    EXPECT_EQ(Check(Files({Folder("a"), File("A/b")})), ListProblem::Refused);
    EXPECT_EQ(Check(Files({File("a"), File("a/b")})), ListProblem::Refused) << "a file is no folder";
}

TEST(CheckListTest, RefusesTheSamePathTwice)
{
    EXPECT_EQ(Check(Files({File("a"), File("a")})), ListProblem::Refused);
    EXPECT_EQ(Check(Files({Folder("a"), Folder("a")})), ListProblem::Refused);
    EXPECT_EQ(Check(Files({File("a"), Folder("a"), File("a/b")})), ListProblem::Refused);
    EXPECT_EQ(Check(Files({Folder("a"), File("a"), File("a/b")})), ListProblem::Refused);
    EXPECT_EQ(Check(Files({Folder("a"), File("a/b"), File("a/b")})), ListProblem::Refused);
    EXPECT_EQ(Takes(Files({File("a"), File("A")})), (std::vector{true, true})) << "only the disk knows if it is the same";
}

TEST(CheckListTest, RefusesAFolderWithASize)
{
    FileEntry folder = Folder("a");
    folder.size = 1;
    EXPECT_EQ(Check(Files({folder})), ListProblem::Refused);
}

TEST(CheckListTest, RefusesAListOfNothing)
{
    CopyList list = Files({File("a")});
    list.info.kind = CopyKind::None;
    EXPECT_EQ(Check(list), ListProblem::Refused);
    list.info.kind = CopyKind::Folder;
    EXPECT_EQ(Check(list), ListProblem::None);
}

TEST(CheckListTest, RefusesTooLargeFiles)
{
    constexpr uint64_t Most = uint64_t{256} << 30;
    EXPECT_EQ(CopyLimits{}.Bytes(), Most);
    EXPECT_EQ(Check(Files({File("a", Most)})), ListProblem::None);
    EXPECT_EQ(Check(Files({File("a", Most), File("b", 1)})), ListProblem::TooLarge);
    // A sum that overflows would be 0, 4 and 1.
    EXPECT_EQ(Check(Files({File("a", UINT64_MAX), File("b", 1)})), ListProblem::TooLarge);
    EXPECT_EQ(Check(Files({File("a", UINT64_MAX), File("b", 5)})), ListProblem::TooLarge);
    EXPECT_EQ(Check(Files({File("a", uint64_t{1} << 63), File("b", uint64_t{1} << 63), File("c", 1)})), ListProblem::TooLarge);
    EXPECT_EQ(TotalSize({File("a", UINT64_MAX), File("b", UINT64_MAX), File("c", 1)}), UINT64_MAX);
    EXPECT_EQ(TotalSize({}), 0U);
}

TEST(CheckListTest, TheUserCanChangeTheLimits)
{
    const auto check = [](const CopyList& list, const CopyLimits& limits)
    {
        std::vector<bool> takes;
        return CheckList(list, {}, takes, limits);
    };
    constexpr uint64_t Gb = uint64_t{1} << 30;
    const CopyList large = Files({File("a", 300 * Gb), File("b", 200 * Gb)});
    EXPECT_EQ(check(large, {}), ListProblem::TooLarge);
    EXPECT_EQ(check(large, {.gigabytes = 499}), ListProblem::TooLarge);
    EXPECT_EQ(check(large, {.gigabytes = 500}), ListProblem::None);
    EXPECT_EQ(check(large, {.gigabytes = 500, .files = 2}), ListProblem::None);
    EXPECT_EQ(check(large, {.gigabytes = 500, .files = 1}), ListProblem::TooLarge);
    EXPECT_EQ(check(Files({File("a", 10'000 * Gb)}), LargestLimits), ListProblem::None);
    EXPECT_EQ(check(Files({File("a", 10'000 * Gb + 1)}), LargestLimits), ListProblem::TooLarge);
    // A program stands still while it waits for a text, so nobody can change that.
    EXPECT_EQ(check(Text({File("", MaxTextSize + 1)}), LargestLimits), ListProblem::TooLarge);
    EXPECT_EQ(check(Text({File("", MaxTextSize)}), {.gigabytes = 1, .files = 1}), ListProblem::None);
}

TEST(CheckListTest, RefusesTooManyFiles)
{
    constexpr size_t Most = CopyLimits{}.files;
    std::vector<FileEntry> entries;
    entries.reserve(Most + 1);
    for (size_t i = 0; i < Most; ++i) entries.push_back(File(std::to_string(i), 0));
    CopyList list = Files(std::move(entries));
    EXPECT_EQ(Takes(list), std::vector<bool>(Most, true));
    list.entries.push_back(File("one more", 0));
    EXPECT_EQ(Check(list), ListProblem::TooLarge);
}

TEST(CheckListTest, TextIsOneEntryWithoutAPath)
{
    EXPECT_EQ(Takes(Text({File("", 0)})), std::vector{true});
    EXPECT_EQ(Takes(Text({File("", MaxTextSize)})), std::vector{true});
    EXPECT_EQ(Check(Text({File("", MaxTextSize + 1)})), ListProblem::TooLarge);
    EXPECT_EQ(Check(Text({File("", UINT64_MAX)})), ListProblem::TooLarge);
    EXPECT_EQ(Check(Text({})), ListProblem::Refused);
    EXPECT_EQ(Check(Text({File("a")})), ListProblem::Refused);
    EXPECT_EQ(Check(Text({File("../a")})), ListProblem::Refused);
    EXPECT_EQ(Check(Text({File(""), File("")})), ListProblem::Refused);
    EXPECT_EQ(Check(Text({File(""), File("a")})), ListProblem::Refused);
    EXPECT_EQ(Check(Text({Folder("")})), ListProblem::Refused);
}

TEST(CheckListTest, LeavesOutNamesThatWindowsDoesNotAllow)
{
    for (const std::string& name : {// Devices, also with an ending.
                                    "CON"s, "con"s, "Con.txt"s, "con.tar.gz"s, "CON .txt"s, "con  .a"s, "PRN"s, "aux.h"s, "NUL"s,
                                    "nul.txt"s, "CONIN$"s, "conout$"s, "conin$.txt"s, "COM0"s, "COM1"s, "com9.log"s, "LPT1"s,
                                    "lpt5 .txt"s, "LPT\u00B9"s, "com\u00B2"s, "LPT\u00B3.txt"s,
                                    // Another stream of the file, another disk.
                                    "a:b"s, "C:"s, "a::$DATA"s, ":"s,
                                    // Windows drops these at the end. Then it is another name, or even a way out of the folder.
                                    "a."s, "a.txt."s, "a "s, " "s, "..."s, ".. "s, ".. ."s,
                                    // Windows would see folders here.
                                    "\\"s, "a\\b"s, "..\\a"s, "\\\\server\\share"s, "a\\"s,
                                    // And the rest.
                                    "a<b"s, "a>b"s, "a\"b"s, "a|b"s, "a?"s, "*"s, "a\nb"s, "\x01"s, "a\x1F"s, "\t"s})
    {
        EXPECT_FALSE(Takes(name, Windows)) << testing::PrintToString(name);
        EXPECT_TRUE(Takes(name, NameRules{})) << testing::PrintToString(name) << " is good for the others";
    }
}

TEST(CheckListTest, WindowsTakesNamesThatOnlyLookLikeThese)
{
    for (const std::string& name :
         {"CONS"s,  "ICON"s, "a.con"s,     ".con"s,      "con-1"s,      "con_.txt"s, "COM"s,   "com.txt"s,         "COM10"s,
          "COMMA"s, "COMa"s, "LPT\u2074"s, "LPT1a.txt"s, "COM1\u00B9"s, "$con"s,     "CONIN"s, "a b.txt"s,         " a"s,
          ".a"s,    "..a"s,  "a..b"s,      "a;b"s,       "a'b"s,        "%PATH%"s,   "a\x7F"s, "Gr\u00FC\u00DFe"s, "\U0001F600"s})
        EXPECT_TRUE(Takes(name, Windows)) << testing::PrintToString(name);
}

TEST(CheckListTest, CountsALongPathInUtf16)
{
    constexpr NameRules Short{.windows = true, .longestPath = 10};
    const auto repeat = [](const std::string& letter, int times)
    {
        std::string out;
        for (int i = 0; i < times; ++i) out += letter;
        return out;
    };
    // One, two, three and four bytes in UTF-8. Only the last one is two in UTF-16.
    for (const std::string& letter : {"a"s, "\u00FC"s, "\u4F60"s})
    {
        EXPECT_TRUE(Takes(repeat(letter, 10), Short)) << letter;
        EXPECT_FALSE(Takes(repeat(letter, 11), Short)) << letter;
    }
    EXPECT_TRUE(Takes(repeat("\U0001F600", 5), Short));
    EXPECT_FALSE(Takes(repeat("\U0001F600", 5) + "a", Short));
    EXPECT_TRUE(Takes(repeat("\U0001F600", 4) + "ab", Short));

    // The folders before it count too, and the / between them.
    EXPECT_THAT(Takes(Files({Folder("folder"), File("folder/abc"), File("folder/abcd"), File("a")}), Short),
                ElementsAre(true, true, false, true));
    EXPECT_TRUE(Takes(std::string(5000, 'a'), Windows)) << "no limit";
}

TEST(CheckListTest, AFolderThatIsLeftOutTakesItsContentWithIt)
{
    const CopyList list = Files({Folder("a:b"), File("a:b/c"), Folder("a:b/d"), File("a:b/d/e"), Folder("good"), File("good/con"),
                                 Folder("good/f"), File("good/f/g"), File("a")});
    EXPECT_THAT(Takes(list, Windows), ElementsAre(false, false, false, false, true, false, true, true, true));
    EXPECT_EQ(Takes(list), std::vector<bool>(9, true));
    // What is left out is checked all the same.
    EXPECT_EQ(Check(Files({Folder("a:b"), File("a:b/..")}), Windows), ListProblem::Refused);
    EXPECT_EQ(Check(Files({Folder("a:b"), File("a:b/c"), File("a:b/c")}), Windows), ListProblem::Refused);
}

TEST(CheckListTest, LeavesOutNamesThatAreNotUtf8)
{
    for (const std::string& name :
         {// A / and a . that are longer than they have to be. Some programs read them as such.
          "\xC0\xAF"s, "\xE0\x80\xAF"s, "\xF0\x80\x80\xAF"s, "\xC0\xAE\xC0\xAE"s, "\xC0\x80"s, "\xC1\xBF"s, "\xE0\x9F\xBF"s,
          "\xF0\x8F\xBF\xBF"s,
          // Halves of a letter in UTF-16.
          "\xED\xA0\x80"s, "\xED\xBF\xBF"s, "\xED\xA0\xBD\xED\xB8\x80"s,
          // More than there are letters.
          "\xF4\x90\x80\x80"s, "\xF5\x80\x80\x80"s, "\xF7\xBF\xBF\xBF"s, "\xF8\x88\x80\x80\x80"s, "\xFE"s, "\xFF"s,
          // Cut off, at the end and in the middle.
          "a\xC3"s, "a\xE2\x82"s, "a\xE2"s, "a\xF0\x9F\x98"s, "a\xF0"s, "\xC3z"s, "\xE2\x82z"s, "\xF0\x9F\x98z"s, "\xC3\xC3\xBC"s,
          // Without a beginning.
          "\x80"s, "\xBF"s, "\u00FC\xBC"s})
    {
        EXPECT_FALSE(Takes(name, NameRules{})) << testing::PrintToString(name);
        EXPECT_FALSE(Takes(name, Windows)) << testing::PrintToString(name);
    }
    // The first and the last letter of every length.
    for (const std::string& name : {"\x01"s, "\x7F"s, "\xC2\x80"s, "\xDF\xBF"s, "\xE0\xA0\x80"s, "\xED\x9F\xBF"s, "\xEE\x80\x80"s,
                                    "\xEF\xBF\xBF"s, "\xF0\x90\x80\x80"s, "\xF4\x8F\xBF\xBF"s})
        EXPECT_TRUE(Takes(name, NameRules{})) << testing::PrintToString(name);
    // Together they would be a letter.
    EXPECT_THAT(Takes(Files({Folder("a\xC3"), File("a\xC3/\xBC"), File("b")})), ElementsAre(false, false, true));
}

// Not with fs::path: on Windows it knows more than the /.
std::vector<std::string> Names(const std::string& path)
{
    std::vector<std::string> out{""};
    for (const char c : path)
        if (c == '/') out.emplace_back();
        else out.back() += c;
    return out;
}

// What is taken must never be outside of the folder, however the parts are put together.
TEST(CheckListTest, NothingThatIsTakenLeadsOutOfTheFolder)
{
    std::mt19937 random(1); // NOLINT(bugprone-random-generator-seed): the same lists every time.
    const auto upTo = [&](size_t end) { return static_cast<size_t>(random()) % end; };
    const std::vector<std::string> parts{"a", "b", "a", "b", "..", ".", "", "c:", "\\", "..\\a", "con", "\xC0\xAE", "a\0"s};
    int good = 0;
    for (int round = 0; round < 20'000; ++round)
    {
        std::vector<FileEntry> entries;
        for (size_t i = upTo(6) + 1; i > 0; --i)
        {
            // Mostly inside something that is there, otherwise nearly everything is refused.
            std::string path = entries.empty() || upTo(3) == 0 ? "" : entries[upTo(entries.size())].path + '/';
            // The first ones are good names.
            path += parts[upTo(4) ? upTo(4) : upTo(parts.size())];
            entries.push_back(upTo(3) ? Folder(path) : File(path));
        }
        const CopyList list = Files(std::move(entries));
        const NameRules rules{.windows = round % 2 == 0, .longestPath = 0};
        std::vector<bool> takes;
        if (CheckList(list, rules, takes) != ListProblem::None) continue;
        ++good;
        ASSERT_EQ(takes.size(), list.entries.size());
        std::set<std::string> folders;
        for (size_t i = 0; i < takes.size(); ++i)
        {
            if (!takes[i]) continue;
            const std::string& path = list.entries[i].path;
            ASSERT_THAT(Names(path), Each(AllOf(Ne(""), Ne("."), Ne("..")))) << testing::PrintToString(path);
            ASSERT_EQ(path.find('\0'), std::string::npos);
            if (rules.windows)
            {
                ASSERT_EQ(path.find_first_of("\\:"), std::string::npos) << path;
            }
            // Whoever makes the files needs the folder first.
            const size_t slash = path.rfind('/');
            ASSERT_TRUE(slash == std::string::npos || folders.contains(path.substr(0, slash))) << path;
            if (list.entries[i].folder) folders.insert(path);
        }
    }
    EXPECT_GT(good, 1000) << "or this test checks nothing";
}

CopyList Example()
{
    return {.info = {CopyKind::Files, 3},
            .from = "B\u00FCro",
            .leftOut = 70'000,
            .entries = {{.path = "a.txt", .folder = false, .program = false, .size = 7, .changed = 1'700'000'000},
                        {.path = "\U0001F600", .folder = true, .program = false, .size = 0, .changed = -5},
                        {.path = "\U0001F600/run",
                         .folder = false,
                         .program = true,
                         .size = UINT64_MAX,
                         .changed = INT64_MIN,
                         .stamp = INT64_MAX},
                        {.path = "", .folder = true, .program = true, .size = 0, .changed = INT64_MAX}}};
}

// Another program may write something into the folder at any time.
TEST(FileListTest, AFolderIsTheSameWithSomethingNewInIt)
{
    const FileEntry folder{.path = "f", .folder = true, .changed = 1, .stamp = 1};
    EXPECT_TRUE(IsUnchanged(folder, {.path = "f", .folder = true, .changed = 2, .stamp = 2}));
    EXPECT_FALSE(IsUnchanged(folder, {.path = "g", .folder = true, .changed = 1, .stamp = 1}));
    EXPECT_FALSE(IsUnchanged(folder, {.path = "f", .changed = 1, .stamp = 1}));
    const FileEntry file{.path = "f", .size = 3, .changed = 1, .stamp = 1};
    EXPECT_TRUE(IsUnchanged(file, file));
    EXPECT_FALSE(IsUnchanged(file, {.path = "f", .size = 3, .changed = 1, .stamp = 2}));
    EXPECT_FALSE(IsUnchanged(file, {.path = "f", .size = 4, .changed = 1, .stamp = 1}));
}

TEST(PackTest, ComesOutAsItWentIn)
{
    CopyList list;
    for (const CopyList& packed : {Example(), CopyList{}, Files({}), Text({File("", 5)}), Files({File(std::string(4096, 'a'))})})
    {
        ASSERT_TRUE(ListFromBytes(ListToBytes(packed), list));
        EXPECT_EQ(list, packed);
    }
}

// Computers with different systems talk to each other, and later also different versions. If this fails, they need a new protocol.
TEST(PackTest, TheFormatStaysTheSame)
{
    const CopyList list{.info = {CopyKind::Folder, 0x0102},
                        .from = "pc",
                        .leftOut = 3,
                        .entries = {{.path = "f", .folder = true, .changed = -1, .stamp = 0x0102030405060708},
                                    {.path = "f/a", .program = true, .size = 0x0A0B, .changed = 1, .stamp = -2}}};
    EXPECT_THAT(ListToBytes(list), testing::ElementsAreArray(std::vector<uint8_t>{
                                       // clang-format off
                    3, 2, 1, 2, 0, 'p', 'c', 3, 0, 0, 0, 2, 0, 0, 0,
                    1, 0, 'f', 1, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 8, 7, 6, 5, 4, 3, 2, 1,
                    3, 0, 'f', '/', 'a', 2, 0x0B, 0x0A, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0,
                    0xFE, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
                                       // clang-format on
                                   }));
}

TEST(PackTest, TheNameOfTheComputerIsCleaned)
{
    CopyList list = Example();
    list.from = "a\x1B[31m" + std::string(100, 'x');
    CopyList out;
    ASSERT_TRUE(ListFromBytes(ListToBytes(list), out));
    EXPECT_EQ(out.from, "a[31m" + std::string(59, 'x'));

    // The other computer may not have done it.
    list.from = "abc";
    std::vector<uint8_t> data = ListToBytes(list);
    *std::ranges::find(data, 'b') = '\n';
    ASSERT_TRUE(ListFromBytes(data, out));
    EXPECT_EQ(out.from, "ac");
}

TEST(PackTest, AKindThatIsNotKnownIsNone)
{
    std::vector<uint8_t> data = ListToBytes(Files({File("a")}));
    data[0] = 200;
    CopyList list;
    ASSERT_TRUE(ListFromBytes(data, list));
    EXPECT_EQ(list.info.kind, CopyKind::None);
    EXPECT_EQ(Check(list), ListProblem::Refused);
}

TEST(PackTest, NothingMayBeMissingOrTooMuch)
{
    const std::vector<uint8_t> data = ListToBytes(Example());
    CopyList list;
    for (size_t size = 0; size < data.size(); ++size)
        EXPECT_FALSE(ListFromBytes(std::vector(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(size)), list)) << size;
    std::vector<uint8_t> more = data;
    more.push_back(0);
    EXPECT_FALSE(ListFromBytes(more, list));
}

TEST(PackTest, ANumberOfFilesThatIsALieCostsNoMemory)
{
    std::vector<uint8_t> data = ListToBytes(Files({}));
    std::fill(data.end() - 4, data.end(), uint8_t{0xFF}); // Four billion.
    CopyList list;
    EXPECT_FALSE(ListFromBytes(data, list));
    EXPECT_LT(list.entries.capacity(), 10U);

    // Names that say they are 64 KB long.
    data.insert(data.end(), 1000, uint8_t{0xFF});
    EXPECT_FALSE(ListFromBytes(data, list));
    EXPECT_LT(list.entries.capacity(), 10U);
}

TEST(PackTest, GarbageDoesNoHarm)
{
    std::mt19937 random(1); // NOLINT(bugprone-random-generator-seed): the same garbage every time.
    const auto upTo = [&](size_t end) { return static_cast<size_t>(random()) % end; };
    const std::vector<uint8_t> example = ListToBytes(Example());
    CopyList list, again;
    std::vector<bool> takes;
    int good = 0;
    for (int round = 0; round < 20'000; ++round)
    {
        std::vector<uint8_t> data;
        if (round % 4 == 0)
        {
            data.resize(upTo(200));
            for (uint8_t& b : data) b = static_cast<uint8_t>(random());
        }
        else
        {
            // Nearly right gets further.
            data = example;
            for (size_t i = upTo(3) + 1; i > 0; --i) data[upTo(data.size())] = static_cast<uint8_t>(random());
        }
        const bool fine = ListFromBytes(data, list);
        ASSERT_LE(list.entries.size(), data.size() / 19 + 1) << "no entry is smaller than 19 bytes";
        if (!fine) continue;
        ++good;
        ASSERT_TRUE(ListFromBytes(ListToBytes(list), again)) << round;
        ASSERT_EQ(again, list) << round;
        CheckList(list, round % 2 ? Windows : NameRules{}, takes);
    }
    EXPECT_GT(good, 1000) << "or this test checks nothing";
}

TEST(FileTimesTest, SecondsComeBackAsTheyWere)
{
    for (const int64_t seconds :
         {int64_t{0}, int64_t{1}, int64_t{1'000'000'000}, int64_t{INT32_MAX}, int64_t{INT32_MAX} + 1, int64_t{7'000'000'000}})
        EXPECT_EQ(ToSeconds(FromSeconds(seconds)), seconds);
}

TEST(FileTimesTest, TheClockOfTheFilesIsThatOfTheSystem)
{
    using namespace std::chrono;
    const auto now = [] { return duration_cast<seconds>(system_clock::now().time_since_epoch()).count(); };
    const int64_t before = now();
    const int64_t files = ToSeconds(fs::file_time_type::clock::now());
    // The two clocks are not read at the same time, and may differ by a moment.
    EXPECT_GE(files, before - 1);
    EXPECT_LE(files, now() + 1);
}

TEST(FileTimesTest, APartOfASecondIsCutOff)
{
    EXPECT_EQ(ToSeconds(FromSeconds(100) + 999ms), 100);
    EXPECT_EQ(ToSeconds(FromSeconds(0) - 1ms), -1) << "also before 1970";
    EXPECT_EQ(ToSeconds(FromSeconds(0) - 1000ms), -1);
}

TEST(FileTimesTest, ImpossibleTimesBecomePossible)
{
    for (const int64_t seconds : {int64_t{-1}, int64_t{-1'000'000'000'000}, INT64_MIN})
        EXPECT_EQ(ToSeconds(FromSeconds(seconds)), 0) << seconds;
    const int64_t latest = ToSeconds(FromSeconds(INT64_MAX));
    EXPECT_GT(latest, 7'000'000'000);
    EXPECT_LT(latest, 7'300'000'000) << "about the year 2200";
    for (const int64_t seconds : {latest + 1, int64_t{1'000'000'000'000}, INT64_MAX - 1})
        EXPECT_EQ(ToSeconds(FromSeconds(seconds)), latest) << seconds;
}
}
