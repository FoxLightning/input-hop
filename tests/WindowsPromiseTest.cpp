#include "Loopback.h"

#include "WindowsPromise.h"

#include <gtest/gtest.h>
#include <shldisp.h>
#include <shlobj.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "GivenCopy.h"

// Asks the promise as Explorer and other programs do. Nothing goes into the clipboard of the user.
namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;

class WindowsPromiseTest : public LoopbackTest
{
protected:
    WindowsPromiseTest()
    {
        OleInitialize(nullptr);
        fs::create_directories(files);
    }
    void TearDown() override
    {
        if (object) object->Release();
        copies.clear();
        OleUninitialize();
        std::error_code error;
        fs::remove_all(files, error);
    }

    void Promise(const Given& copied, std::chrono::milliseconds after = {})
    {
        given = copied;
        delay = after;
        const auto get = [this](bool everything)
        {
            const std::scoped_lock lock(mutex);
            asked.push_back(everything);
            if (isGone)
            {
                const auto nobody = std::make_shared<Fetch>(1, given.list.info, fs::path(), nullptr, [] {});
                failing.push_back(std::async(std::launch::async,
                                             [nobody]
                                             {
                                                 std::this_thread::sleep_for(50ms);
                                                 nobody->Fail(CopyProblem::Unreachable);
                                             }));
                return Fetch::Share(nobody);
            }
            Socket a = NoSocket, b = NoSocket;
            MakePair(a, b);
            copies.push_back(std::make_unique<GivenCopy>(given, files / ("in" + std::to_string(copies.size())), a, b, everything,
                                                         delay, false, keeps));
            return Fetch::Share(copies.back()->fetch);
        };
        object = MakePromise(given.list.info, get,
                             [this](const IDataObject* which)
                             {
                                 EXPECT_EQ(which, object);
                                 ++outdated;
                             });
    }
    // On the other computer.
    void ChangeTo(const std::vector<fs::path>& copied, std::chrono::milliseconds after = {})
    {
        const std::scoped_lock lock(mutex);
        given = GivenCopy::Files(copied);
        delay = after;
    }
    // What Explorer says around a paste.
    class Operation
    {
    public:
        explicit Operation(IDataObject* object)
        {
            EXPECT_EQ(object->QueryInterface(IID_PPV_ARGS(&m_async)), S_OK);
            if (m_async) m_async->StartOperation(nullptr);
        }
        ~Operation()
        {
            if (!m_async) return;
            m_async->EndOperation(S_OK, nullptr, DROPEFFECT_COPY);
            m_async->Release();
        }
        Operation(const Operation&) = delete;
        Operation& operator=(const Operation&) = delete;

    private:
        IDataObjectAsyncCapability* m_async = nullptr;
    };

