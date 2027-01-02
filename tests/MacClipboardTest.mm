#include "MacClipboard.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "GivenCopy.h"
#include "Loopback.h"

// With a pasteboard that only this test knows: what the user has copied stays as it is.
namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;

class MacClipboardTest : public LoopbackTest
{
protected:
    MacClipboardTest()
    {
        [NSApplication sharedApplication];
        fs::create_directories(files);
    }
    ~MacClipboardTest() override
    {
        [board releaseGlobally];
        fs::remove_all(files);
    }

    // The main thread is this one, and it has to work meanwhile.
    template <class Ready>
    static bool WaitHere(const Ready& ready)
    {
        for (int i = 0; i < 300 && !ready(); ++i) [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
        return ready();
    }
    void CopyHere(NSString* text) const
    {
        [board clearContents];
        [board setString:text forType:NSPasteboardTypeString];
    }
    // Longer than the time between two looks at the pasteboard.
    static void LetItLook() { Stay(500ms); }
    static void Stay(std::chrono::duration<double> time)
    {
        [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:time.count()]];
    }
    void Watch()
    {
        clipboard.Watch([this](const CopyInfo& info) { copies.push_back(info); });
    }
    // As the thread of a connection does it.
    template <class T, class Read>
    static T ReadElsewhere(const Read& read)
    {
        auto result = std::async(std::launch::async, read);
        EXPECT_TRUE(WaitHere([&] { return result.wait_for(0s) == std::future_status::ready; }));
        return result.get();
    }

    // Somebody pastes what another computer has copied. It comes after a while.
    std::shared_ptr<Fetch> Get(const Given& given, std::chrono::milliseconds after)
    {
        ++gets;
        if (!copy)
        {
            Socket a = NoSocket, b = NoSocket;
            MakePair(a, b);
            copy = std::make_unique<GivenCopy>(given, folder / "1", a, b, true, after);
        }
        return copy->fetch;
    }

    Given TwoFiles() const
    {
        for (const char* name : {"a.txt", "b.txt"}) std::ofstream(files / name) << name;
        Given given = GivenCopy::Files({files / "a.txt", files / "b.txt"});
        given.list.from = "second-pc";
        return given;
    }
    // Somebody pastes two files, and does not get them because they need so long.
    void PasteTooEarly(std::chrono::milliseconds time)
    {
        const Given given = TwoFiles();
        clipboard.Offer(given.list.info, [=, this](bool) { return Get(given, time); });
        EXPECT_EQ(PastedFiles().size(), 0U);
        EXPECT_TRUE(clipboard.IsLate());
        EXPECT_FALSE(clipboard.Ready()) << "it is still on its way";
    }
    bool IsReady(bool inPasteboard) const
    {
        return WaitHere([&] { return clipboard.Ready() == MacClipboard::Late{{CopyKind::Files, 2}, "second-pc", inPasteboard}; });
    }

    // The names, as a program that pastes sees them.
    std::vector<std::string> PastedFiles() const
    {
        std::vector<std::string> names;
        for (NSURL* url in [board readObjectsForClasses:@[ NSURL.class ] options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}])
            names.emplace_back(url.lastPathComponent.UTF8String);
        return names;
    }

    // No program waits for either of them, and after the long one nobody may be looking any more.
    static constexpr std::chrono::milliseconds Short{500}, Long{1300};
    static inline const std::vector<std::string> BothFiles{"a.txt", "b.txt"};
    NSPasteboard* const board = [NSPasteboard pasteboardWithUniqueName];
    const fs::path files = fs::temp_directory_path() / ("InputHopMac-" + std::to_string(std::random_device()()));
    const fs::path folder = files / "incoming";
    MacClipboard clipboard{
        folder, board, {.look = 300ms, .most = 500ms, .end = 1000ms, .ready = 300ms, .away = Long - 100ms, .text = 500ms}};
    std::vector<CopyInfo> copies;
    std::unique_ptr<GivenCopy> copy;
    int gets = 0;
};

TEST_F(MacClipboardTest, NoticesACopyOfText)
{
    [board clearContents];
    [board setString:@"old" forType:NSPasteboardTypeString];
    Watch();
    LetItLook();
    EXPECT_TRUE(copies.empty()) << "it was there before";

    [board clearContents];
    [board setString:@"one\r\ntwo\rthree \u00FC" forType:NSPasteboardTypeString];
    ASSERT_TRUE(WaitHere([&] { return !copies.empty(); }));
    EXPECT_EQ(copies.front(), (CopyInfo{CopyKind::Text, 1}));
    EXPECT_EQ(ReadElsewhere<std::optional<std::string>>([this] { return clipboard.ReadText(); }), "one\ntwo\nthree \u00FC");
}

