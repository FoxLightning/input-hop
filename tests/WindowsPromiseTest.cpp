#include "Loopback.h"

#include "WindowsPromise.h"

#include <gtest/gtest.h>
#include <shldisp.h>
#include <shlobj.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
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

    void Promise(const Given& given, std::chrono::milliseconds after = {})
    {
        const auto get = [this, given, after](bool everything)
        {
            asked.push_back(everything);
            Socket a = NoSocket, b = NoSocket;
            MakePair(a, b);
            copies.push_back(
                std::make_unique<GivenCopy>(given, files / ("in" + std::to_string(copies.size())), a, b, everything, after));
            return Fetch::Share(copies.back()->fetch);
        };
        object = MakePromise(given.list.info, get);
    }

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
    IDataObject* object = nullptr;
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