    static FORMATETC Format(UINT format, LONG index = -1, DWORD medium = TYMED_HGLOBAL)
    {
        return {static_cast<CLIPFORMAT>(format), nullptr, DVASPECT_CONTENT, index, medium};
    }
    // The bytes that come for this format. Empty if the promise does not have it.
    std::vector<uint8_t> Get(UINT format)
    {
        FORMATETC wanted = Format(format);
        STGMEDIUM medium{};
        if (object->GetData(&wanted, &medium) != S_OK) return {};
        const auto* const data = static_cast<const uint8_t*>(GlobalLock(medium.hGlobal));
        std::vector<uint8_t> out(data, data + GlobalSize(medium.hGlobal));
        GlobalUnlock(medium.hGlobal);
        ReleaseStgMedium(&medium);
        return out;
    }
    std::vector<FILEDESCRIPTORW> List()
    {
        const std::vector<uint8_t> data = Get(RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW));
        UINT count = 0;
        if (data.size() < sizeof(count)) return {};
        std::memcpy(&count, data.data(), sizeof(count));
        std::vector<FILEDESCRIPTORW> out(count);
        EXPECT_GE(data.size(), sizeof(count) + count * sizeof(FILEDESCRIPTORW));
        std::memcpy(out.data(), data.data() + sizeof(count), count * sizeof(FILEDESCRIPTORW));
        return out;
    }
    IStream* Open(LONG index, HRESULT expected = S_OK)
    {
        FORMATETC wanted = Format(RegisterClipboardFormatW(CFSTR_FILECONTENTS), index, TYMED_ISTREAM);
        STGMEDIUM medium{};
        EXPECT_EQ(object->GetData(&wanted, &medium), expected);
        return medium.pstm;
    }

    const fs::path files = fs::temp_directory_path() / ("InputHopPromise" + std::to_string(GetCurrentProcessId()));
    // Everything that comes through this stream, in the blocks that Explorer takes.
    static std::string ReadAll(IStream* stream)
    {
        std::string out;
        std::vector<char> block(size_t{256} * 1024);
        for (;;)
        {
            ULONG size = 0;
            if (FAILED(stream->Read(block.data(), static_cast<ULONG>(block.size()), &size))) return "failed";
            out.append(block.data(), size);
            // Less than asked for is the end.
            if (size < block.size()) return out;
        }
    }

    IDataObject* object = nullptr;
    bool keeps = true; // False: there is no room for the files.
    bool isGone = false; // The other computer.
    std::mutex mutex; // For what the promise asks for, on several threads at once.
    Given given;
    std::chrono::milliseconds delay{};
    std::atomic<int> outdated{0}; // How often another promise was wanted.
    std::vector<std::future<void>> failing;
    std::vector<bool> asked; // For everything, or only for the list.
    std::vector<std::unique_ptr<GivenCopy>> copies;
};

TEST_F(WindowsPromiseTest, TextEndsItsLinesAsOnWindows)
{
    Promise(GivenCopy::Text("one\ntwo \xC3\xBC"), 100ms);
    EXPECT_TRUE(asked.empty()) << "nothing is sent before the paste";
    const std::vector<uint8_t> data = Get(CF_UNICODETEXT);
    const std::wstring expected = L"one\r\ntwo \u00FC";
    ASSERT_GE(data.size(), (expected.size() + 1) * sizeof(wchar_t));
    EXPECT_STREQ(reinterpret_cast<const wchar_t*>(data.data()), expected.c_str());
}

// Notepad stands still while it waits.
TEST_F(WindowsPromiseTest, NobodyWaitsLongForAText)
{
    Promise(GivenCopy::Text("slow"), 3s);
    const auto start = std::chrono::steady_clock::now();
    EXPECT_TRUE(Get(CF_UNICODETEXT).empty());
    EXPECT_LT(std::chrono::steady_clock::now() - start, 2500ms);
    // Some programs ask several times for one paste.
    EXPECT_TRUE(copies.back()->fetch->WasLate()) << "and somebody has to say when it is there";
    EXPECT_EQ(copies.back()->fetch->PatienceLeft(), 0ms);
    EXPECT_TRUE(copies.back()->fetch->WaitForAll()) << "it goes on for the next paste";
}

TEST_F(WindowsPromiseTest, HistoryAndCloudDoNotTakeIt)
{
    Promise(GivenCopy::Text("secret"));
    for (const wchar_t* mark :
         {L"ExcludeClipboardContentFromMonitorProcessing", L"CanIncludeInClipboardHistory", L"CanUploadToCloudClipboard"})
    {
        const std::vector<uint8_t> data = Get(RegisterClipboardFormatW(mark));
        ASSERT_GE(data.size(), sizeof(DWORD)) << mark;
        EXPECT_EQ(data[0], 0);
    }
    EXPECT_TRUE(asked.empty());
}

// Otherwise Windows puts something between them, and programs like Notepad get no text.
TEST_F(WindowsPromiseTest, EveryThreadMayUseItDirectly)
{
    Promise(GivenCopy::Text("x"));
    IUnknown* agile = nullptr;
    EXPECT_EQ(object->QueryInterface(__uuidof(IAgileObject), reinterpret_cast<void**>(&agile)), S_OK);
    if (agile) agile->Release();
    IMarshal* marshal = nullptr;
    EXPECT_EQ(object->QueryInterface(IID_PPV_ARGS(&marshal)), S_OK);
    if (marshal) marshal->Release();
}

