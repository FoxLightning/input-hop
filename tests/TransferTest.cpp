#include "Transfer.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "GivenCopy.h"
#include "Loopback.h"
#include "System.h"

namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using testing::ElementsAre;
using testing::IsEmpty;

using Bytes = std::vector<uint8_t>;

constexpr uint32_t LargestBlock = 256 * 1024, LargestList = 128 << 20;

// Every block of it is different, so none can be missing or in the wrong place.
std::string Content(size_t size)
{
    std::string out(size, '\0');
    for (size_t i = 0; i < size; ++i) out[i] = static_cast<char>(i ^ i >> 8 ^ i >> 16);
    return out;
}

Bytes ToBytes(const std::string& text) { return {text.begin(), text.end()}; }

Bytes HashOf(const std::string& content)
{
    Hash hash;
    hash.Add(reinterpret_cast<const uint8_t*>(content.data()), content.size());
    const Key256 out = hash.Finish();
    return {out.begin(), out.end()};
}

std::string ReadAll(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void WriteAll(const fs::path& path, const std::string& content) { std::ofstream(path, std::ios::binary) << content; }

int64_t TimeOf(const fs::path& path) { return ToSeconds(fs::last_write_time(path)); }

bool IsProgram(const fs::path& path) { return (fs::status(path).permissions() & fs::perms::owner_exec) != fs::perms::none; }

bool WaitUntil(const std::function<bool()>& isTrue)
{
    for (const auto until = std::chrono::steady_clock::now() + 10s; std::chrono::steady_clock::now() < until;)
    {
        if (isTrue()) return true;
        std::this_thread::sleep_for(1ms);
    }
    return false;
}

bool Ends(const std::future<void>& thread) { return thread.wait_for(10s) == std::future_status::ready; }

// The frames, from the description in Transfer.h and not from Transfer.cpp. Nobody sends the first and the last one.
enum class Type : uint32_t { None, Ask, List, Want, Wait, Block, End, Skip, Fail, Part, Unknown };

struct Frame
{
    Type type{};
    Bytes content;
};

bool SendSealed(Session& session, const uint8_t* data, size_t size)
{
    Bytes sealed(size + 16);
    session.tx.Seal(data, size, sealed.data());
    return SendAll(session.socket, sealed.data(), sealed.size());
}

bool SendHead(Session& session, Type type, uint32_t size)
{
    const uint32_t head[2] = {static_cast<uint32_t>(type), size};
    return SendSealed(session, reinterpret_cast<const uint8_t*>(head), sizeof(head));
}

bool Send(Session& session, Type type, const Bytes& content = {})
{
    return SendHead(session, type, static_cast<uint32_t>(content.size()))
        && (content.empty() || SendSealed(session, content.data(), content.size()));
}

// None if the connection has ended.
Frame Next(Session& session)
{
    uint8_t sealedHead[24];
    uint32_t head[2];
    if (!ReceiveAll(session.socket, sealedHead, sizeof(sealedHead))) return {};
    if (!session.rx.Open(sealedHead, sizeof(head), reinterpret_cast<uint8_t*>(head)))
    {
        ADD_FAILURE() << "not sealed as it should be";
        return {};
    }
    Frame frame{static_cast<Type>(head[0]), Bytes(head[1])};
    if (frame.content.empty()) return frame;
    Bytes sealed(frame.content.size() + 16);
    if (!ReceiveAll(session.socket, sealed.data(), sealed.size())) return {};
    EXPECT_TRUE(session.rx.Open(sealed.data(), frame.content.size(), frame.content.data()));
    return frame;
}

constexpr int64_t SomeTime = 1'600'000'001;

FileEntry FileOf(const std::string& path, uint64_t size) { return {.path = path, .size = size, .changed = SomeTime}; }
FileEntry FolderOf(const std::string& path) { return {.path = path, .folder = true, .changed = SomeTime}; }

CopyList ListOf(const std::vector<FileEntry>& entries)
{
    return {.info = {CopyKind::Files, 1}, .from = "PC", .leftOut = 0, .entries = entries};
}

CopyList TextList(uint64_t size)
{
    return {.info = {CopyKind::Text, 1}, .from = "PC", .leftOut = 0, .entries = {{.path = {}, .size = size}}};
}

// A real Give on one side and a real Fetch on the other, each with its own thread and its own end of the connection.
class TransferTest : public LoopbackTest
{
protected:
    void SetUp() override
    {
        fs::create_directories(source);
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
    }

    void TearDown() override
    {
        if (fetch) fetch->Cancel();
        Disconnect();
        fetch.reset();
        std::error_code error;
        fs::remove_all(root, error);
    }

    // Every transfer has its own connection. The keys are as after Greet.
    void ConnectAgain()
    {
        Disconnect();
        ASSERT_NO_FATAL_FAILURE(MakePair(getter.socket, giver.socket));
        Key256 one, two;
        one.fill(1);
        two.fill(2);
        giver.tx.Init(one);
        getter.rx.Init(one);
        getter.tx.Init(two);
        giver.rx.Init(two);
        for (const Socket s : {giver.socket, getter.socket}) PrepareForInput(s, 10'000);
    }

    void Disconnect()
    {
        for (const Socket s : {giver.socket, getter.socket})
            if (s != NoSocket) Shutdown(s);
        for (std::future<void>* thread : {&giving, &getting})
            if (thread->valid()) thread->get();
        for (Socket* s : {&giver.socket, &getter.socket})
            if (*s != NoSocket) Close(std::exchange(*s, NoSocket));
    }

    void Copy(const std::vector<fs::path>& files)
    {
        given = {};
        given.list = FindFiles(files, given.places, [] { return true; });
        given.list.from = "PC";
    }

    void CopyText(const std::string& text)
    {
        given = {};
        given.list = TextList(text.size());
        given.text = text;
    }

    // A file that is called differently on the computer that gets it.
    void CopyAlso(const std::string& path, const std::string& content)
    {
        const fs::path place = source / std::to_string(given.places.size());
        WriteAll(place, content);
        given.list.info.kind = CopyKind::Files;
        given.list.entries.push_back(
            {.path = path, .size = content.size(), .changed = TimeOf(place), .stamp = StampOf(fs::last_write_time(place))});
        given.places.push_back(place);
    }
    void CopyAlsoFolder(const std::string& path)
    {
        given.list.info.kind = CopyKind::Files;
        given.list.entries.push_back(FolderOf(path));
        given.places.push_back(source);
    }

    void NewFetch(CopyKind offered = CopyKind::Files, std::shared_ptr<Fetch> old = nullptr, bool everything = true)
    {
        folder = offered == CopyKind::Text ? fs::path() : root / ("got-" + std::to_string(++folders));
        fetch = std::make_shared<Fetch>(Ticket, CopyInfo{offered, 1}, folder, std::move(old), [this] { onNews(); }, everything);
    }

    void StartGetting()
    {
        getting = std::async(std::launch::async,
                             [this]
                             {
                                 if (!fetch->Receive(getter, [this] { return turn.load(); })) fetch->GiveUp();
                                 Shutdown(getter.socket);
                             });
    }

    void StartGiving(const std::function<void()>& onBlock = [] {})
    {
        blocks = 0;
        giving = std::async(std::launch::async,
                            [this, onBlock]
                            {
                                Give(
                                    giver, given,
                                    [&]
                                    {
                                        ++blocks;
                                        onBlock();
                                    },
                                    [] { return true; }, &hashes);
                                Shutdown(giver.socket);
                            });
    }

    // Somebody pastes what was copied. True if it came.
    bool Paste(std::shared_ptr<Fetch> old = nullptr, const std::function<void()>& onBlock = [] {})
    {
        ConnectAgain();
        NewFetch(given.list.info.kind, std::move(old));
        StartGetting();
        StartGiving(onBlock);
        const bool came = fetch->WaitForAll();
        EXPECT_TRUE(Ends(getting));
        EXPECT_TRUE(Ends(giving)) << "the giver does not notice the end";
        return came;
    }

    std::string Got(size_t entry) const { return ReadAll(fetch->PathOf(entry)); }

    std::vector<std::string> GotNames() const
    {
        std::vector<std::string> names;
        for (const FileEntry& entry : fetch->Entries()) names.push_back(entry.path);
        return names;
    }

    static constexpr uint64_t Ticket = 0x1122334455667788;
    const fs::path root = fs::temp_directory_path() / ("InputHopTransfer-" + std::to_string(std::random_device()()));
    const fs::path source = root / "source";
    fs::path folder; // Of the last fetch.
    int folders = 0;
    Session giver, getter;
    Given given;
    KeptHashes hashes{LargestBlock}; // For all connections of a test. InputHop takes much larger steps.
    std::shared_ptr<Fetch> fetch;
    std::function<void()> onNews = [] {};
    std::atomic<bool> turn{true};
    std::atomic<int> blocks{0}; // How many the giver has sent. A small file is one.
    std::future<void> giving, getting;
};

TEST_F(TransferTest, FilesAndFoldersArriveAsTheyWere)
{
    const std::string large = Content(2 * size_t{LargestBlock} + 1), oneBlock = Content(LargestBlock);
    WriteAll(source / "a.txt", "one\r\ntwo\n");
    fs::create_directories(source / "folder" / "inner" / "nothing inside");
    WriteAll(source / "folder" / "inner" / "large", large);
    WriteAll(source / "folder" / "inner" / "one block", oneBlock);
    WriteAll(source / "folder" / "empty", "");
    WriteAll(source / FromUtf8("\xD0\xB6\xF0\x9F\x98\x80.txt"), "a name that is not English");
    Copy({source / "a.txt", source / "folder", source / FromUtf8("\xD0\xB6\xF0\x9F\x98\x80.txt")});

    ASSERT_TRUE(Paste());
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    EXPECT_FALSE(fetch->Failed());
    EXPECT_EQ(fetch->From(), "PC");
    EXPECT_EQ(fetch->Entries(), given.list.entries);
    for (size_t i = 0; i < fetch->Entries().size(); ++i)
    {
        const FileEntry& entry = fetch->Entries()[i];
        EXPECT_EQ(fetch->PathOf(i), folder / FromUtf8(entry.path));
        if (entry.folder) EXPECT_TRUE(fs::is_directory(fetch->PathOf(i))) << entry.path;
        else EXPECT_TRUE(Got(i) == ReadAll(given.places[i])) << entry.path;
    }
    EXPECT_TRUE(ReadAll(folder / "folder" / "inner" / "large") == large);
    EXPECT_TRUE(ReadAll(folder / "folder" / "inner" / "one block") == oneBlock);
    EXPECT_TRUE(fs::is_empty(folder / "folder" / "inner" / "nothing inside"));
    EXPECT_THAT(fetch->Tops(),
                ElementsAre(folder / "a.txt", folder / "folder", folder / FromUtf8("\xD0\xB6\xF0\x9F\x98\x80.txt")));
}

TEST_F(TransferTest, TheTimesAndTheMarkOfAProgramArrive)
{
    fs::create_directories(source / "folder" / "inner");
    WriteAll(source / "folder" / "text", "text");
    WriteAll(source / "folder" / "empty", "");
    WriteAll(source / "folder" / "program", "#!/bin/sh");
    WriteAll(source / "folder" / "inner" / "file", "file");
    fs::permissions(source / "folder" / "program", fs::perms::owner_exec, fs::perm_options::add);
    // From the inside to the outside: every change gives a new time to the folder around it.
    int64_t time = SomeTime;
    const std::vector<fs::path> names{"folder/inner/file", "folder/inner",   "folder/text",
                                      "folder/empty",      "folder/program", "folder"};
    for (const fs::path& name : names) fs::last_write_time(source / name, FromSeconds(time += 100));
    Copy({source / "folder"});

    ASSERT_TRUE(Paste());
    for (const fs::path& name : names) EXPECT_EQ(TimeOf(folder / name), TimeOf(source / name)) << name;
    // Windows has no such mark.
    if (OwnNameRules.windows) return;
    EXPECT_TRUE(IsProgram(folder / "folder/program"));
    EXPECT_FALSE(IsProgram(folder / "folder/text"));
}

TEST_F(TransferTest, TextArrives)
{
    for (const std::string& text : {std::string("one\ntwo"), std::string(), Content(MaxTextSize)})
    {
        CopyText(text);
        ASSERT_TRUE(Paste()) << text.size();
        EXPECT_TRUE(fetch->IsText());
        EXPECT_TRUE(fetch->Text() == text) << text.size();
        EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    }
    EXPECT_FALSE(fs::exists(root / "got-1")) << "a text needs no folder";
}

// As a program that reads the file while it is still coming.
TEST_F(TransferTest, WhatIsThereCanBeRead)
{
    const std::string large = Content(1'000'000);
    WriteAll(source / "large", large);
    Copy({source / "large"});
    NewFetch();
    StartGetting();
    StartGiving();
    ASSERT_TRUE(fetch->WaitForList());
    std::ifstream in(fetch->PathOf(0), std::ios::binary);
    std::string part(50'000, '\0');
    for (size_t at = 0; at < large.size(); at += part.size())
    {
        ASSERT_TRUE(fetch->WaitFor(0, at + part.size()));
        ASSERT_TRUE(in.read(part.data(), static_cast<std::streamsize>(part.size()))) << at;
        ASSERT_TRUE(large.compare(at, part.size(), part) == 0) << at;
    }
    EXPECT_TRUE(fetch->WaitForAll());
}

TEST_F(TransferTest, EverybodyWhoWaitsGetsIt)
{
    WriteAll(source / "file", Content(300'000));
    Copy({source / "file"});
    NewFetch();
    std::vector<std::future<bool>> waiting;
    for (int i = 0; i < 3; ++i)
    {
        waiting.push_back(std::async(std::launch::async, [this] { return fetch->WaitForList(); }));
        waiting.push_back(std::async(std::launch::async, [this] { return fetch->WaitFor(0, 300'000); }));
        waiting.push_back(std::async(std::launch::async, [this] { return fetch->WaitForAll(); }));
    }
    StartGetting();
    StartGiving();
    for (std::future<bool>& result : waiting) EXPECT_TRUE(result.get());
}

TEST_F(TransferTest, TheEndIsNews)
{
    std::atomic<bool> heard{false};
    onNews = [&] { heard = fetch->Ended(); };
    CopyText("text");
    ASSERT_TRUE(Paste());
    EXPECT_TRUE(heard);

    heard = false;
    NewFetch();
    fetch->Cancel();
    EXPECT_TRUE(heard);
    EXPECT_GE(fetch->EndedAt(), fetch->Begun());
}

TEST_F(TransferTest, TheFolderIsDeletedWithTheFetch)
{
    WriteAll(source / "large", Content(300'000));
    fs::create_directories(source / "folder" / "inner");
    WriteAll(source / "folder" / "inner" / "file", "file");
    Copy({source / "folder", source / "large"});
    for (const bool cancel : {false, true})
    {
        EXPECT_EQ(Paste(nullptr,
                        [&]
                        {
                            if (cancel) fetch->Cancel();
                        }),
                  !cancel);
        EXPECT_EQ(fs::exists(folder), !cancel) << "Cancel deletes at once what has come";
        fetch.reset();
        EXPECT_FALSE(fs::exists(folder));
        EXPECT_TRUE(fs::exists(source / "folder" / "inner" / "file"));
    }
}

TEST_F(TransferTest, FilesAreDroppedOnlyWhenNobodyNeedsThem)
{
    WriteAll(source / "large", Content(300'000));
    WriteAll(source / "small", "small");
    Copy({source / "large", source / "small"});
    ASSERT_TRUE(Paste());
    EXPECT_EQ(fetch->SizeOnDisk(), 300'005U);
    EXPECT_FALSE(fetch->Drop(1h)) << "they have just come";
    {
        const Fetch::Hold hold(fetch);
        EXPECT_FALSE(fetch->Drop(0ms));
    }
    EXPECT_FALSE(fetch->Drop(1h)) << "somebody had them a moment ago";
    EXPECT_FALSE(fetch->IsDropped());
    EXPECT_EQ(fetch->Look(0, 1), Arrival::Yes);

    EXPECT_TRUE(fetch->Drop(0ms));
    EXPECT_TRUE(fetch->IsDropped());
    EXPECT_EQ(fetch->Look(0, 1), Arrival::Never);
    EXPECT_EQ(fetch->SizeOnDisk(), 0U);
    EXPECT_FALSE(fetch->Drop(0ms)) << "only once";
    fetch->DeleteFiles();
    EXPECT_FALSE(fs::exists(folder));

    // Another paste must not rely on them.
    const auto old = fetch;
    blocks = 0;
    ASSERT_TRUE(Paste(old));
    EXPECT_GT(blocks, 0);
    EXPECT_EQ(ReadAll(folder / "small"), "small");
}

TEST_F(TransferTest, CancelInTheMiddleOfAFileEndsBothSides)
{
    constexpr int Total = 40;
    WriteAll(source / "large", "");
    fs::resize_file(source / "large", uintmax_t{Total} * LargestBlock);
    Copy({source / "large"});
    EXPECT_FALSE(Paste(nullptr,
                       [&]
                       {
                           if (blocks != 3) return;
                           EXPECT_TRUE(fetch->WaitFor(0, 1));
                           fetch->Cancel();
                       }));
    EXPECT_EQ(fetch->Problem(), CopyProblem::Cancelled);
    EXPECT_FALSE(fetch->WaitFor(0, 1)) << "the user does not want it any more";
    EXPECT_LT(blocks, Total);
}

// The disk is slow here, for example. So the connection is full, and the giver waits for room in it.
TEST_F(TransferTest, AfterCancelTheGiverDoesNotWaitForRoom)
{
    WriteAll(source / "large", "");
    fs::resize_file(source / "large", 256 * uintmax_t{LargestBlock});
    Copy({source / "large"});
    NewFetch();
    onNews = [this]
    {
        while (!fetch->Ended() && fetch->Look(0, 1) == Arrival::Yes) std::this_thread::sleep_for(1ms);
    };
    StartGetting();
    StartGiving();
    ASSERT_TRUE(fetch->WaitFor(0, 1));
    for (int before = -1; before != blocks; std::this_thread::sleep_for(200ms)) before = blocks;
    fetch->Cancel();
    ASSERT_TRUE(Ends(getting));
    Close(std::exchange(getter.socket, NoSocket));
    EXPECT_EQ(giving.wait_for(2s), std::future_status::ready) << "it waits until its time is over";
}

TEST_F(TransferTest, CancelAfterTheEndDoesNothing)
{
    CopyText("text");
    ASSERT_TRUE(Paste());
    fetch->Cancel();
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    EXPECT_EQ(fetch->Text(), "text");
}

// Nothing of it may look as if it were whole.
TEST_F(TransferTest, AFileThatChangesWhileItIsReadIsNotInserted)
{
    const fs::path file = source / "file";
    const std::string content = Content(size_t{2} * LargestBlock);
    const std::vector<std::pair<std::string, std::function<void()>>> changes{
        {"shorter", [&] { fs::resize_file(file, LargestBlock + 100); }},
        {"longer", [&] { std::ofstream(file, std::ios::binary | std::ios::app) << "more"; }},
        {"as long as before",
         [&]
         {
             WriteAll(file, std::string(content.size(), 'x'));
             fs::last_write_time(file, FromSeconds(SomeTime + 1));
         }},
        {"gone", [&] { fs::remove(file); }},
    };
    for (const auto& [name, change] : changes)
    {
        // Windows does not delete a file that somebody reads.
        if (OwnNameRules.windows && name == "gone") continue;
        WriteAll(file, content);
        fs::last_write_time(file, FromSeconds(SomeTime));
        Copy({file});
        EXPECT_FALSE(Paste(nullptr,
                           [&]
                           {
                               if (blocks == 1) change();
                           }))
            << name;
        EXPECT_EQ(fetch->Problem(), CopyProblem::Changed) << name;
        EXPECT_FALSE(fetch->WaitFor(0, content.size())) << name;
    }
}

// The list knows only whole seconds, so the file looks as before. Half of it is old and half of it is new.
TEST_F(TransferTest, AChangeWithinTheSameSecondIsNoticed)
{
    const fs::path file = source / "file";
    WriteAll(file, std::string(size_t{2} * LargestBlock, 'a'));
    fs::last_write_time(file, FromSeconds(SomeTime));
    Copy({file});
    EXPECT_FALSE(Paste(nullptr,
                       [&]
                       {
                           if (blocks != 1) return;
                           WriteAll(file, std::string(size_t{2} * LargestBlock, 'b'));
                           fs::last_write_time(file, FromSeconds(SomeTime) + 500ms);
                       }));
    EXPECT_EQ(fetch->Problem(), CopyProblem::Changed);
}

TEST_F(TransferTest, AFileThatCannotBeReadIsLeftOut)
{
    for (const char* const name : {"a", "b", "c", "d"}) WriteAll(source / name, name);
    Copy({source / "a", source / "b", source / "c", source / "d"});
    fs::remove(source / "b");
    // Windows does not know this.
    fs::permissions(source / "c", fs::perms::none);
    const bool readable = std::ifstream(source / "c").good();

    ASSERT_TRUE(Paste());
    EXPECT_EQ(fetch->Problem(), CopyProblem::LeftOut);
    EXPECT_FALSE(fetch->Failed());
    EXPECT_FALSE(fetch->WaitFor(1, 1));
    EXPECT_FALSE(fs::exists(folder / "b"));
    EXPECT_EQ(Got(0), "a");
    EXPECT_EQ(Got(3), "d");
    EXPECT_EQ(fetch->State().percent, 100);
    std::vector<fs::path> tops{folder / "a", folder / "c", folder / "d"};
    if (!readable) std::erase(tops, folder / "c");
    EXPECT_EQ(fetch->Tops(), tops);
}

// When the list is empty, this is a failure, and here there is nothing either.
TEST_F(TransferTest, NothingThatCanBeReadIsAFailure)
{
    WriteAll(source / "file", "file");
    Copy({source / "file"});
    fs::remove(source / "file");
    EXPECT_FALSE(Paste()) << fetch->Tops().size() << " files to insert";
    EXPECT_EQ(fetch->Problem(), CopyProblem::Nothing);
}

// On Windows and Linux programs get the names from the list. So a mere look makes no files, and names cannot be in each
// other's way.
TEST_F(TransferTest, WithoutNamesTheFilesHaveNumbers)
{
    WriteAll(source / "large", Content(300'000));
    WriteAll(source / "empty", "");
    fs::create_directories(source / "folder");
    WriteAll(source / "folder" / "inner", "inner");
    Given files = GivenCopy::Files({source / "large", source / "empty", source / "folder"});
    // The names of two files that are the same one on a Mac and on Windows.
    files.list.entries.push_back(files.list.entries.back());
    files.places.push_back(files.places.back());
    files.list.entries.back().path = "folder/INNER";
    Socket a = NoSocket, b = NoSocket;
    ASSERT_NO_FATAL_FAILURE(MakePair(a, b));
    const fs::path numbers = root / "numbers";
    const GivenCopy copy(files, numbers, a, b, false, {}, false);
    const std::shared_ptr<Fetch> user = Fetch::Share(copy.fetch);
    ASSERT_TRUE(user->WaitForList());
    EXPECT_EQ(user->Entries(), files.list.entries);
    EXPECT_EQ(std::distance(fs::directory_iterator(numbers), {}), 1) << "only the empty one, which is complete";

    ASSERT_TRUE(user->WaitForAll());
    EXPECT_EQ(user->Problem(), CopyProblem::None);
    EXPECT_EQ(ReadAll(user->PathOf(0)), Content(300'000));
    EXPECT_EQ(ReadAll(user->PathOf(3)), "inner");
    EXPECT_EQ(ReadAll(user->PathOf(4)), "inner");
}

// On a Mac and on Windows they would be one file, and the second would take the place of the first.
TEST_F(TransferTest, OfTwoNamesThatAreTheSameHereTheSecondIsLeftOut)
{
    CopyAlso("Name.txt", "1");
    CopyAlso("name.txt", "2");
    CopyAlsoFolder("Folder");
    CopyAlso("Folder/a", "3");
    CopyAlsoFolder("folder");
    CopyAlso("folder/b", "4");
    CopyAlsoFolder("folder/inner");
    CopyAlso("folder/inner/c", "5");
    CopyAlso("last", "6");
    const std::vector<std::string> contents{"1", "2", "", "3", "", "4", "", "5", "6"};
    WriteAll(source / "probe", "");
    const bool ignoresCase = fs::exists(source / "PROBE");

    ASSERT_TRUE(Paste());
    if (!ignoresCase)
    {
        EXPECT_EQ(fetch->Problem(), CopyProblem::None);
        EXPECT_EQ(fetch->Entries(), given.list.entries);
        return;
    }
    EXPECT_EQ(fetch->Problem(), CopyProblem::LeftOut);
    EXPECT_THAT(GotNames(), ElementsAre("Name.txt", "Folder", "Folder/a", "last"));
    EXPECT_EQ(Got(0), "1");
    EXPECT_EQ(Got(2), "3");
    EXPECT_EQ(Got(3), "6");
    EXPECT_EQ(blocks, 3) << "the others were asked for too";
    EXPECT_FALSE(fs::exists(folder / "Folder" / "b"));
}

// The same letter, once as one sign and once as two. A Mac takes them for the same name.
TEST_F(TransferTest, OfTwoNamesThatOnlyLookTheSameNoneIsOverwritten)
{
    CopyAlso("\xC3\xA9", "1");
    CopyAlso("e\xCC\x81", "2");
    ASSERT_TRUE(Paste());
    EXPECT_EQ(Got(0), "1");
    if (fetch->Entries().size() == 2) EXPECT_EQ(Got(1), "2");
    else EXPECT_EQ(fetch->Problem(), CopyProblem::LeftOut);
}

TEST_F(TransferTest, ANameThatTheSystemDoesNotTakeIsLeftOut)
{
    CopyAlso(std::string(300, 'x'), "1");
    CopyAlsoFolder(std::string(300, 'y'));
    CopyAlso(std::string(300, 'y') + "/file", "2");
    CopyAlso("last", "3");
    ASSERT_TRUE(Paste());
    EXPECT_EQ(fetch->Problem(), CopyProblem::LeftOut);
    EXPECT_THAT(GotNames(), ElementsAre("last"));
    EXPECT_EQ(Got(0), "3");

    given = {};
    CopyAlso(std::string(300, 'x'), "1");
    EXPECT_FALSE(Paste());
    EXPECT_EQ(fetch->Problem(), CopyProblem::Nothing);
}

// The same copy once more.
class TransferAgainTest : public TransferTest
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(TransferTest::SetUp());
        fs::create_directories(source / "folder");
        WriteAll(source / "folder" / "a", "a");
        WriteAll(source / "folder" / "b", "b");
        WriteAll(source / "folder" / "empty", "");
        WriteAll(source / "large", Content(300'000));
        fs::last_write_time(source / "folder" / "a", FromSeconds(SomeTime));
        fs::permissions(source / "folder" / "b", fs::perms::owner_exec, fs::perm_options::add);
        CopyAll();
    }

    void CopyAll() { Copy({source / "folder", source / "large"}); }

    void ExpectEverything() const
    {
        EXPECT_EQ(fetch->Problem(), CopyProblem::None);
        EXPECT_EQ(fetch->Entries(), given.list.entries);
        EXPECT_THAT(fetch->Tops(), ElementsAre(folder / "folder", folder / "large"));
        EXPECT_EQ(fetch->State().percent, 100);
        for (size_t i = 0; i < fetch->Entries().size(); ++i)
        {
            const FileEntry& entry = fetch->Entries()[i];
            if (entry.folder) continue;
            EXPECT_TRUE(fetch->WaitFor(i, entry.size)) << entry.path;
            EXPECT_TRUE(Got(i) == ReadAll(given.places[i])) << entry.path;
            EXPECT_EQ(TimeOf(fetch->PathOf(i)), entry.changed) << entry.path;
            if (!OwnNameRules.windows)
            {
                EXPECT_EQ(IsProgram(fetch->PathOf(i)), entry.program) << entry.path;
            }
        }
    }
};

TEST_F(TransferAgainTest, NothingIsSentAgain)
{
    ASSERT_TRUE(Paste());
    EXPECT_EQ(blocks, 4);
    const fs::path before = folder;
    ASSERT_TRUE(Paste(fetch));
    EXPECT_EQ(blocks, 0);
    EXPECT_FALSE(fs::exists(before)) << "nobody has the old one any more";
    ExpectEverything();
}

TEST_F(TransferAgainTest, OnlyWhatHasChangedIsSent)
{
    ASSERT_TRUE(Paste());
    WriteAll(source / "folder" / "a", "another a");
    WriteAll(source / "folder" / "before b", "new");
    fs::last_write_time(source / "folder" / "b", FromSeconds(SomeTime + 5)); // May have other content.
    CopyAll();
    ASSERT_TRUE(Paste(fetch));
    EXPECT_EQ(blocks, 3);
    ExpectEverything();

    fs::remove(source / "folder" / "b");
    CopyAll();
    ASSERT_TRUE(Paste(fetch));
    EXPECT_EQ(blocks, 0);
    ExpectEverything();
    EXPECT_FALSE(fs::exists(folder / "folder" / "b"));
}

TEST_F(TransferAgainTest, WhatABrokenOneHadIsNotSentAgain)
{
    const auto large =
        static_cast<size_t>(std::ranges::find(given.list.entries, "large", &FileEntry::path) - given.list.entries.begin());
    EXPECT_FALSE(Paste(nullptr,
                       [&]
                       {
                           // The first block of the last file.
                           if (blocks != 3) return;
                           EXPECT_TRUE(fetch->WaitFor(large, 1));
                           fetch->Fail(CopyProblem::Lost);
                       }));
    ASSERT_TRUE(Paste(fetch));
    EXPECT_EQ(blocks, 2) << "only the large file";
    ExpectEverything();
}

// The program has read some files and asks its user something before the next one.
TEST_F(TransferAgainTest, WhatOneThatStoppedForNowHadIsNotSentAgain)
{
    const auto large =
        static_cast<size_t>(std::ranges::find(given.list.entries, "large", &FileEntry::path) - given.list.entries.begin());
    EXPECT_FALSE(Paste(nullptr,
                       [&]
                       {
                           // The first block of the last file.
                           if (blocks != 3) return;
                           EXPECT_TRUE(fetch->WaitFor(large, 1));
                           fetch->StopForNow();
                       }));
    EXPECT_EQ(fetch->Problem(), CopyProblem::Cancelled) << "the window must not say that something is wrong";
    EXPECT_EQ(fetch->Look(large, given.list.entries[large].size), Arrival::Never);
    EXPECT_EQ(fetch->Look(large - 1, 1), Arrival::Yes) << "a file that is complete can still be read";
    EXPECT_FALSE(fs::exists(folder / "large"));
    ASSERT_TRUE(Paste(fetch));
    EXPECT_EQ(blocks, 2) << "only the large file";
    ExpectEverything();
}

TEST_F(TransferAgainTest, AfterTheEndItCannotStopForNow)
{
    EXPECT_FALSE(Paste(nullptr, [&] { fetch->Cancel(); }));
    fetch->StopForNow();
    EXPECT_FALSE(fetch->IsStoppedForNow());
    ASSERT_TRUE(Paste(fetch));
    EXPECT_EQ(blocks, 4) << "after Cancel nothing was left";
    fetch->StopForNow();
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    ExpectEverything();
}

TEST_F(TransferAgainTest, WhatWasLeftOutIsAskedForAgain)
{
    fs::rename(source / "folder" / "a", source / "elsewhere");
    ASSERT_TRUE(Paste());
    ASSERT_EQ(fetch->Problem(), CopyProblem::LeftOut);
    fs::rename(source / "elsewhere", source / "folder" / "a");
    ASSERT_TRUE(Paste(fetch));
    EXPECT_EQ(blocks, 1);
    ExpectEverything();
}

// Paste, paste again and cancel at once, paste once more: everything comes over the network again.
TEST_F(TransferAgainTest, NothingIsSentAgainAlsoWhenThePasteInBetweenFailed)
{
    ASSERT_TRUE(Paste());
    NewFetch(CopyKind::Files, fetch);
    fetch->Cancel();
    ASSERT_TRUE(Paste(fetch));
    EXPECT_EQ(blocks, 0);
    ExpectEverything();
}

TEST_F(TransferAgainTest, WithoutTheOtherComputerTheOldOneIsEnough)
{
    ASSERT_TRUE(Paste());
    NewFetch(CopyKind::Files, fetch);
    fetch->DoWithout(CopyProblem::Unreachable);
    EXPECT_TRUE(fetch->WaitForList());
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->From(), "PC");
    ExpectEverything();
}

// It goes while the files are being put into the new folder.
TEST_F(TransferAgainTest, WithoutTheOtherComputerWhatWasBegunDoesNotCount)
{
    ASSERT_TRUE(Paste());
    const std::vector<fs::path> before = fetch->Tops();
    NewFetch(CopyKind::Files, fetch);
    fs::create_directories(folder);
    fs::copy(before[0], folder / before[0].filename(), fs::copy_options::recursive);
    fetch->DoWithout(CopyProblem::Unreachable);
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    ExpectEverything();
    fetch.reset();
    for (const auto& left : fs::directory_iterator(folder.parent_path()))
        EXPECT_FALSE(left.path().filename().string().starts_with(folder.filename().string())) << left.path();
}

TEST_F(TransferAgainTest, WithoutTheOtherComputerHalfOfItIsNotEnough)
{
    fs::rename(source / "folder" / "a", source / "elsewhere");
    ASSERT_TRUE(Paste());
    NewFetch(CopyKind::Files, fetch);
    fetch->DoWithout(CopyProblem::Unreachable);
    EXPECT_FALSE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::Unreachable);
}

TEST_F(TransferAgainTest, WithoutTheOtherComputerACancelledOneIsNotEnough)
{
    EXPECT_FALSE(Paste(nullptr, [&] { fetch->Cancel(); }));
    NewFetch(CopyKind::Files, fetch);
    fetch->DoWithout(CopyProblem::Gone);
    EXPECT_FALSE(fetch->WaitForList());
    EXPECT_FALSE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::Gone);
}

TEST_F(TransferTest, WithoutTheOtherComputerAndWithoutAnOldOneThereIsNothing)
{
    for (const CopyKind kind : {CopyKind::Text, CopyKind::Files})
        for (const CopyProblem problem : {CopyProblem::Unreachable, CopyProblem::Gone})
        {
            NewFetch(kind);
            auto waiting = std::async(std::launch::async, [this] { return fetch->WaitForList(); });
            fetch->DoWithout(problem);
            EXPECT_FALSE(waiting.get());
            EXPECT_FALSE(fetch->WaitForAll());
            EXPECT_TRUE(fetch->Failed());
            EXPECT_EQ(fetch->Problem(), problem);
        }
    NewFetch();
    fetch->Cancel();
    fetch->DoWithout(CopyProblem::Unreachable);
    EXPECT_EQ(fetch->Problem(), CopyProblem::Cancelled) << "that was the reason";
}

// The connection breaks, and there is another one.
class TransferBreaksTest : public TransferTest
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(TransferTest::SetUp());
        WriteAll(source / "small", "small");
        WriteAll(source / "large", Content(Large));
        WriteAll(source / "last", "last");
        Copy({source / "small", source / "large", source / "last"});
    }

    // False if it has broken.
    std::future<bool> Get()
    {
        return std::async(std::launch::async,
                          [this]
                          {
                              const bool ended = fetch->Receive(getter, [] { return true; });
                              Shutdown(getter.socket);
                              return ended;
                          });
    }
    // Breaks after so many blocks. The small file is one.
    void BreakAfter(int most)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
        auto got = Get();
        StartGiving(
            [&, most]
            {
                if (blocks == most) Shutdown(giver.socket);
            });
        ASSERT_FALSE(got.get());
        EXPECT_TRUE(fetch->BrokenSince());
        EXPECT_TRUE(fetch->State().broken);
        EXPECT_FALSE(fetch->Ended());
    }
    // How many blocks came with the new connection.
    int GoOn()
    {
        ConnectAgain();
        auto got = Get();
        StartGiving();
        EXPECT_TRUE(got.get());
        EXPECT_TRUE(Ends(giving));
        return blocks;
    }
    void CopyAgain() { Copy({source / "small", source / "large", source / "last"}); }
    // Other content with the same size and this time.
    void ChangeLarge(fs::file_time_type time) const
    {
        const int64_t before = ChangeTimeOf(source / "large");
        // Some systems count this one in steps of a few milliseconds.
        ASSERT_TRUE(WaitUntil(
            [&]
            {
                WriteAll(source / "large", std::string(Large, 'x'));
                fs::last_write_time(source / "large", time);
                return ChangeTimeOf(source / "large") != before;
            }));
    }
    // What was kept of the large file, as it is now.
    KeptHashes::File LargeFile() const
    {
        const fs::path place = source / "large";
        return {place, Large, StampOf(fs::last_write_time(place)), ChangeTimeOf(place)};
    }
    // So that everybody notices whether they are used.
    void SpoilHashes()
    {
        ASSERT_GT(hashes.Find(LargeFile(), Large).size, 0U);
        for (uint64_t size = LargestBlock; size < Large; size += LargestBlock) hashes.Add(LargeFile(), {size, Hash()});
    }
    void ExpectEverything()
    {
        EXPECT_EQ(fetch->Problem(), CopyProblem::None);
        EXPECT_EQ(fetch->State().percent, 100);
        EXPECT_FALSE(fetch->State().broken);
        EXPECT_EQ(Got(0), "small");
        EXPECT_TRUE(Got(1) == Content(Large));
        EXPECT_EQ(Got(2), "last");
    }

    // How much of the large file has come. It has its full size from the beginning.
    int BlocksHere() const
    {
        int blocks = 0;
        while (fetch->Look(1, uint64_t{LargestBlock} * (blocks + 1)) == Arrival::Yes) ++blocks;
        return blocks;
    }

    static constexpr int LargeBlocks = 8;
    static constexpr size_t Large = LargeBlocks * size_t{LargestBlock} - 100;
};

TEST_F(TransferBreaksTest, OnlyWhatIsMissingComesAgain)
{
    NewFetch();
    BreakAfter(5);
    const int blocksBefore = BlocksHere();
    EXPECT_GT(blocksBefore, 0);
    EXPECT_EQ(GoOn(), LargeBlocks - blocksBefore + 1) << "the rest of the large one, and the last one";
    ExpectEverything();
}

TEST_F(TransferBreaksTest, ItCanBreakAgainAndAgain)
{
    NewFetch();
    BreakAfter(1);
    for (int i = 0; i < 4; ++i) BreakAfter(2);
    GoOn();
    ExpectEverything();
}

TEST_F(TransferBreaksTest, WhoeverReadsWaitsForTheRest)
{
    NewFetch();
    auto whole = std::async(std::launch::async, [this] { return fetch->WaitForList() && fetch->WaitFor(1, Large); });
    BreakAfter(4);
    EXPECT_EQ(whole.wait_for(100ms), std::future_status::timeout);
    GoOn();
    EXPECT_TRUE(whole.get());
    ExpectEverything();
}

TEST_F(TransferBreaksTest, AFileThatHasChangedMeanwhileIsNotMixed)
{
    NewFetch();
    BreakAfter(4);
    ChangeLarge(FromSeconds(SomeTime));
    // Found out while it is read, and also if the list is made again.
    for (const bool newList : {false, true})
    {
        if (newList)
        {
            CopyAgain();
            NewFetch();
            BreakAfter(4);
            fs::last_write_time(source / "large", FromSeconds(SomeTime + 1));
            CopyAgain();
        }
        GoOn();
        EXPECT_EQ(fetch->Problem(), CopyProblem::Changed);
        EXPECT_TRUE(fetch->Failed());
    }
}

// Programs that save all the time, and those that give a file the time of another one.
TEST_F(TransferBreaksTest, AFileThatHasChangedWithinTheSameSecondIsNotMixed)
{
    for (const auto later : {1ms, 0ms})
        for (const bool newList : {false, true})
        {
            fs::remove_all(source);
            fs::create_directories(source);
            WriteAll(source / "small", "small");
            WriteAll(source / "large", Content(Large));
            WriteAll(source / "last", "last");
            const auto time = FromSeconds(SomeTime) + 100ms;
            fs::last_write_time(source / "large", time);
            CopyAgain();
            NewFetch();
            BreakAfter(4);
            ChangeLarge(time + later);
            if (newList) CopyAgain();
            GoOn();
            EXPECT_EQ(fetch->Problem(), CopyProblem::Changed) << later.count() << newList;
        }
}

TEST_F(TransferBreaksTest, NothingIsReadFromTheStartAgain)
{
    NewFetch();
    BreakAfter(5);
    const uint64_t had = uint64_t{LargestBlock} * BlocksHere();
    ASSERT_GT(had, 0U);
    EXPECT_EQ(hashes.Find(LargeFile(), had).size, had) << "the break was at the end of a step";
    SpoilHashes();
    GoOn();
    EXPECT_EQ(fetch->Problem(), CopyProblem::Changed) << "it has read the file instead";
}

// A new name, a tag or a second name for it: that looks like a change, but the content is the same.
TEST_F(TransferBreaksTest, AFileThatIsNotSurelyTheSameIsReadFromTheStart)
{
    NewFetch();
    BreakAfter(5);
    SpoilHashes();
    ASSERT_TRUE(WaitUntil(
        [this, before = ChangeTimeOf(source / "large")]
        {
            fs::rename(source / "large", source / "other");
            fs::rename(source / "other", source / "large");
            return ChangeTimeOf(source / "large") != before;
        }));
    EXPECT_EQ(hashes.Find(LargeFile(), Large).size, 0U);
    GoOn();
    ExpectEverything();
    EXPECT_GT(hashes.Find(LargeFile(), Large).size, 0U) << "the next break costs less again";
}

TEST_F(TransferBreaksTest, TheStepsCanEndAnywhere)
{
    for (const uint64_t step : {uint64_t{1000}, uint64_t{LargestBlock} + 1000, uint64_t{LargestBlock} * 3, uint64_t{Large}})
        for (const int most : {2, 5, LargeBlocks + 1})
        {
            KeptHashes other(step);
            const auto give = [&](int until)
            {
                ConnectAgain();
                auto got = Get();
                int sent = 0;
                giving = std::async(std::launch::async,
                                    [&]
                                    {
                                        Give(
                                            giver, given,
                                            [&]
                                            {
                                                if (++sent == until) Shutdown(giver.socket);
                                            },
                                            [] { return true; }, &other);
                                        Shutdown(giver.socket);
                                    });
                const bool ended = got.get();
                EXPECT_TRUE(Ends(giving));
                return ended;
            };
            NewFetch();
            EXPECT_FALSE(give(most));
            EXPECT_TRUE(give(0));
            ExpectEverything();
            EXPECT_EQ(other.Find(LargeFile(), Large).size, Large / step * step) << step;
        }
}

TEST(KeptHashesTest, FindsTheLargestThatIsNotTooLarge)
{
    const auto hashOf = [](const std::string& content)
    {
        Hash hash;
        hash.Add(reinterpret_cast<const uint8_t*>(content.data()), content.size());
        return hash;
    };
    const KeptHashes::File file{"a", 35, 1, 2};
    KeptHashes hashes(10);
    EXPECT_EQ(hashes.Find(file, 35).size, 0U);
    for (const uint64_t size : {10, 15, 20, 30}) hashes.Add(file, {size, hashOf(std::string(size, 'a'))});
    const std::pair<uint64_t, uint64_t> expected[] = {{0, 0}, {9, 0}, {10, 10}, {19, 10}, {20, 20}, {29, 20}, {35, 30}};
    for (const auto& [most, size] : expected)
    {
        KeptHashes::Part part = hashes.Find(file, most);
        EXPECT_EQ(part.size, size) << most;
        EXPECT_EQ(part.hash.Finish(), hashOf(std::string(size, 'a')).Finish()) << most;
    }
    for (const KeptHashes::File& other : {KeptHashes::File{"b", 35, 1, 2}, KeptHashes::File{"a", 36, 1, 2},
                                          KeptHashes::File{"a", 35, 2, 2}, KeptHashes::File{"a", 35, 1, 3}})
        EXPECT_EQ(hashes.Find(other, 35).size, 0U);
    EXPECT_EQ(hashes.Left(0), 10U);
    EXPECT_EQ(hashes.Left(13), 7U);
}

// The time of the last write can be put back, this one cannot.
TEST_F(TransferTest, TheChangeTimeShowsAChangeThatTheOtherTimeHides)
{
    const fs::path place = source / "a";
    WriteAll(place, "one");
    const fs::file_time_type time = fs::last_write_time(place);
    const int64_t before = ChangeTimeOf(place);
    EXPECT_NE(before, 0);
    EXPECT_EQ(ReadAll(place), "one");
    EXPECT_EQ(ChangeTimeOf(place), before) << "reading is no change";
    EXPECT_TRUE(WaitUntil(
        [&]
        {
            WriteAll(place, "two");
            fs::last_write_time(place, time);
            return ChangeTimeOf(place) != before;
        }));
    EXPECT_TRUE(fs::last_write_time(place) == time);
    EXPECT_EQ(ChangeTimeOf(source / "nothing"), 0);
}

// Finder writes into every folder that somebody opens.
TEST_F(TransferBreaksTest, SomethingNewInAFolderIsNoChange)
{
    fs::create_directories(source / "folder");
    WriteAll(source / "folder" / "a", Content(Large));
    Copy({source / "folder"});
    NewFetch();
    BreakAfter(3);
    WriteAll(source / "folder" / ".DS_Store", "new");
    fs::last_write_time(source / "folder", FromSeconds(SomeTime));
    Copy({source / "folder"});
    GoOn();
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    EXPECT_TRUE(Got(1) == Content(Large));
}

TEST_F(TransferBreaksTest, AFileThatSomebodyHasChangedHereIsNotMixed)
{
    NewFetch();
    BreakAfter(4);
    WriteAll(fetch->PathOf(1), "other");
    GoOn();
    EXPECT_EQ(fetch->Problem(), CopyProblem::Disk);
}

TEST_F(TransferBreaksTest, CancelMeanwhileLeavesNothing)
{
    NewFetch();
    BreakAfter(4);
    fetch->Cancel();
    fetch->GiveUp();
    EXPECT_EQ(fetch->Problem(), CopyProblem::Cancelled) << "that came first";
    EXPECT_FALSE(fs::exists(folder));
    EXPECT_FALSE(fetch->BrokenSince());
}

TEST_F(TransferBreaksTest, WithoutANewConnectionItIsLost)
{
    NewFetch();
    BreakAfter(4);
    fetch->GiveUp();
    EXPECT_FALSE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::Lost);
}

// Otherwise it would go on for ever with a computer that always answers and never gives anything.
TEST_F(TransferBreaksTest, AConnectionThatBringsNothingGivesNoMoreTime)
{
    NewFetch();
    BreakAfter(3);
    const auto since = fetch->BrokenSince();
    for (const bool withList : {false, true})
    {
        ConnectAgain();
        auto got = Get();
        if (withList)
        {
            ASSERT_TRUE(Send(giver, Type::List, ListToBytes(given.list)));
            EXPECT_EQ(Next(giver).type, Type::Part);
            EXPECT_FALSE(fetch->BrokenSince());
            EXPECT_FALSE(fetch->State().broken);
        }
        Shutdown(giver.socket);
        EXPECT_FALSE(got.get());
        EXPECT_EQ(fetch->BrokenSince(), since);
        EXPECT_TRUE(fetch->State().broken);
    }
    BreakAfter(2);
    EXPECT_GT(fetch->BrokenSince(), since);
    GoOn();
    ExpectEverything();
}

// Nobody waits for these: another paste begins from the start.
TEST_F(TransferBreaksTest, AListOrATextDoesNotGoOn)
{
    NewFetch(CopyKind::Files, nullptr, false);
    const std::shared_ptr<Fetch> user = Fetch::Share(fetch);
    ConnectAgain();
    auto got = Get();
    StartGiving();
    ASSERT_TRUE(user->WaitForList());
    Shutdown(giver.socket);
    EXPECT_TRUE(got.get());
    EXPECT_EQ(fetch->Problem(), CopyProblem::Lost);

    CopyText(Content(MaxTextSize));
    NewFetch(CopyKind::Text);
    ConnectAgain();
    got = Get();
    StartGiving([&] { Shutdown(giver.socket); });
    EXPECT_TRUE(got.get());
    EXPECT_EQ(fetch->Problem(), CopyProblem::Lost);
}

// Otherwise the other side would wait for another connection.
TEST_F(TransferBreaksTest, WhoeverStopsGivingSaysSo)
{
    for (const int most : {0, 3})
    {
        NewFetch(CopyKind::Files, nullptr, most > 0);
        const std::shared_ptr<Fetch> user = Fetch::Share(fetch);
        ConnectAgain();
        auto got = Get();
        std::atomic<int> sent{0};
        auto gives = std::async(std::launch::async,
                                [&]
                                {
                                    const GiveEnd end =
                                        Give(giver, given, [&] { ++sent; }, [&] { return most ? sent < most : !user->Listed(); });
                                    Shutdown(giver.socket);
                                    return end;
                                });
        EXPECT_TRUE(got.get()) << most;
        EXPECT_EQ(fetch->Problem(), CopyProblem::Lost);
        EXPECT_EQ(gives.get(), GiveEnd::Done);
    }
}

TEST_F(TransferBreaksTest, TheGiverKnowsHowItHasEnded)
{
    const auto give = [&] { return std::async(std::launch::async, [&] { return Give(giver, given, [] {}); }); };
    NewFetch();
    ConnectAgain();
    auto got = Get();
    EXPECT_EQ(give().get(), GiveEnd::Done);
    EXPECT_TRUE(got.get());

    for (const bool waits : {false, true})
    {
        ConnectAgain();
        auto how = give();
        EXPECT_EQ(Next(getter).type, Type::List);
        if (waits)
        {
            ASSERT_TRUE(Send(getter, Type::Wait));
            std::this_thread::sleep_for(50ms);
        }
        Shutdown(getter.socket);
        EXPECT_EQ(how.get(), waits ? GiveEnd::Broken : GiveEnd::Silent);
    }

    // The last words count only if the other side has heard them.
    fs::last_write_time(source / "small", FromSeconds(SomeTime));
    for (const bool answers : {false, true})
    {
        ConnectAgain();
        auto how = give();
        EXPECT_EQ(Next(getter).type, Type::List);
        ASSERT_TRUE(Send(getter, Type::Want, {7}));
        EXPECT_EQ(Next(getter).type, Type::Fail);
        if (answers)
        {
            ASSERT_TRUE(Send(getter, Type::End));
        }
        else Shutdown(getter.socket);
        EXPECT_EQ(how.get(), answers ? GiveEnd::Done : GiveEnd::Silent);
    }
    NewFetch();
    ConnectAgain();
    got = Get();
    EXPECT_EQ(give().get(), GiveEnd::Done);
    EXPECT_TRUE(got.get());
    EXPECT_EQ(fetch->Problem(), CopyProblem::Changed);

    ConnectAgain();
    auto how = give();
    auto refuses = std::async(std::launch::async, [&] { RefuseToTake(getter); });
    EXPECT_EQ(how.get(), GiveEnd::Done);
    Shutdown(giver.socket);
    refuses.get();
}

// The bytes of a part: from, size, number in the list, and 1 if the hash has to be that of everything up to there.
TEST_F(TransferBreaksTest, APartIsAnsweredWithJustThat)
{
    const auto part = [](uint64_t from, uint64_t size, uint32_t entry, uint32_t whole = 0)
    {
        Bytes bytes(24);
        std::memcpy(&bytes[0], &from, 8);
        std::memcpy(&bytes[8], &size, 8);
        std::memcpy(&bytes[16], &entry, 4);
        std::memcpy(&bytes[20], &whole, 4);
        return bytes;
    };
    ConnectAgain();
    StartGiving();
    EXPECT_EQ(Next(getter).type, Type::List);
    ASSERT_TRUE(Send(getter, Type::Part, part(1, 3, 0)));
    Frame frame = Next(getter);
    EXPECT_EQ(frame.type, Type::Block);
    EXPECT_EQ(std::string(frame.content.begin(), frame.content.end()), "mal");
    frame = Next(getter);
    EXPECT_EQ(frame.type, Type::End);
    EXPECT_EQ(frame.content, HashOf("mal"));
    ASSERT_TRUE(Send(getter, Type::Part, part(2, 2, 0, 1)));
    frame = Next(getter);
    EXPECT_EQ(std::string(frame.content.begin(), frame.content.end()), "al");
    EXPECT_EQ(Next(getter).content, HashOf("smal"));
    ASSERT_TRUE(Send(getter, Type::Part, part(4, 0, 2)));
    frame = Next(getter);
    EXPECT_EQ(frame.type, Type::End);
    EXPECT_EQ(frame.content, HashOf(""));

    const Bytes wrong[] = {part(0, 1, 3),          part(5, 1, 0),          part(6, 0, 0), part(0, 6, 0),
                           part(UINT64_MAX, 2, 0), part(1, UINT64_MAX, 0), {1, 2, 3}};
    for (const Bytes& bytes : wrong)
    {
        ConnectAgain();
        StartGiving();
        EXPECT_EQ(Next(getter).type, Type::List);
        ASSERT_TRUE(Send(getter, Type::Part, bytes));
        EXPECT_EQ(Next(getter).type, Type::None);
    }
}

// There is no room for the files: a program reads them while they come.
class DirectTest : public TransferTest
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(TransferTest::SetUp());
        WriteAll(source / "small", "small");
        WriteAll(source / "large", Content(Large));
        WriteAll(source / "empty", "");
        Copy({source / "small", source / "large", source / "empty"});
    }
    void TearDown() override
    {
        user.reset();
        if (fetch) fetch->Cancel();
        if (got.valid()) got.wait();
        TransferTest::TearDown();
    }

    void Begin()
    {
        MakeFetch();
        Connect();
        ASSERT_TRUE(user->WaitForList());
    }
    void MakeFetch()
    {
        // Its thread still uses the old one.
        if (got.valid()) got.wait();
        folder = root / ("got-" + std::to_string(++folders));
        fetch = std::make_shared<Fetch>(
            Ticket, CopyInfo{CopyKind::Files, 1}, folder, nullptr, [] {}, false, false,
            [this](uint64_t size)
            {
                asked = size;
                return Room::Direct;
            });
        user = Fetch::Share(fetch);
    }
    void Connect()
    {
        ConnectAgain();
        got = std::async(std::launch::async,
                         [this]
                         {
                             const bool ended = fetch->Receive(getter, [] { return false; });
                             Shutdown(getter.socket);
                             return ended;
                         });
        StartGiving();
    }
    // As Explorer does it.
    std::string ReadAllOf(size_t entry, uint64_t from = 0)
    {
        Fetch::Reader reader(user, entry);
        return ReadFrom(reader, entry, from);
    }
    std::string ReadFrom(Fetch::Reader& reader, size_t entry, uint64_t from, uint64_t most = UINT64_MAX)
    {
        std::string out;
        const uint64_t end = std::min(user->Entries()[entry].size, most);
        while (from < end)
        {
            std::string block(std::min<uint64_t>(end - from, LargestBlock), '\0');
            if (!reader.Read(from, block.data(), block.size())) return "failed after " + std::to_string(out.size());
            out += block;
            from += block.size();
        }
        return out;
    }
    uintmax_t OnTheDisk() const
    {
        uintmax_t size = 0;
        for (const auto& file : fs::recursive_directory_iterator(folder))
            if (file.is_regular_file()) size += file.file_size();
        return size;
    }

    static constexpr size_t Large = (40 << 20) + 5;
    std::atomic<uint64_t> asked{0};
    std::shared_ptr<Fetch> user;
    std::future<bool> got;
};

TEST_F(DirectTest, NothingComesToTheDisk)
{
    Begin();
    EXPECT_EQ(asked, Large + 5) << "it has to know whether there is room";
    EXPECT_TRUE(user->IsDirect(0));
    EXPECT_TRUE(user->IsDirect(1));
    EXPECT_FALSE(user->IsDirect(2)) << "an empty one needs no room";
    EXPECT_EQ(blocks, 0) << "nobody has read yet";
    EXPECT_EQ(ReadAllOf(0), "small");
    EXPECT_TRUE(ReadAllOf(1) == Content(Large));
    EXPECT_EQ(OnTheDisk(), 0U);
    EXPECT_TRUE(got.get());
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    EXPECT_EQ(fetch->State().percent, 100);
    EXPECT_EQ(fetch->SizeOnDisk(), 0U);
    EXPECT_FALSE(fetch->Drop(0ms)) << "there is nothing to delete";
    EXPECT_TRUE(Ends(giving));
}

#ifndef _WIN32
// All numbers have to be large enough for it. The file is mostly a hole, so it needs no room. On Windows it would.
TEST_F(DirectTest, TheEndOfAVeryLargeFileArrives)
{
    constexpr uint64_t Size = (uint64_t{250} << 30) + 123;
    const std::string last = Content(100'000);
    {
        std::ofstream out(source / "large", std::ios::binary);
        out.seekp(static_cast<std::streamoff>(Size - last.size()));
        out << last;
        ASSERT_TRUE(out.good());
    }
    Copy({source / "large"});
    ASSERT_NO_FATAL_FAILURE(Begin());
    EXPECT_EQ(asked, Size);
    EXPECT_EQ(user->Entries().at(0).size, Size);
    EXPECT_TRUE(ReadAllOf(0, Size - last.size()) == last);
}
#endif

// Explorer stands still: somebody has pressed Pause, or it asks something.
TEST_F(DirectTest, OnlyALittleComesAhead)
{
    Begin();
    Fetch::Reader reader(user, 1);
    std::string first(1000, '\0');
    ASSERT_TRUE(reader.Read(0, first.data(), first.size()));
    ASSERT_TRUE(WaitUntil([&] { return blocks * size_t{LargestBlock} >= 16U << 20; }));
    std::this_thread::sleep_for(100ms);
    const int before = blocks;
    EXPECT_LE(before * size_t{LargestBlock}, 17U << 20);
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(blocks, before);
    EXPECT_TRUE(first + ReadFrom(reader, 1, first.size()) == Content(Large));
}

TEST_F(DirectTest, SeveralCanReadAndGoBack)
{
    Begin();
    auto other = std::async(std::launch::async, [this] { return ReadAllOf(1); });
    Fetch::Reader reader(user, 1);
    const std::string content = Content(Large);
    EXPECT_TRUE(ReadFrom(reader, 1, 0, 3 << 20) == content.substr(0, 3 << 20));
    EXPECT_TRUE(ReadFrom(reader, 1, 100, 1 << 20) == content.substr(100, (1 << 20) - 100)) << "back";
    EXPECT_TRUE(ReadFrom(reader, 1, Large - 7) == content.substr(Large - 7)) << "to the end";
    EXPECT_EQ(ReadAllOf(0), "small") << "another file at the same time";
    EXPECT_TRUE(ReadFrom(reader, 1, 30 << 20) == content.substr(30 << 20));
    EXPECT_TRUE(other.get() == content);
    EXPECT_LE(fetch->State().percent, 100);
}

TEST_F(DirectTest, GoesOnAfterABrokenConnection)
{
    Begin();
    std::string out;
    auto reads = std::async(std::launch::async, [this] { return ReadAllOf(1); });
    for (const int most : {10, 30, 1})
    {
        ASSERT_TRUE(WaitUntil([&] { return blocks >= most; }));
        Shutdown(giver.socket);
        ASSERT_FALSE(got.get());
        EXPECT_TRUE(fetch->State().broken);
        Connect();
    }
    EXPECT_TRUE(reads.get() == Content(Large));
    EXPECT_EQ(ReadAllOf(0), "small");
    EXPECT_TRUE(got.get());
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
}

TEST_F(DirectTest, EndsWhenNobodyIsLeft)
{
    Begin();
    EXPECT_EQ(ReadAllOf(0), "small");
    EXPECT_EQ(got.wait_for(200ms), std::future_status::timeout) << "the program may still read the other one";
    user.reset();
    EXPECT_TRUE(got.get());
    EXPECT_FALSE(fetch->Failed());
}

TEST_F(DirectTest, CancelAndLossWakeUpWhoeverReads)
{
    for (const bool lost : {false, true})
    {
        Begin();
        Fetch::Reader reader(user, 1);
        ASSERT_EQ(ReadFrom(reader, 1, 0, 1000).size(), 1000U);
        auto reads = std::async(std::launch::async, [&] { return ReadFrom(reader, 1, 1000); });
        if (lost)
        {
            Shutdown(giver.socket);
            EXPECT_FALSE(got.get());
            fetch->GiveUp();
        }
        else
        {
            fetch->Cancel();
            EXPECT_TRUE(got.get());
        }
        reads.get(); // What is in the memory already may still come.
        EXPECT_EQ(fetch->Problem(), lost ? CopyProblem::Lost : CopyProblem::Cancelled);
    }
}

TEST_F(DirectTest, AChangeWithinTheSameSecondIsNoticed)
{
    const auto time = FromSeconds(SomeTime) + 100ms;
    fs::last_write_time(source / "large", time);
    Copy({source / "small", source / "large", source / "empty"});
    Begin();
    Fetch::Reader reader(user, 1);
    ASSERT_EQ(ReadFrom(reader, 1, 0, 1000).size(), 1000U);
    // Not while it is being read: that was always noticed.
    ASSERT_TRUE(WaitUntil([&] { return blocks * size_t{LargestBlock} >= 16U << 20; }));
    std::this_thread::sleep_for(100ms);
    WriteAll(source / "large", std::string(Large, 'x'));
    fs::last_write_time(source / "large", time + 1ms);
    EXPECT_EQ(ReadFrom(reader, 1, 1000).substr(0, 6), "failed");
    EXPECT_EQ(fetch->Problem(), CopyProblem::Changed);
}

// Some programs take all files at first, and read them one after another.
TEST_F(DirectTest, FilesThatNobodyReadsYetCostNothing)
{
    constexpr size_t Count = 30;
    std::vector<fs::path> many;
    for (size_t i = 0; i < Count; ++i)
    {
        many.push_back(source / ("many-" + std::to_string(i)));
        WriteAll(many.back(), "");
        fs::resize_file(many.back(), 20 << 20);
    }
    Copy(many);
    Begin();
    std::vector<std::unique_ptr<Fetch::Reader>> readers;
    for (size_t i = 0; i < Count; ++i) readers.push_back(std::make_unique<Fetch::Reader>(user, i));
    char byte = 1;
    ASSERT_TRUE(readers[7]->Read(0, &byte, 1));
    EXPECT_EQ(byte, 0);
    std::this_thread::sleep_for(200ms);
    EXPECT_LE(blocks * size_t{LargestBlock}, 17U << 20);
    // And if it looks at the beginning of each of them, there is a limit for all together.
    for (const auto& reader : readers) ASSERT_TRUE(reader->Read(0, &byte, 1));
    std::this_thread::sleep_for(200ms);
    EXPECT_LE(blocks * size_t{LargestBlock}, (64U + 16 + Count + 2) << 20);
    // Also then each of them gets what it asks for.
    std::string last(1 << 20, 'x');
    for (const auto& reader : readers) ASSERT_TRUE(reader->Read((20 << 20) - last.size(), last.data(), last.size()));
}

// Two programs: one reads a lot at once, the other one only a little.
TEST_F(DirectTest, NobodyWaitsForTheLargeReadOfAnother)
{
    Begin();
    Fetch::Reader large(user, 1);
    std::string content(Large, '\0');
    auto reads = std::async(std::launch::async, [&] { return large.Read(0, content.data(), content.size()); });
    ASSERT_TRUE(WaitUntil([&] { return blocks > 0; }));
    EXPECT_EQ(ReadAllOf(0), "small");
    EXPECT_LT(blocks * size_t{LargestBlock}, Large - (2 << 20)) << "only what was on its way already";
    EXPECT_TRUE(reads.get());
    EXPECT_TRUE(content == Content(Large));
}

TEST_F(DirectTest, ThousandsOfFilesAtOnceDoNotBlockEachOther)
{
    constexpr size_t Count = 1500;
    std::vector<fs::path> many;
    for (size_t i = 0; i < Count; ++i)
    {
        many.push_back(source / std::to_string(i));
        WriteAll(many.back(), "content " + std::to_string(i));
    }
    Copy(many);
    Begin();
    std::vector<std::unique_ptr<Fetch::Reader>> readers;
    for (size_t i = 0; i < Count; ++i) readers.push_back(std::make_unique<Fetch::Reader>(user, i));
    const auto start = Fetch::Clock::now();
    for (size_t i = 0; i < Count; ++i)
    {
        const std::string expected = "content " + user->Entries()[i].path;
        std::string content(user->Entries()[i].size, '\0');
        ASSERT_TRUE(readers[i]->Read(0, content.data(), content.size()));
        ASSERT_EQ(content, expected);
    }
    EXPECT_LT(Fetch::Clock::now() - start, 15s);
}

// It still asks for a lot when the other side says that it stops. Without that word it would wait for two minutes.
TEST_F(DirectTest, TheLastWordsOfTheGiverArrive)
{
    for (int i = 0; i < 10; ++i)
    {
        MakeFetch();
        std::atomic<bool> stops{false};
        ConnectAgain();
        got = std::async(std::launch::async,
                         [this]
                         {
                             const bool ended = fetch->Receive(getter, [] { return true; });
                             Shutdown(getter.socket);
                             return ended;
                         });
        auto gives = std::async(std::launch::async,
                                [&]
                                {
                                    Give(giver, given, [] {}, [&] { return !stops; });
                                    // As it is in the program: closed, and not only shut down.
                                    Close(std::exchange(giver.socket, NoSocket));
                                });
        ASSERT_TRUE(user->WaitForList());
        auto reads = std::async(std::launch::async, [this] { return ReadAllOf(1); });
        EXPECT_TRUE(WaitUntil([&] { return fetch->State().percent > 5; }));
        stops = true;
        EXPECT_TRUE(got.get()) << i;
        EXPECT_EQ(fetch->Problem(), CopyProblem::Lost);
        EXPECT_EQ(reads.get().substr(0, 6), "failed");
        gives.get();
        user.reset();
    }
}

// The user has answered "Skip" for one of them.
TEST_F(DirectTest, WhatWasLeftOutIsNoFailure)
{
    for (const bool says : {false, true})
    {
        Begin();
        EXPECT_EQ(ReadAllOf(0), "small");
        if (says) user->LeaveRest();
        else
        {
            EXPECT_EQ(got.wait_for(200ms), std::future_status::timeout);
            fetch->Fail(CopyProblem::Lost);
        }
        EXPECT_TRUE(got.get());
        EXPECT_FALSE(fetch->Failed());
        EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    }
}

// Two windows paste the same copy.
TEST_F(DirectTest, AReaderThatComesTooLateKnowsIt)
{
    Begin();
    EXPECT_FALSE(Fetch::Reader(user, 0).IsLate());
    EXPECT_EQ(ReadAllOf(0), "small");
    EXPECT_TRUE(ReadAllOf(1) == Content(Large));
    EXPECT_TRUE(got.get());
    EXPECT_TRUE(Fetch::Reader(user, 0).IsLate());
    EXPECT_EQ(ReadAllOf(0), "failed after 0");

    // In every moment of the end: whoever is not late gets everything.
    WriteAll(source / "other", "other");
    Copy({source / "small", source / "other"});
    for (int i = 0; i < 40; ++i)
    {
        Begin();
        EXPECT_EQ(ReadAllOf(1), "other");
        auto last = std::async(std::launch::async, [this] { return ReadAllOf(0); });
        int late = 0;
        for (int k = 0; k < 50 && !late; ++k)
        {
            Fetch::Reader reader(user, 0);
            if (reader.IsLate()) ++late;
            else ASSERT_EQ(ReadFrom(reader, 0, 0), "small");
        }
        last.get();
    }
}

TEST_F(DirectTest, KnowsHowMuchRoomItStillNeeds)
{
    Begin();
    EXPECT_EQ(fetch->RoomForTheRest(), 0U) << "nobody wants the content yet";
    EXPECT_EQ(ReadAllOf(0), "small");
    EXPECT_EQ(fetch->RoomForTheRest(), Large);
    user.reset();
    EXPECT_TRUE(got.get());
    EXPECT_EQ(fetch->RoomForTheRest(), 0U);
}

TEST_F(DirectTest, AChangedOrMissingFileIsNotInserted)
{
    Begin();
    fs::remove(source / "small");
    EXPECT_EQ(ReadAllOf(0), "failed after 0");
    EXPECT_FALSE(fetch->Ended()) << "the other one is still good";
    Fetch::Reader reader(user, 1);
    ASSERT_EQ(ReadFrom(reader, 1, 0, 1000).size(), 1000U);
    fs::last_write_time(source / "large", FromSeconds(SomeTime));
    EXPECT_EQ(ReadFrom(reader, 1, 1000).substr(0, 6), "failed");
    EXPECT_EQ(fetch->Problem(), CopyProblem::Changed);
}

// A real Fetch, and a giver written here, which does not always keep to the rules.
class GetterTest : public TransferTest
{
protected:
    void SendList(const CopyList& list, CopyKind offered = CopyKind::Files)
    {
        NewFetch(offered);
        StartGetting();
        ASSERT_TRUE(Send(giver, Type::List, ListToBytes(list)));
    }

    // Until it has asked for the content.
    void Offer(const CopyList& list, CopyKind offered = CopyKind::Files)
    {
        ASSERT_NO_FATAL_FAILURE(SendList(list, offered));
        const Frame frame = Next(giver);
        ASSERT_EQ(frame.type, Type::Want);
        want = frame.content;
    }

    bool SendBlock(const std::string& content) { return Send(giver, Type::Block, ToBytes(content)); }
    bool SendFile(const std::string& content) { return SendBlock(content) && Send(giver, Type::End, HashOf(content)); }

    // And the giver must not wait for it: a wrong frame is the end at once.
    void ExpectProblem(CopyProblem problem)
    {
        ASSERT_TRUE(Ends(getting));
        EXPECT_TRUE(fetch->Ended());
        EXPECT_TRUE(fetch->Failed());
        EXPECT_FALSE(fetch->WaitForAll());
        EXPECT_EQ(fetch->Problem(), problem);
    }

    std::future<bool> WaitFor(size_t entry, uint64_t end)
    {
        return std::async(std::launch::async, [=, this] { return fetch->WaitFor(entry, end); });
    }
    static bool StillWaits(const std::future<bool>& waiting) { return waiting.wait_for(30ms) == std::future_status::timeout; }

    Bytes want;
};

TEST_F(GetterTest, TheListIsThereBeforeTheContent)
{
    NewFetch();
    auto waiting = std::async(std::launch::async, [this] { return fetch->WaitForList(); });
    StartGetting();
    EXPECT_TRUE(StillWaits(waiting));
    const CopyList list = ListOf({FolderOf("folder"), FileOf("folder/file", 1000), FileOf("empty", 0)});
    ASSERT_TRUE(Send(giver, Type::List, ListToBytes(list)));
    EXPECT_TRUE(waiting.get());
    EXPECT_EQ(fetch->Entries(), list.entries);
    EXPECT_EQ(fetch->From(), "PC");
    EXPECT_FALSE(fetch->Ended());
    // These do not need the other computer.
    EXPECT_TRUE(fetch->WaitFor(0, 0));
    EXPECT_TRUE(fetch->WaitFor(2, 0));
    EXPECT_FALSE(fetch->WaitFor(3, 0)) << "there are only three";
}

TEST_F(GetterTest, AsksOnlyForWhatItCanTake)
{
    std::vector<FileEntry> entries{FolderOf("folder"), FileOf("folder/0", 1), FileOf("empty", 0),
                                   FileOf(std::string(300, 'x'), 1)};
    for (int i = 0; i < 5; ++i) entries.push_back(FileOf(std::to_string(i), 1));
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf(entries)));
    EXPECT_THAT(want, ElementsAre(0b11110010, 0b1)) << "one bit for each, the first one is the lowest";
    for (const char* const content : {"a", "b", "c", "d", "e", "f"}) ASSERT_TRUE(SendFile(content));
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(ReadAll(folder / "folder" / "0"), "a");
    for (int i = 0; i < 5; ++i) EXPECT_EQ(ReadAll(folder / std::to_string(i)), std::string(1, static_cast<char>('b' + i)));
}

TEST_F(GetterTest, WaitsOnlyForTheBytesThatAreNeeded)
{
    const std::string content = Content(3000);
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("first", content.size()), FileOf("second", 10)})));
    auto thousand = WaitFor(0, 1000), more = WaitFor(0, 1001), whole = WaitFor(0, 3000), tooMuch = WaitFor(0, 9999),
         second = WaitFor(1, 1);
    EXPECT_TRUE(StillWaits(thousand));
    ASSERT_TRUE(SendBlock(content.substr(0, 1000)));
    EXPECT_TRUE(thousand.get());
    EXPECT_EQ(Got(0).substr(0, 1000), content.substr(0, 1000));
    EXPECT_EQ(Got(0).size(), content.size()) << "a program can see how much room it needs";
    EXPECT_TRUE(StillWaits(more));

    ASSERT_TRUE(SendBlock(content.substr(1000)));
    EXPECT_TRUE(more.get());
    EXPECT_TRUE(fetch->WaitFor(0, 2999));
    // All of it is there, but nobody knows yet whether it is right.
    EXPECT_TRUE(StillWaits(whole));
    EXPECT_TRUE(StillWaits(tooMuch));
    ASSERT_TRUE(Send(giver, Type::End, HashOf(content)));
    EXPECT_TRUE(whole.get());
    EXPECT_TRUE(tooMuch.get());

    EXPECT_TRUE(StillWaits(second));
    ASSERT_TRUE(SendFile("0123456789"));
    EXPECT_TRUE(second.get());
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_TRUE(fetch->WaitFor(0, 1)) << "the files before stay";
}

TEST_F(GetterTest, AWrongHashIsNoticed)
{
    const std::string content = Content(3000);
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("file", content.size())})));
    auto whole = WaitFor(0, content.size());
    ASSERT_TRUE(SendBlock(content));
    Bytes hash = HashOf(content);
    hash.back() ^= 1;
    ASSERT_TRUE(Send(giver, Type::End, hash));
    EXPECT_FALSE(whole.get());
    ExpectProblem(CopyProblem::Changed);
}