TEST_F(MacClipboardTest, CountsCopiedFiles)
{
    Watch();
    NSMutableArray* urls = [NSMutableArray array];
    for (const char* name : {"a.txt", "b \u00FC.txt"})
    {
        std::ofstream(files / name) << name;
        [urls addObject:[NSURL fileURLWithPath:@((files / name).c_str())]];
    }
    [board clearContents];
    [board writeObjects:urls];
    ASSERT_TRUE(WaitHere([&] { return !copies.empty(); }));
    EXPECT_EQ(copies.front(), (CopyInfo{CopyKind::Files, 2}));
    const auto read = ReadElsewhere<std::vector<fs::path>>([this] { return clipboard.ReadFiles(); });
    ASSERT_EQ(read.size(), 2U);
    EXPECT_TRUE(fs::equivalent(read[1], files / "b \u00FC.txt"));
}

TEST_F(MacClipboardTest, APictureCannotBeSentYet)
{
    Watch();
    [board clearContents];
    [board setData:[NSData dataWithBytes:"x" length:1] forType:NSPasteboardTypePNG];
    ASSERT_TRUE(WaitHere([&] { return !copies.empty(); }));
    EXPECT_EQ(copies.front(), (CopyInfo{CopyKind::None, 1})) << "it is a copy, also if nobody else can have it";

    [board clearContents];
    ASSERT_TRUE(WaitHere([&] { return copies.size() == 2; }));
    EXPECT_EQ(copies.back(), CopyInfo{}) << "this is none";
}

TEST_F(MacClipboardTest, TheTextComesOnlyWhenSomebodyPastes)
{
    Watch();
    const Given given = GivenCopy::Text("from far away \u00FC");
    clipboard.Offer(given.list.info, [&](bool) { return Get(given, 300ms); });
    LetItLook();
    EXPECT_TRUE([board.types containsObject:NSPasteboardTypeString]);
    EXPECT_EQ(gets, 0);
    EXPECT_TRUE(copies.empty()) << "what InputHop puts there itself is no copy";

    __block bool alive = false;
    dispatch_async(dispatch_get_main_queue(), ^{
      alive = true;
    });
    EXPECT_STREQ([board stringForType:NSPasteboardTypeString].UTF8String, given.text.c_str());
    EXPECT_EQ(gets, 1);
    EXPECT_TRUE(alive) << "the window works while somebody waits for the data";
}

TEST_F(MacClipboardTest, EveryFileHasItsPlace)
{
    std::ofstream(files / "a b.txt") << "first";
    fs::create_directories(files / "folder");
    std::ofstream(files / "folder" / "inner.txt") << "second";
    const Given given = GivenCopy::Files({files / "a b.txt", files / "folder"});
    clipboard.Offer(given.list.info, [&](bool) { return Get(given, 0ms); });

    NSArray<NSURL*>* urls = [board readObjectsForClasses:@[ NSURL.class ]
                                                 options:@{
                                                     NSPasteboardURLReadingFileURLsOnlyKey : @YES
                                                 }];
    ASSERT_EQ(urls.count, 2U);
    EXPECT_STREQ(urls[0].lastPathComponent.UTF8String, "a b.txt");
    EXPECT_EQ(fs::file_size(urls[0].fileSystemRepresentation), 5U);
    EXPECT_EQ(fs::file_size(fs::path(urls[1].fileSystemRepresentation) / "inner.txt"), 6U);
}

TEST_F(MacClipboardTest, WithdrawsOnlyItsOwnPromise)
{
    const auto never = [](bool) { return std::shared_ptr<Fetch>(); };
    clipboard.Offer({CopyKind::Text, 1}, never);
    EXPECT_NE(board.types.count, 0U);
    clipboard.Withdraw();
    EXPECT_EQ(board.types.count, 0U);

    clipboard.Offer({CopyKind::Text, 1}, never);
    [board clearContents];
    [board setString:@"newer" forType:NSPasteboardTypeString];
    clipboard.Withdraw();
    EXPECT_STREQ([board stringForType:NSPasteboardTypeString].UTF8String, "newer");
}