TEST_F(WindowsPromiseTest, FilesComeAsAListAndStreams)
{
    const std::string large(700'000, 'x');
    std::ofstream(files / "large.bin", std::ios::binary) << large;
    fs::create_directories(files / "folder");
    std::ofstream(files / "folder" / "small.txt", std::ios::binary) << "abc";
    std::ofstream(files / "empty.txt", std::ios::binary).flush();
    Promise(GivenCopy::Files({files / "large.bin", files / "folder", files / "empty.txt"}));

    FORMATETC paths = Format(CF_HDROP);
    EXPECT_NE(object->QueryGetData(&paths), S_OK) << "Explorer would take it first";
    const std::vector<FILEDESCRIPTORW> list = List();
    ASSERT_EQ(list.size(), 4U);
    EXPECT_STREQ(list[0].cFileName, L"large.bin");
    EXPECT_EQ(list[0].nFileSizeLow, large.size());
    EXPECT_STREQ(list[1].cFileName, L"folder");
    EXPECT_TRUE(list[1].dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    EXPECT_STREQ(list[2].cFileName, L"folder\\small.txt");
    EXPECT_EQ(asked, std::vector{false}) << "the names do not start the transfer";

    Open(-1, DV_E_LINDEX);
    Open(1, DV_E_LINDEX);
    Open(4, DV_E_LINDEX);
    IStream* const stream = Open(0);
    ASSERT_TRUE(stream);
    std::string got;
    std::vector<char> block(size_t{256} * 1024);
    for (;;)
    {
        ULONG size = 0;
        const HRESULT hr = stream->Read(block.data(), static_cast<ULONG>(block.size()), &size);
        ASSERT_TRUE(SUCCEEDED(hr));
        got.append(block.data(), size);
        // Less than asked for is the end.
        if (size < block.size()) break;
    }
    EXPECT_EQ(got, large);
    stream->Release();

    IStream* const empty = Open(3);
    ASSERT_TRUE(empty);
    ULONG size = 1;
    EXPECT_TRUE(SUCCEEDED(empty->Read(block.data(), 10, &size)));
    EXPECT_EQ(size, 0U);
    empty->Release();
}

// Drive C is full, and the files go to another one.
TEST_F(WindowsPromiseTest, WithoutRoomTheFilesComeStraightFromTheOtherComputer)
{
    std::string large(3'000'000, 'x');
    for (size_t i = 0; i < large.size(); ++i) large[i] = static_cast<char>(i * 7 + i / 1000);
    std::ofstream(files / "large.bin", std::ios::binary) << large;
    std::ofstream(files / "small.txt", std::ios::binary) << "abc";
    keeps = false;
    Promise(GivenCopy::Files({files / "large.bin", files / "small.txt"}));
    // A second paste has to bring them once more.
    for (const size_t pastes : {1U, 2U})
    {
        ASSERT_EQ(List().size(), 2U);
        IStream* const stream = Open(0);
        ASSERT_TRUE(stream);
        STATSTG about{};
        EXPECT_EQ(stream->Stat(&about, STATFLAG_NONAME), S_OK);
        EXPECT_EQ(about.cbSize.QuadPart, large.size());
        EXPECT_TRUE(ReadAll(stream) == large);
        // Some programs look at the beginning first, or read it twice.
        LARGE_INTEGER back{};
        EXPECT_EQ(stream->Seek(back, STREAM_SEEK_SET, nullptr), S_OK);
        EXPECT_TRUE(ReadAll(stream) == large);
        stream->Release();
        IStream* const other = Open(1);
        ASSERT_TRUE(other);
        EXPECT_EQ(ReadAll(other), "abc");
        other->Release();
        ASSERT_EQ(copies.size(), pastes);
        EXPECT_TRUE(copies.back()->fetch->WaitForAll());
        for (const auto& file : fs::recursive_directory_iterator(files / ("in" + std::to_string(pastes - 1))))
            EXPECT_TRUE(!file.is_regular_file() || file.file_size() == 0) << file.path();
    }
    // Explorer has still the same list, but this transfer is over.
    IStream* const again = Open(1);
    ASSERT_TRUE(again);
    EXPECT_EQ(ReadAll(again), "abc");
    again->Release();
    EXPECT_EQ(copies.size(), 3U);
}

// Nobody has used the files for a while, and then somebody pastes again.
TEST_F(WindowsPromiseTest, FilesThatWereCleanedComeOnceMore)
{
    std::ofstream(files / "a.txt", std::ios::binary) << "abc";
    Promise(GivenCopy::Files({files / "a.txt"}));
    {
        Operation operation(object);
        ASSERT_EQ(List().size(), 1U);
        ASSERT_TRUE(copies.back()->fetch->WaitForAll());
        EXPECT_FALSE(copies.back()->fetch->Drop(0ms)) << "Explorer is still at it";
    }
    // Other programs do not say when their paste begins and ends.
    IStream* stream = Open(0);
    ASSERT_TRUE(stream);
    EXPECT_FALSE(copies.back()->fetch->Drop(0ms));
    EXPECT_EQ(ReadAll(stream), "abc");
    stream->Release();
    EXPECT_EQ(copies.size(), 1U);

    EXPECT_TRUE(copies.back()->fetch->Drop(0ms));
    copies.back()->fetch->DeleteFiles();
    stream = Open(0);
    ASSERT_TRUE(stream);
    EXPECT_EQ(ReadAll(stream), "abc");
    stream->Release();
    EXPECT_EQ(copies.size(), 2U);
}

// The button in the window of Explorer after an error.
TEST_F(WindowsPromiseTest, AfterAnErrorItCanBeTriedAgain)
{
    std::ofstream(files / "a.txt", std::ios::binary) << "abc";
    Promise(GivenCopy::Files({files / "a.txt"}));
    ASSERT_EQ(List().size(), 1U);
    copies.back()->fetch->Fail(CopyProblem::Lost);
    IStream* const stream = Open(0);
    ASSERT_TRUE(stream);
    EXPECT_EQ(ReadAll(stream), "abc");
    stream->Release();
    EXPECT_EQ(copies.size(), 2U);
}

// Somebody looks at the clipboard again while the window of Explorer shows an error, and the folder is another one now.
TEST_F(WindowsPromiseTest, TheNumbersDoNotChangeUnderAPaste)
{
    fs::create_directories(files / "folder");
    for (const char* name : {"b", "c"}) std::ofstream(files / "folder" / name, std::ios::binary) << "content of " << name;
    Promise(GivenCopy::Files({files / "folder"}));
    Operation operation(object);
    const std::vector<FILEDESCRIPTORW> list = List();
    ASSERT_EQ(list.size(), 3U);
    copies.back()->fetch->Fail(CopyProblem::Lost);
    std::ofstream(files / "folder" / "a", std::ios::binary) << "content of a";
    ChangeTo({files / "folder"});
    EXPECT_TRUE(List().empty());
    for (LONG i = 1; i < 3; ++i) Open(i, HRESULT_FROM_WIN32(ERROR_FILE_INVALID));

    // Without that file it is the same paste again.
    fs::remove(files / "folder" / "a");
    ChangeTo({files / "folder"});
    EXPECT_EQ(List().size(), 3U);
    for (LONG i = 1; i < 3; ++i)
    {
        IStream* const stream = Open(i);
        ASSERT_TRUE(stream);
        EXPECT_EQ(ReadAll(stream), "content of " + fs::path(list[static_cast<size_t>(i)].cFileName).filename().string());
        stream->Release();
    }
}

// The other computer has gone for good. An attempt takes some seconds, and there may be thousands of files.
TEST_F(WindowsPromiseTest, AfterSkipTheOtherFilesFailAtOnce)
{
    std::vector<fs::path> three;
    for (const char* name : {"a", "b", "c"})
    {
        three.push_back(files / name);
        std::ofstream(three.back(), std::ios::binary) << name;
    }
    Promise(GivenCopy::Files(three));
    ASSERT_EQ(List().size(), 3U);
    copies.back()->fetch->Fail(CopyProblem::Lost);
    isGone = true;
    constexpr HRESULT Aborted = HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED);
    Open(0, Aborted);
    EXPECT_EQ(asked.size(), 2U);
    Open(1, Aborted);
    Open(2, Aborted);
    EXPECT_EQ(asked.size(), 2U);
    // "Try again" for the last one. The user needs a moment for that.
    isGone = false;
    std::this_thread::sleep_for(600ms);
    IStream* const stream = Open(2);
    EXPECT_EQ(asked.size(), 3U);
    ASSERT_TRUE(stream);
    EXPECT_EQ(ReadAll(stream), "c");
    stream->Release();
}

// Ctrl+V twice, because nothing is to be seen yet, and the folder changes in between.
TEST_F(WindowsPromiseTest, TwoPastesAtOnceNeverGetMixedLists)
{
    fs::create_directories(files / "folder");
    for (const char* name : {"b", "c"}) std::ofstream(files / "folder" / name, std::ios::binary) << "content of " << name;
    Promise(GivenCopy::Files({files / "folder"}), 300ms);
    Operation first(object);
    auto list = std::async(std::launch::async, [this] { return List(); });
    std::this_thread::sleep_for(100ms);
    std::ofstream(files / "folder" / "a", std::ios::binary) << "content of a";
    ChangeTo({files / "folder"}, 600ms);
    Operation second(object);
    EXPECT_TRUE(List().empty());
    EXPECT_EQ(outdated, 1) << "the next paste needs another promise";
    const std::vector<FILEDESCRIPTORW> names = list.get();
    ASSERT_EQ(names.size(), 3U);
    for (LONG i = 1; i < 3; ++i)
    {
        IStream* const stream = Open(i);
        ASSERT_TRUE(stream);
        EXPECT_EQ(ReadAll(stream), "content of " + fs::path(names[static_cast<size_t>(i)].cFileName).filename().string());
        stream->Release();
    }
}

// Somebody has only looked, and since then the folder is another one. Or there was a paste before.
TEST_F(WindowsPromiseTest, ANewPasteGetsTheFilesAsTheyAreNow)
{
    std::ofstream(files / "a", std::ios::binary) << "old";
    Promise(GivenCopy::Files({files / "a"}));
    ASSERT_EQ(List().size(), 1U);
    for (const char* content : {"newer", "the newest"})
    {
        copies.back()->fetch->Fail(CopyProblem::Lost);
        std::ofstream(files / "a", std::ios::binary) << content;
        ChangeTo({files / "a"});
        Operation operation(object);
        ASSERT_EQ(List().size(), 1U);
        IStream* const stream = Open(0);
        ASSERT_TRUE(stream);
        EXPECT_EQ(ReadAll(stream), content);
        stream->Release();
    }
    EXPECT_EQ(outdated, 0);
}

// It has got only an error so far, and will ask for the next file with its old number.
TEST_F(WindowsPromiseTest, TheNumbersAlsoStayAfterAnError)
{
    for (const char* name : {"b", "c"}) std::ofstream(files / name, std::ios::binary) << "content of " << name;
    Promise(GivenCopy::Files({files / "b", files / "c"}));
    ASSERT_EQ(List().size(), 2U);
    copies.back()->fetch->Fail(CopyProblem::Lost);
    isGone = true;
    Open(0, HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED));
    isGone = false;
    std::ofstream(files / "a", std::ios::binary) << "content of a";
    ChangeTo({files / "a", files / "b"});
    EXPECT_TRUE(List().empty());
    std::this_thread::sleep_for(600ms);
    Open(1, HRESULT_FROM_WIN32(ERROR_CONNECTION_ABORTED));
    std::this_thread::sleep_for(600ms);
    Open(1, HRESULT_FROM_WIN32(ERROR_FILE_INVALID));
}