TEST_F(GetterTest, HalfAHashIsNotEnough)
{
    for (const size_t size : {size_t{0}, size_t{31}, size_t{33}})
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
        ASSERT_NO_FATAL_FAILURE(Offer(TextList(4), CopyKind::Text));
        Bytes hash = HashOf("text");
        hash.resize(size);
        ASSERT_TRUE(SendBlock("text"));
        ASSERT_TRUE(Send(giver, Type::End, hash));
        ExpectProblem(CopyProblem::Changed);
    }
}

TEST_F(GetterTest, AFileHasTheSizeThatWasPromised)
{
    // One byte too many, at once and with the last block.
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("file", 3000)})));
    ASSERT_TRUE(SendBlock(Content(3001)));
    ExpectProblem(CopyProblem::Refused);
    EXPECT_FALSE(fs::exists(folder / "file")) << "it must not fill the disk";

    ASSERT_NO_FATAL_FAILURE(ConnectAgain());
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("file", 3000)})));
    ASSERT_TRUE(SendBlock(Content(3000)));
    ASSERT_TRUE(SendBlock("x"));
    ExpectProblem(CopyProblem::Refused);

    ASSERT_NO_FATAL_FAILURE(ConnectAgain());
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("file", 3000)})));
    ASSERT_TRUE(SendFile(Content(2999)));
    ExpectProblem(CopyProblem::Changed);
}