// Finder would stand still, and give up after a minute.
TEST_F(MacClipboardTest, WhatTakesTooLongIsPastedLater)
{
    for (const char* name : {"a.txt", "b.txt"}) std::ofstream(files / name) << name;
    const Given given = GivenCopy::Files({files / "a.txt", files / "b.txt"});
    bool ready = false;
    clipboard.OnReady([&] { ready = true; });
    clipboard.Offer(given.list.info, [&](bool) { return Get(given, 1500ms); });

    const auto start = std::chrono::steady_clock::now();
    EXPECT_EQ(PastedFiles().size(), 0U) << "all or nothing";
    EXPECT_LT(std::chrono::steady_clock::now() - start, 1s) << "not for every file once more";
    EXPECT_TRUE(clipboard.IsLate());
    ASSERT_TRUE(WaitHere([&] { return ready; }));
    EXPECT_FALSE(clipboard.IsLate());
    EXPECT_EQ(PastedFiles(), (std::vector<std::string>{"a.txt", "b.txt"}));
    EXPECT_EQ(gets, 1) << "nothing is sent again";
}

// Finder may have begun to copy them just before.
TEST_F(MacClipboardTest, FilesStayForAWhileAfterANewerCopy)
{
    std::ofstream(files / "a.txt") << "a";
    const Given given = GivenCopy::Files({files / "a.txt"});
    MacClipboard other{folder, board, {.keep = 1000ms, .keepOld = 1000ms}};
    other.Watch([](const CopyInfo&) {});
    other.Offer(given.list.info, [&](bool) { return Get(given, 0ms); });
    ASSERT_EQ(PastedFiles().size(), 1U);
    const fs::path pasted = copy->fetch->PathOf(0);
    // From here on only the clipboard keeps them.
    copy.reset();
    Stay(1500ms);
    EXPECT_TRUE(fs::exists(pasted)) << "they can still be pasted";

    [board clearContents];
    [board setString:@"newer" forType:NSPasteboardTypeString];
    Stay(600ms);
    EXPECT_TRUE(fs::exists(pasted)) << "the time begins only now";
    EXPECT_TRUE(WaitHere([&] { return !fs::exists(pasted); }));
}

// It may take an hour, and nobody leaves the clipboard alone for so long.
TEST_F(MacClipboardTest, ACopyMeanwhileDoesNotLoseTheFiles)
{
    Watch();
    PasteTooEarly(Short);
    CopyHere(@"newer");
    ASSERT_TRUE(IsReady(false));
    EXPECT_STREQ([board stringForType:NSPasteboardTypeString].UTF8String, "newer") << "what the user has copied stays";
    ASSERT_TRUE(WaitHere([&] { return copies.size() == 1; }));

    clipboard.PutBack();
    EXPECT_FALSE(clipboard.Ready());
    EXPECT_EQ(PastedFiles(), BothFiles);
    EXPECT_EQ(gets, 1) << "nothing is sent again";
    ASSERT_EQ(copies.size(), 2U) << "otherwise another computer would get them in place of the text";
    EXPECT_EQ(copies.back(), (CopyInfo{CopyKind::Files, 2}));
    LetItLook();
    EXPECT_EQ(copies.size(), 2U);
}

TEST_F(MacClipboardTest, ACopyOnAnotherComputerDoesNotLoseThemEither)
{
    Watch();
    PasteTooEarly(Short);
    clipboard.Offer({CopyKind::Text, 1}, [](bool) { return std::shared_ptr<Fetch>(); });
    ASSERT_TRUE(IsReady(false));
    EXPECT_TRUE([board.types containsObject:NSPasteboardTypeString]) << "the newer one can still be pasted";
    clipboard.PutBack();
    EXPECT_EQ(PastedFiles(), BothFiles);
}

// After an hour nobody sits there and waits.
TEST_F(MacClipboardTest, AfterALongTimeItSaysSoUntilSomebodyPastes)
{
    int told = 0;
    clipboard.OnReady([&] { ++told; });
    PasteTooEarly(Long);
    ASSERT_TRUE(IsReady(true));
    Stay(1s);
    EXPECT_TRUE(clipboard.Ready());
    EXPECT_EQ(told, 1);
    EXPECT_EQ(PastedFiles(), BothFiles);
    EXPECT_TRUE(WaitHere([&] { return !clipboard.Ready(); })) << "now it is not true any more";
    EXPECT_EQ(told, 2);
    EXPECT_EQ(PastedFiles(), BothFiles) << "and once more";
}