// A program that does not say when its paste begins and ends. It may ask its user something before the next file.
TEST_F(WindowsPromiseTest, TheNumbersAlsoStayWithoutThatWord)
{
    for (const char* name : {"b", "c"}) std::ofstream(files / name, std::ios::binary) << "content of " << name;
    Promise(GivenCopy::Files({files / "b", files / "c"}));
    ASSERT_EQ(List().size(), 2U);
    IStream* stream = Open(0);
    ASSERT_TRUE(stream);
    EXPECT_EQ(ReadAll(stream), "content of b");
    stream->Release();
    std::this_thread::sleep_for(2500ms);
    std::ofstream(files / "a", std::ios::binary) << "content of a";
    ChangeTo({files / "a", files / "b"});
    EXPECT_TRUE(List().empty());
    EXPECT_EQ(outdated, 1);
    stream = Open(1);
    ASSERT_TRUE(stream);
    EXPECT_EQ(ReadAll(stream), "content of c");
    stream->Release();
}

TEST_F(WindowsPromiseTest, WhatHasComeBeforeTheErrorIsStillGood)
{
    std::ofstream(files / "a", std::ios::binary) << "abc";
    std::ofstream(files / "b", std::ios::binary) << "def";
    Promise(GivenCopy::Files({files / "a", files / "b"}));
    fs::last_write_time(files / "b", fs::last_write_time(files / "b") - 10s);
    ASSERT_EQ(List().size(), 2U);
    EXPECT_FALSE(copies.back()->fetch->WaitForAll());
    EXPECT_EQ(copies.back()->fetch->Problem(), CopyProblem::Changed);
    IStream* const stream = Open(0);
    ASSERT_TRUE(stream);
    EXPECT_EQ(ReadAll(stream), "abc");
    stream->Release();
    EXPECT_EQ(asked.size(), 1U);
}