// Otherwise these could go on forever.
TEST_F(GetterTest, AnEmptyBlockIsRefused)
{
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("file", 3000)})));
    ASSERT_TRUE(SendBlock(""));
    ExpectProblem(CopyProblem::Refused);
}

TEST_F(GetterTest, DoesNotWaitForAFrameThatIsTooLarge)
{
    NewFetch();
    StartGetting();
    ASSERT_TRUE(SendHead(giver, Type::List, LargestList + 1));
    ExpectProblem(CopyProblem::Lost);

    ASSERT_NO_FATAL_FAILURE(ConnectAgain());
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("file", 3'000'000)})));
    ASSERT_TRUE(SendHead(giver, Type::Block, LargestBlock + 1));
    ExpectProblem(CopyProblem::Lost);
}

TEST_F(GetterTest, TakesTheLargestBlock)
{
    const std::string content = Content(LargestBlock);
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("file", content.size())})));
    ASSERT_TRUE(SendFile(content));
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_TRUE(Got(0) == content);
}

TEST_F(GetterTest, AForgedFrameIsTheEnd)
{
    // Somebody on the way has changed one bit: of the head, then of the content.
    for (const size_t at : {size_t{0}, size_t{24}, size_t{24 + 4}})
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
        ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("file", 4)})));
        const uint32_t head[2] = {static_cast<uint32_t>(Type::Block), 4};
        Bytes wire(24 + 4 + 16);
        giver.tx.Seal(reinterpret_cast<const uint8_t*>(head), sizeof(head), wire.data());
        giver.tx.Seal(reinterpret_cast<const uint8_t*>("text"), 4, &wire[24]);
        wire[at] ^= 1;
        ASSERT_TRUE(SendAll(giver.socket, wire.data(), wire.size()));
        ExpectProblem(CopyProblem::Lost);
        EXPECT_FALSE(fs::exists(folder / "file")) << at;
    }
}