TEST_F(MacClipboardTest, AfterAShortTimeItSaysSoOnlyForAMoment)
{
    PasteTooEarly(Short);
    ASSERT_TRUE(IsReady(true));
    EXPECT_TRUE(WaitHere([&] { return !clipboard.Ready(); }));
    EXPECT_EQ(PastedFiles(), BothFiles);
}

TEST_F(MacClipboardTest, ACopyBeforeTheSecondPasteDoesNotLoseThemEither)
{
    Watch();
    PasteTooEarly(Long);
    ASSERT_TRUE(IsReady(true));
    CopyHere(@"newer");
    ASSERT_TRUE(IsReady(false));
    clipboard.PutBack();
    EXPECT_EQ(PastedFiles(), BothFiles);
}

// Finder can move files. These cannot come again: the other computer may have something else by now.
TEST_F(MacClipboardTest, WhatWasPutBackAndMovedAwayIsNotThereAnyMore)
{
    Watch();
    PasteTooEarly(Short);
    CopyHere(@"newer");
    ASSERT_TRUE(IsReady(false));
    clipboard.PutBack();
    EXPECT_EQ(PastedFiles(), BothFiles);
    fs::rename(copy->fetch->Tops().front(), files / "moved.txt");
    ASSERT_TRUE(WaitHere([&] { return !copies.empty() && copies.back() == CopyInfo{}; }));
    EXPECT_EQ(board.types.count, 0U);
    EXPECT_EQ(gets, 1);
}

// They may need half of the disk.
TEST_F(MacClipboardTest, FilesThatNobodyWantsAnyMoreAreDeleted)
{
    Watch();
    PasteTooEarly(Long);
    CopyHere(@"newer");
    ASSERT_TRUE(IsReady(false));
    const fs::path first = copy->fetch->Tops().front();
    // From here on only the clipboard keeps them.
    copy.reset();
    LetItLook();
    EXPECT_TRUE(fs::exists(first));
    clipboard.Dismiss();
    EXPECT_FALSE(clipboard.Ready());
    EXPECT_TRUE(WaitHere([&] { return !fs::exists(first); }));
    EXPECT_STREQ([board stringForType:NSPasteboardTypeString].UTF8String, "newer");
}

TEST_F(MacClipboardTest, WhatTheUserHasSeenCanStillBePasted)
{
    PasteTooEarly(Long);
    ASSERT_TRUE(IsReady(true));
    clipboard.Dismiss();
    EXPECT_FALSE(clipboard.Ready());
    EXPECT_EQ(PastedFiles(), BothFiles);
}

TEST_F(MacClipboardTest, FilesThatAnotherProgramHasDeletedAreNotReady)
{
    PasteTooEarly(Long);
    CopyHere(@"newer");
    ASSERT_TRUE(IsReady(false));
    fs::remove_all(folder);
    EXPECT_TRUE(WaitHere([&] { return !clipboard.Ready(); }));
}

TEST_F(MacClipboardTest, ACancelAfterANewerCopyIsTheEnd)
{
    Watch();
    PasteTooEarly(Long);
    CopyHere(@"newer");
    LetItLook();
    copy->fetch->Cancel();
    LetItLook();
    EXPECT_FALSE(clipboard.Ready());
    EXPECT_STREQ([board stringForType:NSPasteboardTypeString].UTF8String, "newer");
    EXPECT_EQ(gets, 1);
}

// They come one after another, and the window has room for one of them.
TEST_F(MacClipboardTest, TwoThatWereLateAreBothThere)
{
    PasteTooEarly(Long);
    std::ofstream(files / "c.txt") << "c";
    const Given given = GivenCopy::Files({files / "c.txt"});
    Socket a = NoSocket, b = NoSocket;
    MakePair(a, b);
    GivenCopy next(given, folder / "2", a, b, true, Long);
    clipboard.Offer(given.list.info, [&](bool) { return next.fetch; });
    EXPECT_EQ(PastedFiles().size(), 0U);

    ASSERT_TRUE(WaitHere([&] { return next.fetch->Ended() && copy->fetch->Ended(); }));
    ASSERT_TRUE(WaitHere([&] { return clipboard.Ready() && clipboard.Ready()->isInPasteboard; }));
    EXPECT_EQ(PastedFiles(), std::vector<std::string>{"c.txt"});
    ASSERT_TRUE(IsReady(false)) << "and now the other one";
    clipboard.PutBack();
    EXPECT_EQ(PastedFiles(), BothFiles);
    EXPECT_FALSE(clipboard.Ready());
}

