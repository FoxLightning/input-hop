#include "CopiedData.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <fcntl.h>
#include <unistd.h>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// What another program has copied comes through a real pipe here, as on Wayland.
namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using testing::ElementsAre;
using testing::IsEmpty;
using testing::SizeIs;

constexpr auto Patience = 10s;

// The other program. It gets the end of the pipe to write into, and has to close it.
PipeData ReadFrom(size_t most, std::chrono::milliseconds patience, const std::function<void(int pipe)>& program)
{
    int ends[2];
    EXPECT_EQ(pipe2(ends, O_CLOEXEC), 0);
    std::thread other(
        [&, end = ends[1]]
        {
            // As Qt does it: whoever does not want the rest must not end the program.
            sigset_t signals;
            sigemptyset(&signals);
            sigaddset(&signals, SIGPIPE);
            pthread_sigmask(SIG_BLOCK, &signals, nullptr);
            program(end);
        });
    PipeData got = ReadPipe(ends[0], most, patience);
    close(ends[0]);
    other.join();
    return got;
}

void Write(int pipe, const std::string& data)
{
    for (size_t at = 0; at < data.size();)
    {
        const ssize_t n = write(pipe, &data[at], data.size() - at);
        if (n <= 0) return;
        at += static_cast<size_t>(n);
    }
}

PipeData ReadAllOf(const std::string& data, size_t most)
{
    return ReadFrom(most, Patience,
                    [&](int pipe)
                    {
                        Write(pipe, data);
                        close(pipe);
                    });
}

// A program that offers these types.
CopiedData Copy(const std::map<std::string, PipeData>& offered)
{
    std::vector<std::string> types;
    for (const auto& [type, data] : offered) types.push_back(type);
    return ReadCopied(types,
                      [&](const char* type, size_t most, std::chrono::milliseconds)
                      {
                          PipeData data = offered.at(type);
                          if (data.data.size() > most) data = {data.data.substr(0, most + 1), CopyProblem::TooLarge};
                          return data;
                      });
}

std::string ListOf(size_t files, const std::string& folder)
{
    std::string list;
    for (size_t i = 0; i < files; ++i) list += ToUri(folder + std::to_string(i)) + "\r\n";
    return list;
}