TEST_F(GetterTest, TheConnectionEndsInTheMiddle)
{
    // Before the list, in front of a block, inside a block, and only the hash is missing.
    const std::vector<std::function<void()>> beginnings{
        [&]
        {
            NewFetch();
            StartGetting();
        },
        [&] { Offer(ListOf({FileOf("file", 4)})); },
        [&]
        {
            Offer(ListOf({FileOf("file", 4)}));
            EXPECT_TRUE(SendHead(giver, Type::Block, 4));
            EXPECT_TRUE(SendAll(giver.socket, "half", 4));
        },
        [&]
        {
            Offer(ListOf({FileOf("file", 4)}));
            EXPECT_TRUE(SendBlock("text"));
        },
    };
    for (const auto& begin : beginnings)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
        begin();
        auto whole = WaitFor(0, 4);
        Shutdown(giver.socket);
        EXPECT_FALSE(whole.get());
        ExpectProblem(CopyProblem::Lost);
    }
}

TEST_F(GetterTest, SkipIsNotTheEnd)
{
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("first", 4), FileOf("second", 4)})));
    auto first = WaitFor(0, 1);
    ASSERT_TRUE(Send(giver, Type::Skip));
    EXPECT_FALSE(first.get());
    ASSERT_TRUE(SendFile("text"));
    EXPECT_TRUE(fetch->WaitFor(1, 4));
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::LeftOut);
    EXPECT_THAT(fetch->Tops(), ElementsAre(folder / "second"));
}