// It used to end the whole program.
TEST_F(MacClipboardTest, ALateTextIsPastedLaterToo)
{
    const Given given = GivenCopy::Text("slow");
    bool ready = false;
    clipboard.OnReady([&] { ready = true; });
    clipboard.Offer(given.list.info, [&](bool) { return Get(given, 1000ms); });
    EXPECT_EQ([board stringForType:NSPasteboardTypeString], nil);
    ASSERT_TRUE(WaitHere([&] { return ready; }));
    EXPECT_STREQ([board stringForType:NSPasteboardTypeString].UTF8String, "slow");
}

TEST_F(MacClipboardTest, AnswersForAllFilesAtOnce)
{
    std::vector<fs::path> many;
    for (int i = 0; i < 300; ++i) std::ofstream(many.emplace_back(files / std::to_string(i))) << i;
    const Given given = GivenCopy::Files(many);
    clipboard.Offer(given.list.info, [&](bool) { return Get(given, 0ms); });
    EXPECT_EQ(PastedFiles().size(), many.size());
    EXPECT_EQ(gets, 1);
}

// A link for example. Then fewer files come than were promised.
TEST_F(MacClipboardTest, WhatWasLeftOutDoesNotBeginItAgain)
{
    std::ofstream(files / "a.txt") << "a";
    const Given given = GivenCopy::Files({files / "a.txt"});
    clipboard.Offer({CopyKind::Files, 3}, [&](bool) { return Get(given, 0ms); });
    EXPECT_EQ(PastedFiles(), std::vector<std::string>{"a.txt"});
    const NSInteger before = board.changeCount;
    LetItLook();
    EXPECT_EQ(board.changeCount, before);
}

// A program that reads every change, while nothing can be fetched.
TEST_F(MacClipboardTest, AFailureIsNotTriedWithoutEnd)
{
    const auto fails = [this](bool)
    {
        ++gets;
        const auto fetch = std::make_shared<Fetch>(1, CopyInfo{CopyKind::Text, 1}, fs::path(), nullptr, [] {});
        fetch->Fail(CopyProblem::Unreachable);
        return fetch;
    };
    clipboard.Offer({CopyKind::Text, 1}, fails);
    const auto until = std::chrono::steady_clock::now() + 1s;
    while (std::chrono::steady_clock::now() < until)
    {
        [board stringForType:NSPasteboardTypeString];
        [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
    EXPECT_EQ(gets, 2) << "once more at once, and the next only after a pause";
}

// Finder has a command for that, and macOS would give the old paths to everybody.
TEST_F(MacClipboardTest, FilesThatWereMovedAwayArePromisedAgain)
{
    Watch();
    std::ofstream(files / "a.txt") << "a";
    const Given given = GivenCopy::Files({files / "a.txt"});
    clipboard.Offer(given.list.info, [&](bool) { return Get(given, 0ms); });
    ASSERT_EQ(PastedFiles().size(), 1U);
    fs::rename(copy->fetch->Tops().front(), files / "moved.txt");
    copy.reset();
    LetItLook();
    EXPECT_EQ(PastedFiles(), std::vector<std::string>{"a.txt"});
    EXPECT_EQ(gets, 2);
    EXPECT_TRUE(copies.empty());
}

TEST_F(MacClipboardTest, ACopyDuringAPasteIsNewerThanAnOfferThatWaits)
{
    Watch();
    const Given given = GivenCopy::Text("pasted");
    clipboard.Offer(given.list.info, [&](bool) { return Get(given, 300ms); });
    dispatch_async(dispatch_get_main_queue(), ^{
      clipboard.Offer({CopyKind::Files, 1}, [](bool) { return std::shared_ptr<Fetch>(); });
      [board clearContents];
      [board setString:@"the user's own" forType:NSPasteboardTypeString];
    });
    [board stringForType:NSPasteboardTypeString];
    LetItLook();
    EXPECT_STREQ([board stringForType:NSPasteboardTypeString].UTF8String, "the user's own");
    EXPECT_EQ(copies.size(), 1U);
}

TEST_F(MacClipboardTest, ASlowProgramMayFillItLater)
{
    Watch();
    [board clearContents];
    [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:1.3]];
    clipboard.Offer({CopyKind::Text, 1}, [](bool) { return std::shared_ptr<Fetch>(); });
    EXPECT_NE(board.types.count, 0U) << "an emptied pasteboard is no copy";
    clipboard.Withdraw();
    copies.clear();
    [board clearContents];
    [NSRunLoop.mainRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:1.3]];
    [board setString:@"late" forType:NSPasteboardTypeString];
    ASSERT_TRUE(WaitHere([&] { return copies.size() == 2; }));
    EXPECT_EQ(copies.back(), (CopyInfo{CopyKind::Text, 1}));
}