TEST(LinuxCopiedData, EverythingComesThroughThePipe)
{
    const std::string data(300'000, 'x');
    const PipeData got = ReadAllOf(data, data.size());
    EXPECT_EQ(got.problem, CopyProblem::None) << "just as much as is allowed";
    EXPECT_EQ(got.data, data);
    EXPECT_EQ(ReadAllOf("", 10).problem, CopyProblem::None);
}

TEST(LinuxCopiedData, MoreThanIsAllowedIsNoWhole)
{
    EXPECT_EQ(ReadAllOf(std::string(300'001, 'x'), 300'000).problem, CopyProblem::TooLarge);
    EXPECT_EQ(ReadAllOf(std::string(5'000'000, 'x'), 300'000).problem, CopyProblem::TooLarge) << "it does not read all of it";
}

TEST(LinuxCopiedData, AProgramThatStopsInTheMiddleHasNotGivenItAll)
{
    for (const std::string begin : {"", "file:///home/me/a.txt\r\nfile:///home/me"})
    {
        const PipeData got = ReadFrom(1000, 50ms,
                                      [&](int pipe)
                                      {
                                          Write(pipe, begin);
                                          std::this_thread::sleep_for(300ms);
                                          close(pipe);
                                      });
        EXPECT_EQ(got.problem, CopyProblem::Gone);
        EXPECT_EQ(got.data, begin);
    }
}

// Only silence counts, not how long all of it takes.
TEST(LinuxCopiedData, ASlowProgramHasTime)
{
    const PipeData got = ReadFrom(1000, 500ms,
                                  [](int pipe)
                                  {
                                      for (int i = 0; i < 10; ++i)
                                      {
                                          Write(pipe, "x");
                                          std::this_thread::sleep_for(100ms);
                                      }
                                      close(pipe);
                                  });
    EXPECT_EQ(got.problem, CopyProblem::None);
    EXPECT_EQ(got.data, std::string(10, 'x'));
}

TEST(LinuxCopiedData, PathsSurviveTheWayThereAndBack)
{
    const std::vector<fs::path> paths{"/home/me/a b.txt", "/tmp/100%/#1?.txt", "/tmp/Ordner \xC3\xBC/\xD0\xB0",
                                      "/tmp/two\r\nlines"};
    std::string list;
    for (const fs::path& path : paths) list += ToUri(path) + "\r\n";
    EXPECT_EQ(ToPaths(list), paths);
    EXPECT_EQ(ToUri("/a b/\xC3\xBC"), "file:///a%20b/%C3%BC");
}

TEST(LinuxCopiedData, OnlyFilesOfThisComputerCount)
{
    EXPECT_THAT(
        ToPaths("# a comment\r\n\r\nfile:///a\nfile://my-pc/b%2\r\nhttps://example.com/c\r\nfile://my-pc\r\nfile:///d%4a"),
        ElementsAre("/a", "/b%2", "/dJ"));
}

TEST(LinuxCopiedData, FilesComeBeforeTheirNamesAsText)
{
    const CopiedData copied = Copy({{FilesType, {"file:///a\r\nfile:///b\r\n"}}, {TextType, {"/a\n/b"}}});
    EXPECT_EQ(copied.info, (CopyInfo{CopyKind::Files, 2}));
    EXPECT_THAT(copied.files, ElementsAre("/a", "/b"));
    EXPECT_EQ(copied.problem, CopyProblem::None);
}

TEST(LinuxCopiedData, WhatIsNoFileHereIsText)
{
    const CopiedData copied = Copy({{FilesType, {"https://example.com\r\n"}}, {"text/plain", {"one\r\ntwo"}}});
    EXPECT_EQ(copied.info, (CopyInfo{CopyKind::Text, 1}));
    EXPECT_EQ(copied.text, "one\ntwo");
    EXPECT_EQ(Copy({{"image/png", {}}}).info, (CopyInfo{CopyKind::None, 1}));
    EXPECT_EQ(Copy({}).info, CopyInfo{});
}

// 1 MB was enough for 17,500 of them, and the rest was missing without a word.
TEST(LinuxCopiedData, AsManyFilesAsCanBeSentAreRead)
{
    // 120 letters of two bytes.
    std::string folder = "/home/";
    for (int i = 0; i < 120; ++i) folder += "\xD0\xB6";
    // Anybody can allow more, but that would take a while here.
    constexpr size_t Many = CopyLimits{}.files;
    const std::string list = ListOf(Many, folder + "/");
    ASSERT_GT(list.size(), 70U << 20);
    const PipeData got = ReadAllOf(list, MaxUrisSize);
    ASSERT_EQ(got.problem, CopyProblem::None);
    const CopiedData copied = Copy({{FilesType, got}});
    EXPECT_EQ(copied.problem, CopyProblem::None);
    ASSERT_THAT(copied.files, SizeIs(Many));
    EXPECT_EQ(copied.files.back(), folder + "/" + std::to_string(Many - 1));
    EXPECT_EQ(copied.info, (CopyInfo{CopyKind::Files, UINT16_MAX}));
}

// The last line is a folder that may exist: with it a paste would bring everything that is in there.
TEST(LinuxCopiedData, APartOfAListIsNoCopyOfFiles)
{
    for (const CopyProblem problem : {CopyProblem::TooLarge, CopyProblem::Gone})
    {
        const CopiedData copied =
            Copy({{FilesType, {"file:///home/me/a\r\nfile:///home/me/b\r\nfile:///home/me", problem}}, {TextType, {"names"}}});
        EXPECT_THAT(copied.files, IsEmpty());
        EXPECT_EQ(copied.text, "") << "the names are not what was copied";
        EXPECT_EQ(copied.problem, problem);
        EXPECT_EQ(copied.info, (CopyInfo{CopyKind::Files, 2})) << "the other computers offer it, and the paste says why it fails";
    }
    EXPECT_EQ(Copy({{FilesType, {"", CopyProblem::Gone}}}).info, (CopyInfo{CopyKind::Files, 1})) << "0 would be no copy";
}

TEST(LinuxCopiedData, APartOfATextIsNoText)
{
    const CopiedData copied = Copy({{TextType, {"half of", CopyProblem::Gone}}});
    EXPECT_EQ(copied.info, (CopyInfo{CopyKind::Text, 1}));
    EXPECT_EQ(copied.text, "");
    EXPECT_EQ(copied.problem, CopyProblem::Gone);
    EXPECT_EQ(Copy({{TextType, {std::string(MaxTextSize * 3, 'x')}}}).problem, CopyProblem::TooLarge);

    // Without every \r it is small enough.
    std::string lines;
    for (size_t i = 0; i < MaxTextSize / 2; ++i) lines += "x\r\n";
    const CopiedData whole = Copy({{TextType, {lines}}});
    EXPECT_EQ(whole.problem, CopyProblem::None);
    EXPECT_EQ(whole.text.size(), MaxTextSize);
}
}