// InputHop itself skips a file only at its beginning, but the getter takes it here too and deletes the file.
TEST_F(GetterTest, NothingOfASkippedFileIsThere)
{
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("file", 3000)})));
    ASSERT_TRUE(SendBlock(Content(1000)));
    ASSERT_TRUE(Send(giver, Type::Skip));
    EXPECT_FALSE(fetch->WaitForAll()) << "it was the only one";
    EXPECT_FALSE(fs::exists(folder / "file"));
    EXPECT_FALSE(fetch->WaitFor(0, 1000));
}

TEST_F(GetterTest, TellsWhyTheOtherSideHasStopped)
{
    for (int number = 0; number < 256; number += number < 12 ? 1 : 81)
        for (const bool listFirst : {false, true})
        {
            ASSERT_NO_FATAL_FAILURE(ConnectAgain());
            if (listFirst) ASSERT_NO_FATAL_FAILURE(Offer(TextList(4), CopyKind::Text));
            else
            {
                NewFetch(CopyKind::Text);
                StartGetting();
            }
            ASSERT_TRUE(Send(giver, Type::Fail, {static_cast<uint8_t>(number)}));
            // What this version does not know.
            const bool known = number > 0 && number <= static_cast<int>(CopyProblem::Cancelled);
            ExpectProblem(known ? static_cast<CopyProblem>(number) : CopyProblem::Refused);
        }
    for (const Bytes& wrong : {Bytes{}, Bytes{2, 2}})
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
        NewFetch();
        StartGetting();
        ASSERT_TRUE(Send(giver, Type::Fail, wrong));
        ExpectProblem(CopyProblem::Refused);
    }
}