// macOS does not ask twice for the same promise.
TEST_F(MacClipboardTest, AfterACancelItCanBePastedAgain)
{
    std::ofstream(files / "a.txt") << "a";
    const Given given = GivenCopy::Files({files / "a.txt"});
    clipboard.Offer(given.list.info, [&](bool) { return Get(given, 200ms); });
    dispatch_async(dispatch_get_main_queue(), ^{
      copy->fetch->Cancel();
    });
    EXPECT_EQ(PastedFiles().size(), 0U);
    copy.reset();
    LetItLook();
    EXPECT_EQ(PastedFiles(), std::vector<std::string>{"a.txt"});
    EXPECT_EQ(gets, 2);
}

// Whoever waits would get nothing if the pasteboard changed under it.
TEST_F(MacClipboardTest, ANewPromiseWaitsForTheEndOfAPaste)
{
    const Given given = GivenCopy::Text("the old one");
    clipboard.Offer(given.list.info, [&](bool) { return Get(given, 200ms); });
    dispatch_async(dispatch_get_main_queue(), ^{
      clipboard.Offer({CopyKind::Files, 1}, [](bool) { return std::shared_ptr<Fetch>(); });
    });
    EXPECT_STREQ([board stringForType:NSPasteboardTypeString].UTF8String, "the old one");
    EXPECT_TRUE(WaitHere([&] { return [board.types containsObject:NSPasteboardTypeFileURL]; }));
}

// The offer comes on the thread of the connection, and the end on that of the window.
TEST_F(MacClipboardTest, AnOfferDoesNotComeAfterTheEnd)
{
    std::thread([&] { clipboard.Offer({CopyKind::Text, 1}, [](bool) { return std::shared_ptr<Fetch>(); }); }).join();
    clipboard.Withdraw();
    LetItLook();
    EXPECT_EQ(board.types.count, 0U);
}

TEST_F(MacClipboardTest, TakesAwayWhatACrashHasLeft)
{
    clipboard.Offer({CopyKind::Text, 1}, [](bool) { return std::shared_ptr<Fetch>(); });
    const MacClipboard next(folder, board);
    EXPECT_EQ(board.types.count, 0U);
}

// It came within seconds, and can be copied once more.
TEST_F(MacClipboardTest, ALateTextDoesNotComeBackAfterANewerCopy)
{
    const Given given = GivenCopy::Text("slow");
    clipboard.Offer(given.list.info, [&](bool) { return Get(given, Short + 200ms); });
    EXPECT_EQ([board stringForType:NSPasteboardTypeString], nil);
    CopyHere(@"newer");
    ASSERT_TRUE(WaitHere([&] { return copy->fetch->Ended(); }));
    LetItLook();
    EXPECT_FALSE(clipboard.Ready());
    EXPECT_STREQ([board stringForType:NSPasteboardTypeString].UTF8String, "newer");
}

// macOS does not tell about a copy at once.
TEST_F(MacClipboardTest, APromiseDoesNotReplaceANewerCopy)
{
    Watch();
    LetItLook();
    [board clearContents];
    [board setString:@"just now" forType:NSPasteboardTypeString];
    clipboard.Offer({CopyKind::Text, 1}, [](bool) { return std::shared_ptr<Fetch>(); });
    EXPECT_STREQ([board stringForType:NSPasteboardTypeString].UTF8String, "just now");
    EXPECT_EQ(copies.size(), 1U) << "the host hears about it, and then it is the last one";
}

// Otherwise the end of InputHop would wait for this thread, and this thread for the end.
TEST_F(MacClipboardTest, NobodyWaitsForTheMainThreadAfterTheEnd)
{
    Watch();
    auto read = std::async(std::launch::async, [this] { return clipboard.ReadText(); });
    std::this_thread::sleep_for(50ms);
    clipboard.Unwatch();
    EXPECT_EQ(read.wait_for(2s), std::future_status::ready);
    Stay(50ms); // It comes to it only now.
}
}