// Without room, and the user has skipped one of the files.
TEST_F(WindowsPromiseTest, TheEndOfThePasteEndsTheTransfer)
{
    std::ofstream(files / "a", std::ios::binary) << "abc";
    std::ofstream(files / "b", std::ios::binary) << "def";
    keeps = false;
    Promise(GivenCopy::Files({files / "a", files / "b"}));
    {
        Operation operation(object);
        ASSERT_EQ(List().size(), 2U);
        IStream* const stream = Open(1);
        ASSERT_TRUE(stream);
        EXPECT_EQ(ReadAll(stream), "def");
        stream->Release();
        std::this_thread::sleep_for(200ms);
        EXPECT_FALSE(copies.back()->fetch->Ended()) << "Explorer may be asking something";
    }
    EXPECT_TRUE(copies.back()->fetch->WaitForAll());
    EXPECT_EQ(copies.back()->fetch->Problem(), CopyProblem::None);
}

TEST_F(WindowsPromiseTest, CancelInTheWindowOfExplorerEndsTheTransfer)
{
    std::ofstream(files / "a.txt", std::ios::binary) << "abc";
    Promise(GivenCopy::Files({files / "a.txt"}));
    IDataObjectAsyncCapability* async = nullptr;
    ASSERT_EQ(object->QueryInterface(IID_PPV_ARGS(&async)), S_OK);
    BOOL yes = FALSE;
    EXPECT_EQ(async->GetAsyncMode(&yes), S_OK);
    EXPECT_TRUE(yes) << "otherwise the folder window stands still";
    ASSERT_EQ(List().size(), 1U);
    async->StartOperation(nullptr);
    async->EndOperation(HRESULT_FROM_WIN32(ERROR_CANCELLED), nullptr, DROPEFFECT_NONE);
    async->Release();
    EXPECT_EQ(copies.back()->fetch->Problem(), CopyProblem::Cancelled);

    IStream* const stream = Open(0);
    ASSERT_TRUE(stream);
    char block[10];
    ULONG size = 0;
    EXPECT_EQ(stream->Read(block, sizeof(block), &size), HRESULT_FROM_WIN32(ERROR_CANCELLED)) << "shows no error";
    stream->Release();
}
}