// The system was told already what it is.
TEST_F(GetterTest, TextAndFilesAreNotExchanged)
{
    ASSERT_NO_FATAL_FAILURE(SendList(TextList(4), CopyKind::Files));
    ExpectProblem(CopyProblem::Refused);
    EXPECT_FALSE(fs::exists(folder));

    ASSERT_NO_FATAL_FAILURE(ConnectAgain());
    ASSERT_NO_FATAL_FAILURE(SendList(ListOf({FileOf("file", 4)}), CopyKind::Text));
    ExpectProblem(CopyProblem::Refused);

    // One file or one folder is no difference.
    ASSERT_NO_FATAL_FAILURE(ConnectAgain());
    ASSERT_NO_FATAL_FAILURE(SendList(ListOf({FileOf("empty", 0)}), CopyKind::Folder));
    EXPECT_TRUE(fetch->WaitForAll());
}

TEST_F(GetterTest, NoNameLeadsOutOfTheFolder)
{
    const std::vector<std::vector<FileEntry>> lists{
        {FileOf("../out", 0)},
        {FolderOf(".."), FileOf("../out", 0)},
        {FolderOf("folder"), FileOf("folder/../../out", 0)},
        {FolderOf("folder"), FolderOf("folder/.."), FileOf("folder/../out", 0)},
        {FileOf((root / "out").generic_string(), 0)},
        {FolderOf(""), FileOf("/out", 0)},
        {FolderOf("."), FileOf("./out", 0)},
        {FileOf("unknown/out", 0)},
        {FileOf("file", 0), FileOf("file/out", 0)},
        {FileOf("twice", 0), FileOf("twice", 0)},
        {FileOf(std::string("out\0.txt", 8), 0)},
    };
    for (const std::vector<FileEntry>& entries : lists)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
        // Something harmless in front of it must not help.
        CopyList list = ListOf({FileOf("harmless", 0)});
        list.entries.insert(list.entries.end(), entries.begin(), entries.end());
        ASSERT_NO_FATAL_FAILURE(SendList(list));
        ExpectProblem(CopyProblem::Refused);
        EXPECT_FALSE(fs::exists(folder)) << "nothing is written for a list that is refused";
        EXPECT_FALSE(fs::exists(root / "out")) << entries.back().path;
    }
}

TEST_F(GetterTest, ABrokenListIsRefused)
{
    Bytes list = ListToBytes(ListOf({FileOf("file", 4)}));
    list.pop_back();
    for (const Bytes& wrong : {Bytes{}, Bytes(100, 0xFF), list})
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
        NewFetch();
        StartGetting();
        ASSERT_TRUE(Send(giver, Type::List, wrong));
        ExpectProblem(CopyProblem::Refused);
    }
}

TEST_F(GetterTest, AFrameInTheWrongPlaceIsRefused)
{
    for (const Type type : {Type::Ask, Type::Want, Type::Block, Type::End, Type::Skip, Type::None, Type::Unknown})
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
        NewFetch();
        StartGetting();
        ASSERT_TRUE(Send(giver, type, {1}));
        ExpectProblem(CopyProblem::Refused);
    }
    for (const Type type : {Type::Ask, Type::List, Type::Want, Type::None, Type::Unknown})
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
        ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("file", 4)})));
        ASSERT_TRUE(Send(giver, type, {1}));
        ExpectProblem(CopyProblem::Refused);
    }
}

TEST_F(GetterTest, TooMuchIsRefusedBeforeItComes)
{
    ASSERT_NO_FATAL_FAILURE(SendList(ListOf({FileOf("a", CopyLimits{}.Bytes()), FileOf("b", 1)})));
    ExpectProblem(CopyProblem::TooLarge);
    ASSERT_NO_FATAL_FAILURE(ConnectAgain());
    ASSERT_NO_FATAL_FAILURE(SendList(TextList(MaxTextSize + 1), CopyKind::Text));
    ExpectProblem(CopyProblem::TooLarge);

    if (fs::space(root).available > CopyLimits{}.Bytes()) return; // Then everything that is allowed has space here.
    ASSERT_NO_FATAL_FAILURE(ConnectAgain());
    ASSERT_NO_FATAL_FAILURE(SendList(ListOf({FileOf("a", CopyLimits{}.Bytes())})));
    ExpectProblem(CopyProblem::NoSpace);
}

// The host tells them to every computer, see CopyRouter::SetLimits.
TEST_F(GetterTest, TheLimitsCanBeOthers)
{
    const auto get = [&](const CopyLimits& limits)
    {
        ConnectAgain();
        folder = root / ("limited-" + std::to_string(++folders));
        fetch = std::make_shared<Fetch>(
            Ticket, CopyInfo{CopyKind::Files, 1}, folder, nullptr, [] {}, true, true, std::function<Room(uint64_t)>(), limits);
        StartGetting();
        return Send(giver, Type::List, ListToBytes(ListOf({FileOf("a", 1), FileOf("b", 1)})));
    };
    ASSERT_TRUE(get({.files = 1}));
    ExpectProblem(CopyProblem::TooLarge);
    ASSERT_TRUE(get({.files = 2}));
    EXPECT_EQ(Next(giver).type, Type::Want);
}

// As long as the other computer is looking for its files.
TEST_F(GetterTest, HasPatience)
{
    NewFetch(CopyKind::Text);
    StartGetting();
    ASSERT_TRUE(AskForPatience(giver));
    ASSERT_TRUE(Send(giver, Type::Wait));
    ASSERT_TRUE(Send(giver, Type::List, ListToBytes(TextList(4))));
    EXPECT_EQ(Next(giver).type, Type::Want);
    ASSERT_TRUE(SendBlock("te"));
    ASSERT_TRUE(Send(giver, Type::Wait));
    ASSERT_TRUE(SendBlock("xt"));
    ASSERT_TRUE(Send(giver, Type::End, HashOf("text")));
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Text(), "text");
}

TEST_F(GetterTest, WaitsForItsTurnAndSaysSo)
{
    turn = false;
    ASSERT_NO_FATAL_FAILURE(SendList(ListOf({FileOf("file", 4)})));
    EXPECT_TRUE(fetch->WaitForList()) << "the list does not wait for its turn";
    EXPECT_FALSE(WaitReadable(giver.socket, 50));
    // Otherwise the giver would think after a while that nobody is there.
    Frame frame = Next(giver);
    EXPECT_EQ(frame.type, Type::Wait);
    turn = true;
    frame = Next(giver);
    EXPECT_EQ(frame.type, Type::Want);
    ASSERT_TRUE(SendFile("text"));
    EXPECT_TRUE(fetch->WaitForAll());
}

TEST_F(GetterTest, TextDoesNotWaitForItsTurn)
{
    turn = false;
    ASSERT_NO_FATAL_FAILURE(Offer(TextList(4), CopyKind::Text));
    ASSERT_TRUE(SendFile("text"));
    EXPECT_TRUE(fetch->WaitForAll());
}

TEST_F(GetterTest, CancelBeforeTheConnection)
{
    NewFetch();
    auto list = std::async(std::launch::async, [this] { return fetch->WaitForList(); });
    auto all = std::async(std::launch::async, [this] { return fetch->WaitForAll(); });
    fetch->Cancel();
    EXPECT_FALSE(list.get());
    EXPECT_FALSE(all.get());
    StartGetting();
    EXPECT_EQ(Next(giver).type, Type::End) << "otherwise the other side would come back";
    Shutdown(giver.socket);
    ExpectProblem(CopyProblem::Cancelled);
    EXPECT_FALSE(fs::exists(folder));
}

TEST_F(GetterTest, CancelBeforeTheList)
{
    NewFetch();
    StartGetting();
    auto file = WaitFor(0, 1);
    EXPECT_TRUE(StillWaits(file));
    fetch->Cancel();
    EXPECT_FALSE(file.get());
    ExpectProblem(CopyProblem::Cancelled);
    EXPECT_EQ(Next(giver).type, Type::None) << "the giver notices it too";
}

TEST_F(GetterTest, CancelWhileItWaitsForItsTurn)
{
    turn = false;
    ASSERT_NO_FATAL_FAILURE(SendList(ListOf({FileOf("file", 4)})));
    ASSERT_TRUE(fetch->WaitForList());
    auto file = WaitFor(0, 1);
    fetch->Cancel();
    EXPECT_FALSE(file.get());
    ExpectProblem(CopyProblem::Cancelled);
    EXPECT_EQ(Next(giver).type, Type::None) << "nothing was asked for";
}

TEST_F(GetterTest, CancelInTheMiddleOfAFile)
{
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("file", 4)})));
    ASSERT_TRUE(SendBlock("te"));
    ASSERT_TRUE(fetch->WaitFor(0, 2));
    auto whole = WaitFor(0, 4);
    fetch->Cancel();
    EXPECT_FALSE(whole.get());
    ExpectProblem(CopyProblem::Cancelled);
    EXPECT_FALSE(fetch->WaitFor(0, 2));
    EXPECT_EQ(Next(giver).type, Type::None);
}

// Some programs look at the names without a paste. Then nothing more may be sent.
class ListOnlyTest : public GetterTest
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(GetterTest::SetUp());
        NewFetch(CopyKind::Files, nullptr, false);
        user = Fetch::Share(fetch);
        StartGetting();
        ASSERT_TRUE(Send(giver, Type::List, ListToBytes(ListOf({FileOf("file", 4), FileOf("empty", 0)}))));
        ASSERT_TRUE(user->WaitForList());
    }

    bool SomethingComes() const { return WaitReadable(giver.socket, 50); }
    void ExpectWant()
    {
        const Frame frame = Next(giver);
        EXPECT_EQ(frame.type, Type::Want);
    }

    std::shared_ptr<Fetch> user;
};

TEST_F(ListOnlyTest, NothingIsAskedForUntilSomebodyBegins)
{
    EXPECT_EQ(user->Entries().size(), 2U);
    EXPECT_FALSE(SomethingComes());
    EXPECT_FALSE(user->Begun());
    user->Begin();
    ASSERT_TRUE(user->Begun());
    EXPECT_GE(*user->Begun(), user->MadeAt());
    ExpectWant();
    ASSERT_TRUE(SendFile("text"));
    EXPECT_TRUE(user->WaitForAll());
}

TEST_F(ListOnlyTest, WhoeverWaitsForAFileBegins)
{
    auto waiting = WaitFor(0, 1);
    ExpectWant();
    ASSERT_TRUE(SendFile("text"));
    EXPECT_TRUE(waiting.get());
}

TEST_F(ListOnlyTest, WhoeverWaitsForAllBegins)
{
    auto waiting = std::async(std::launch::async, [this] { return user->WaitForAll(); });
    ExpectWant();
    ASSERT_TRUE(SendFile("text"));
    EXPECT_TRUE(waiting.get());
}

TEST_F(ListOnlyTest, EndsWhenNobodyCanWantItAnyMore)
{
    std::shared_ptr<Fetch> another = Fetch::Share(fetch);
    user.reset();
    EXPECT_FALSE(SomethingComes());
    EXPECT_FALSE(fetch->Ended()) << "there is still another one";
    another.reset();
    ExpectProblem(CopyProblem::Cancelled);
    EXPECT_EQ(Next(giver).type, Type::End) << "so the other side does not come back";
    EXPECT_EQ(Next(giver).type, Type::None);
}

TEST_F(ListOnlyTest, GoesOnWithoutThemWhenSomebodyHasBegun)
{
    user->Begin();
    user.reset();
    ExpectWant();
    ASSERT_TRUE(SendFile("text"));
    EXPECT_TRUE(fetch->WaitForAll());
}

TEST_F(ListOnlyTest, WhoeverHasItKeepsTheFiles)
{
    user->Begin();
    ExpectWant();
    ASSERT_TRUE(SendFile("text"));
    ASSERT_TRUE(user->WaitForAll());
    ASSERT_TRUE(Ends(getting));
    fetch.reset();
    EXPECT_EQ(ReadAll(user->PathOf(0)), "text");
    user.reset();
    EXPECT_FALSE(fs::exists(folder));
}

// Nothing is sent before the paste, see docs/ADR/008_Clipboard.md. For files it is so.
TEST_F(GetterTest, TextIsNotAskedForBeforeSomebodyBegins)
{
    NewFetch(CopyKind::Text, nullptr, false);
    const std::shared_ptr<Fetch> user = Fetch::Share(fetch);
    StartGetting();
    ASSERT_TRUE(Send(giver, Type::List, ListToBytes(TextList(4))));
    ASSERT_TRUE(user->WaitForList());
    EXPECT_FALSE(WaitReadable(giver.socket, 50));
    EXPECT_FALSE(user->Begun());
}

// A folder with many files: making them takes a while, and here somebody cancels in this time.
class ManyFilesTest : public GetterTest
{
protected:
    void CancelWhileThePlacesAreMade()
    {
        std::vector<FileEntry> entries;
        entries.reserve(Count);
        for (int i = 0; i < Count; ++i) entries.push_back(FileOf(std::to_string(i), 0));
        list = ListOf(entries);
        ASSERT_NO_FATAL_FAILURE(SendList(list));
        while (!fs::exists(folder / "0") && !fetch->Ended()) std::this_thread::yield();
        ASSERT_FALSE(fetch->Ended());
        fetch->Cancel();
    }

    static constexpr int Count = 1000;
    CopyList list;
};

// ThreadSanitizer: State reads m_topOf while MakePlaces still adds to it.
TEST_F(ManyFilesTest, TheStateCanBeAskedForRightAfterCancel)
{
    ASSERT_NO_FATAL_FAILURE(CancelWhileThePlacesAreMade());
    while (getting.wait_for(0s) != std::future_status::ready) EXPECT_EQ(fetch->State().problem, CopyProblem::Cancelled);
    ExpectProblem(CopyProblem::Cancelled);
}

// ThreadSanitizer: TakeOver reads m_entries of the old one while its MakePlaces still adds to it.
TEST_F(ManyFilesTest, TheNextPasteCanBeginRightAfterCancel)
{
    ASSERT_NO_FATAL_FAILURE(CancelWhileThePlacesAreMade());
    Fetch next(Ticket, {CopyKind::Files, 1}, root / "next", fetch, [] {});
    Session nextGiver, nextGetter;
    ASSERT_NO_FATAL_FAILURE(MakePair(nextGetter.socket, nextGiver.socket));
    nextGiver.tx.Init({});
    nextGetter.rx.Init({});
    ASSERT_TRUE(Send(nextGiver, Type::List, ListToBytes(list)));
    if (!next.Receive(nextGetter, [] { return true; })) next.GiveUp();
    EXPECT_TRUE(next.WaitForAll());
    Close(nextGiver.socket);
    Close(nextGetter.socket);
}

TEST_F(GetterTest, ThePercentAreThoseOfAllBytes)
{
    std::mutex mutex;
    std::vector<int> news;
    onNews = [&]
    {
        const std::scoped_lock lock(mutex);
        news.push_back(fetch->State().percent);
    };
    ASSERT_NO_FATAL_FAILURE(Offer(
        ListOf({FileOf("a", 100), FolderOf("folder"), FileOf("folder/b", 100), FileOf("folder/c", 100), FileOf("d", 100)})));
    const std::string content = Content(100);
    const auto expect = [&](int current, int percent)
    {
        const CopyState state = fetch->State();
        EXPECT_EQ(state.getting, (CopyInfo{CopyKind::Files, 3})) << "what is inside the folder does not count";
        EXPECT_EQ(state.current, current);
        EXPECT_EQ(state.percent, percent);
        EXPECT_EQ(state.problem, CopyProblem::None);
    };
    expect(1, 0);
    ASSERT_TRUE(SendFile(content) && SendBlock(content.substr(0, 40)));
    ASSERT_TRUE(fetch->WaitFor(2, 40));
    expect(2, 35);
    ASSERT_TRUE(SendBlock(content.substr(40)) && Send(giver, Type::End, HashOf(content)) && SendBlock(content.substr(0, 99)));
    ASSERT_TRUE(fetch->WaitFor(3, 99));
    expect(2, 74);
    ASSERT_TRUE(SendBlock(content.substr(99)) && Send(giver, Type::End, HashOf(content)) && SendBlock(content.substr(0, 1)));
    ASSERT_TRUE(fetch->WaitFor(4, 1));
    expect(3, 75);
    ASSERT_TRUE(SendBlock(content.substr(1)) && Send(giver, Type::End, HashOf(content)));
    ASSERT_TRUE(fetch->WaitForAll());
    expect(3, 100);
    ASSERT_TRUE(Ends(getting));
    EXPECT_TRUE(std::ranges::is_sorted(news)) << "they never go back";
    EXPECT_EQ(news.back(), 100);
}

// Only while something comes: the window shows nothing for a speed of 0.
TEST_F(GetterTest, SaysHowFastItComes)
{
    constexpr int Blocks = 30;
    const std::string block = Content(50'000);
    ASSERT_NO_FATAL_FAILURE(Offer(ListOf({FileOf("file", (Blocks + 1) * block.size())})));
    EXPECT_EQ(fetch->State().speed, 0U) << "nobody knows it yet";
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < Blocks; ++i)
    {
        ASSERT_TRUE(SendBlock(block));
        // It counts from the moment when the first one is there.
        if (i == 0)
        {
            ASSERT_TRUE(fetch->WaitFor(0, block.size()));
        }
        std::this_thread::sleep_for(50ms);
    }
    ASSERT_TRUE(fetch->WaitFor(0, Blocks * block.size()));
    // Never more than what was sent since then. How much less, depends on how busy this computer is.
    const uint32_t speed = fetch->State().speed;
    EXPECT_GT(speed, 0U);
    EXPECT_LE(speed, block.size() * 20 / 1024 * 11 / 10);
    EXPECT_GE(std::chrono::steady_clock::now() - start, 1500ms);
    Shutdown(giver.socket);
    ASSERT_TRUE(Ends(getting));
    EXPECT_EQ(fetch->State().speed, 0U) << "nothing comes any more";
}

// A real Give, and a getter written here.
class GiverTest : public TransferTest
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(TransferTest::SetUp());
        CopyAlso("a", "1");
        CopyAlsoFolder("folder");
        CopyAlso("folder/b", Content(300'000));
        CopyAlso("empty", "");
        CopyAlso("c", "3");
    }

    void TakeList()
    {
        StartGiving();
        const Frame frame = Next(getter);
        ASSERT_EQ(frame.type, Type::List);
        CopyList list;
        ASSERT_TRUE(ListFromBytes(frame.content, list));
        EXPECT_EQ(list, given.list);
    }

    // Empty if it has not come as it should.
    std::optional<std::string> TakeFile()
    {
        std::string content;
        for (;;)
        {
            const Frame frame = Next(getter);
            if (frame.type == Type::End) return frame.content == HashOf(content) ? std::optional(content) : std::nullopt;
            if (frame.type != Type::Block || frame.content.empty() || frame.content.size() > LargestBlock) return {};
            content.append(frame.content.begin(), frame.content.end());
        }
    }
};

TEST_F(GiverTest, GivesOnlyWhatIsWanted)
{
    ASSERT_NO_FATAL_FAILURE(TakeList());
    ASSERT_TRUE(Send(getter, Type::Wait));
    ASSERT_TRUE(Send(getter, Type::Wait));
    ASSERT_TRUE(Send(getter, Type::Want, {0b10100}));
    EXPECT_TRUE(TakeFile() == Content(300'000));
    EXPECT_EQ(TakeFile(), "3");
    EXPECT_FALSE(WaitReadable(getter.socket, 30)) << "that was all";
    Shutdown(getter.socket);
    EXPECT_TRUE(Ends(giving));
    EXPECT_EQ(blocks, 3);
}

TEST_F(GiverTest, GivesNothingForAWrongAnswer)
{
    const std::vector<Frame> wrong{
        {Type::Want, {}}, {Type::Want, {0xFF, 0xFF}}, {Type::List, {0xFF}}, {Type::Fail, {9}}, {Type::Unknown, {0xFF}}};
    for (const Frame& answer : wrong)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
        ASSERT_NO_FATAL_FAILURE(TakeList());
        ASSERT_TRUE(Send(getter, answer.type, answer.content));
        EXPECT_EQ(Next(getter).type, Type::None);
        EXPECT_TRUE(Ends(giving));
        EXPECT_EQ(blocks, 0);
    }
    // One that would be larger than the answer for the longest list.
    ASSERT_NO_FATAL_FAILURE(ConnectAgain());
    ASSERT_NO_FATAL_FAILURE(TakeList());
    ASSERT_TRUE(SendHead(getter, Type::Want, LargestLimits.files / 8 + 1));
    EXPECT_EQ(Next(getter).type, Type::None);
    EXPECT_TRUE(Ends(giving));
}

TEST_F(GiverTest, StopsWhenTheOtherSideHasGone)
{
    constexpr int Total = 100;
    WriteAll(source / "large", "");
    fs::resize_file(source / "large", uintmax_t{Total} * LargestBlock);
    Copy({source / "large"});
    ASSERT_NO_FATAL_FAILURE(TakeList());
    ASSERT_TRUE(Send(getter, Type::Want, {1}));
    ASSERT_EQ(Next(getter).type, Type::Block);
    Shutdown(getter.socket);
    EXPECT_TRUE(Ends(giving));
    EXPECT_LT(blocks, Total);
}

TEST_F(GiverTest, SaysWhichFileCannotBeRead)
{
    fs::remove(given.places[0]);
    ASSERT_NO_FATAL_FAILURE(TakeList());
    ASSERT_TRUE(Send(getter, Type::Want, {0b10001}));
    const Frame frame = Next(getter);
    EXPECT_EQ(frame.type, Type::Skip);
    EXPECT_EQ(TakeFile(), "3");
}

TEST_F(GiverTest, SaysThatAFileHasChanged)
{
    WriteAll(given.places[0], "12");
    // Linux counts only every few milliseconds, and the first content is not older.
    fs::last_write_time(given.places[0], FromSeconds(SomeTime + 1));
    ASSERT_NO_FATAL_FAILURE(TakeList());
    ASSERT_TRUE(Send(getter, Type::Want, {0b10001}));
    const Frame frame = Next(getter);
    EXPECT_EQ(frame.type, Type::Fail);
    EXPECT_THAT(frame.content, ElementsAre(static_cast<uint8_t>(CopyProblem::Changed)));
    EXPECT_FALSE(WaitReadable(getter.socket, 30)) << "nothing comes after it";
}

TEST_F(GiverTest, AnEmptyTextIsOnlyItsHash)
{
    CopyText("");
    ASSERT_NO_FATAL_FAILURE(TakeList());
    ASSERT_TRUE(Send(getter, Type::Want, {1}));
    EXPECT_EQ(TakeFile(), "");
    EXPECT_EQ(blocks, 0);
}

TEST_F(TransferTest, TheGiverCanRefuse)
{
    for (const CopyProblem problem : {CopyProblem::Gone, CopyProblem::TooLarge, CopyProblem::LeftOut})
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
        NewFetch();
        StartGetting();
        giving = std::async(std::launch::async, [&] { RefuseToGive(giver, problem); });
        EXPECT_FALSE(fetch->WaitForList());
        EXPECT_EQ(fetch->Problem(), problem);
        EXPECT_TRUE(fetch->Failed());
        EXPECT_TRUE(Ends(giving));
    }
}

TEST_F(TransferTest, AskArrives)
{
    for (const Ask& sent : {Ask{.ticket = Ticket, .role = AskRole::Wants}, Ask{.ticket = Ticket, .role = AskRole::Has},
                            Ask{.ticket = Ticket, .role = AskRole::Again, .first = 77}})
    {
        ASSERT_TRUE(SendAsk(getter, sent));
        Ask ask;
        ASSERT_TRUE(ReceiveAsk(giver, ask));
        EXPECT_EQ(ask.ticket, Ticket);
        EXPECT_EQ(ask.role, sent.role);
        EXPECT_EQ(ask.first, sent.first);
    }
    ASSERT_TRUE(SendAsk(getter, {.ticket = Ticket, .role = AskRole::Has}));
    const Frame frame = Next(giver);
    EXPECT_EQ(frame.type, Type::Ask);
    EXPECT_THAT(frame.content, ElementsAre(0x88, 0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 1));
}

TEST_F(TransferTest, AWrongAskIsRefused)
{
    const Bytes right{1, 2, 3, 4, 5, 6, 7, 8, 0}, role{1, 2, 3, 4, 5, 6, 7, 8, 2}, half{1, 2, 3, 4},
        more{1, 2, 3, 4, 5, 6, 7, 8, 0, 0};
    const std::vector<Frame> wrong{{Type::Ask, role}, {Type::Ask, half}, {Type::Ask, more}, {Type::Ask, {}}, {Type::List, right}};
    for (const Frame& ask : wrong)
    {
        ASSERT_NO_FATAL_FAILURE(ConnectAgain());
        ASSERT_TRUE(Send(getter, ask.type, ask.content));
        Ask got;
        EXPECT_FALSE(ReceiveAsk(giver, got));
    }
}
}
