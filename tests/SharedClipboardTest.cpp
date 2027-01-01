#include "SharedClipboard.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Computers.h"

// A host and two clients, each with its own invented clipboard, connected through the network of this computer.
namespace
{
namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using testing::ElementsAre;
using testing::IsEmpty;
using testing::SizeIs;

std::string ReadAll(const fs::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void WriteAll(const fs::path& path, const std::string& content) { std::ofstream(path, std::ios::binary) << content; }

// The network between the host and one client. What a transfer shows can only be seen while it lasts, and how fast a computer is,
// no test knows. So this network can be so slow that no transfer comes to its end.
class Network
{
public:
    explicit Network(uint16_t host) : m_host(host), m_listener(ListenAnywhere(m_port)), m_accepting([this] { Accept(); }) {}
    ~Network()
    {
        m_over = true;
        m_accepting.join();
        for (const auto& way : m_ways)
        {
            Shutdown(way->client);
            Shutdown(way->host);
            way->there.join();
            way->back.join();
            Close(way->client);
            Close(way->host);
        }
        Close(m_listener);
    }
    Network(const Network&) = delete;
    Network& operator=(const Network&) = delete;

    // Here the client finds its host.
    [[nodiscard]] uint16_t Port() const { return m_port; }

    std::atomic<bool> slow{false};
    std::atomic<bool> held{false}; // Nothing comes through at all.

private:
    struct Way
    {
        Socket client, host;
        std::thread there, back;
    };

    void Accept()
    {
        while (!m_over)
        {
            if (!WaitReadable(m_listener, 20)) continue;
            Ip4 peer = 0;
            const Socket client = AcceptLocal(m_listener, peer);
            const Socket host = client == NoSocket ? NoSocket : Connect(ThisComputer, m_host, 2000, m_over);
            if (host == NoSocket)
            {
                if (client != NoSocket) Close(client);
                continue;
            }
            // Longer than any test: the two at the ends decide themselves when it has been silent for too long.
            for (const Socket s : {client, host}) PrepareForInput(s, 60'000);
            m_ways.push_back(std::make_unique<Way>(Way{.client = client, .host = host, .there = {}, .back = {}}));
            m_ways.back()->there = std::thread([=, this] { Pass(client, host); });
            m_ways.back()->back = std::thread([=, this] { Pass(host, client); });
        }
    }

    void Pass(Socket from, Socket to) const
    {
        std::vector<char> block(65'536);
        while (const size_t size = ReceiveSome(from, block.data(), slow ? block.size() / 4 : block.size()))
        {
            if (slow) std::this_thread::sleep_for(10ms);
            while (held && !m_over) std::this_thread::sleep_for(1ms);
            if (!SendAll(to, block.data(), size)) break;
        }
        Shutdown(from);
        Shutdown(to);
    }

    const uint16_t m_host;
    uint16_t m_port = 0;
    const Socket m_listener;
    std::atomic<bool> m_over{false};
    std::vector<std::unique_ptr<Way>> m_ways; // Only for the thread, until it has ended.
    std::thread m_accepting;
};

// A program that knows the code and connects as a client, but does only what the test wants.
class Stranger
{
public:
    Stranger(uint16_t port, const Key256& master, uint8_t id)
        : m_thread(
              [this, port, master, id]
              {
                  ClientInfo me{.id = {id}, .name = "stranger"};
                  const Socket s = Connect(ThisComputer, port, 2000, m_over);
                  if (s != NoSocket) m_link.Run(s, master, false, me, [] {}, [this](const Msg& msg) { Add(msg); });
                  m_ended = true;
              })
    {
    }
    ~Stranger()
    {
        m_over = true;
        while (!m_ended)
        {
            m_link.Interrupt();
            std::this_thread::sleep_for(1ms);
        }
        m_thread.join();
    }
    Stranger(const Stranger&) = delete;
    Stranger& operator=(const Stranger&) = delete;

    void TellPort(uint16_t port)
    {
        Msg msg;
        msg.type = MsgType::Listening;
        msg.x = port;
        m_link.Post(msg);
    }
    void Copy(const CopyInfo& info, int32_t number)
    {
        Msg msg;
        msg.type = MsgType::Copied;
        msg.a = static_cast<uint8_t>(info.kind);
        msg.x = info.count;
        msg.y = number;
        m_link.Post(msg);
    }
    // For the copy with this number, or 0.
    uint64_t TicketFor(int32_t number)
    {
        const std::scoped_lock lock(m_mutex);
        uint64_t ticket = 0;
        for (const Msg& msg : m_messages)
        {
            if (msg.type == MsgType::Ticket) ticket = TicketOf(msg);
            if (msg.type == MsgType::Grant && ticket && msg.x == number) return ticket;
        }
        return 0;
    }
    // Where it was called to.
    std::vector<uint16_t> Calls()
    {
        const std::scoped_lock lock(m_mutex);
        std::vector<uint16_t> ports;
        for (const Msg& msg : m_messages)
            if (msg.type == MsgType::Call) ports.push_back(static_cast<uint16_t>(msg.y));
        return ports;
    }

private:
    void Add(const Msg& msg)
    {
        const std::scoped_lock lock(m_mutex);
        m_messages.push_back(msg);
    }

    std::mutex m_mutex;
    std::vector<Msg> m_messages;
    Link m_link;
    std::atomic<bool> m_over{false}, m_ended{false};
    std::thread m_thread;
};

class SharedClipboardTest : public ComputersTest
{
protected:
    void SetUp() override
    {
        fs::create_directories(files);
        // So that it does not matter which one comes first.
        ClientList known;
        known.Meet({.id = {1}, .name = "first"}, Side::Right);
        known.Meet({.id = {2}, .name = "second"}, Side::Left);
        host.bridge.Host().SetList(known);
        host.StartAsHost(master);
        ASSERT_TRUE(WaitFor([&] { return host.status.Has(Status::Waiting); }));
        first.StartAsClient(master, 1);
        second.StartAsClient(master, 2);
        // Until the capture knows both, the cursor cannot go there.
        ASSERT_TRUE(WaitFor(
            [&]
            {
                host.capture.RunTasks();
                return host.capture.host && host.capture.sides.size() == 2;
            }));
        for (const uint16_t p : {firstPort, secondPort})
            if (!blocked.contains(p))
            {
                ASSERT_TRUE(WaitFor([&] { return IsOpen(p); }));
            }
        LetTheHostLook();
    }
    void TearDown() override
    {
        network.slow = network.held = false;
        {
            // All at once: each of them takes a moment.
            std::vector<std::future<void>> stops;
            for (Computer* c : {&first, &second, &host})
                stops.push_back(std::async(std::launch::async, [c] { c->bridge.Stop(); }));
        }
        for (const auto& [p, listener] : blocked) Close(listener);
        fs::remove_all(files);
    }

    // The host looks every 50 ms at what has changed, and nobody hears about that. Also for what must not happen.
    static void LetTheHostLook() { std::this_thread::sleep_for(80ms); }
    static bool IsOpen(uint16_t p)
    {
        const std::atomic<bool> stop{false};
        const Socket s = Connect(ThisComputer, p, 1000, stop);
        if (s != NoSocket) Close(s);
        return s != NoSocket;
    }

    void GoToFirst() { ASSERT_TRUE(host.capture.host.load()->Enter(Side::Right, 100)); }
    void GoToSecond() { ASSERT_TRUE(host.capture.host.load()->Enter(Side::Left, 100)); }
    void ComeBack() { host.capture.host.load()->Reset(); }
    static bool GetsOffer(Computer& c, CopyKind kind)
    {
        return WaitFor([&] { return c.clipboard.Offered().kind == kind; });
    }
    static bool GetsOffer(Computer& c, const CopyInfo& info)
    {
        return WaitFor([&] { return c.clipboard.Offered() == info; });
    }
    static bool LosesOffer(Computer& c) { return GetsOffer(c, CopyKind::None); }
    // What the window of the host shows, 0: first, 1: second.
    CopyState StateOf(size_t client) { return host.bridge.Host().Clients().at(client).copy; }
    CopyState StateOfHost() { return host.bridge.Host().OwnCopy(); }
    static void Share(Computer& c, bool on)
    {
        Settings settings;
        settings.shareClipboard = on;
        c.bridge.Update(settings);
    }

    // From other computers.
    static bool HasFiles(const Computer& c)
    {
        std::error_code error;
        return fs::directory_iterator(c.clipboard.Folder(), error) != fs::directory_iterator();
    }

    // Without content, so it is made at once and needs no place here.
    fs::path MakeLarge(const std::string& name) const
    {
        WriteAll(files / name, "begin");
        fs::resize_file(files / name, LargeSize);
        return files / name;
    }
    std::vector<fs::path> MakeTwo() const
    {
        for (const char* name : {"a", "b"}) WriteAll(files / name, name);
        return {files / "a", files / "b"};
    }
    // A large file between the host and second. Afterwards it is on its way, and stays there until the network is fast again.
    std::shared_ptr<Fetch> BeginSlowly(Computer& from, Computer& to)
    {
        network.slow = true;
        from.clipboard.CopyFiles({MakeLarge("large")});
        if (&to == &second) GoToSecond();
        EXPECT_TRUE(GetsOffer(to, CopyKind::Files));
        std::shared_ptr<Fetch> fetch = to.clipboard.Paste();
        if (fetch)
        {
            EXPECT_TRUE(WaitFor([&] { return fetch->State().percent > 0; }));
        }
        return fetch;
    }
    static void StopQuickly(Computer& c)
    {
        const auto start = Clock::now();
        c.bridge.Stop();
        EXPECT_LT(Clock::now() - start, 2s);
    }

    // A program that knows the code connects to this port. What it gets for this ticket.
    std::string Ask(uint16_t p, uint64_t ticket)
    {
        const std::atomic<bool> stop{false};
        Session session{.socket = Connect(ThisComputer, p, 2000, stop), .tx = {}, .rx = {}};
        if (session.socket == NoSocket) return "no connection";
        PrepareForInput(session.socket, 2000);
        Purpose purpose = Purpose::Clipboard;
        EXPECT_FALSE(Greet(session, master, false, purpose));
        EXPECT_TRUE(SendAsk(session, ticket, AskRole::Wants));
        Fetch fetch(ticket, {CopyKind::Text, 1}, {}, nullptr, [] {});
        fetch.Receive(session, [] { return true; });
        Close(session.socket);
        if (fetch.Problem() == CopyProblem::Gone) return "gone";
        return fetch.Problem() == CopyProblem::None ? fetch.Text() : "another problem";
    }

    static constexpr uintmax_t LargeSize = 8 << 20;
    static constexpr CopyInfo OneText{CopyKind::Text, 1}, OneFile{CopyKind::Files, 1}, TwoFiles{CopyKind::Files, 2}, Nothing{};
    const fs::path files = fs::temp_directory_path() / ("InputHopCopied-" + std::to_string(std::random_device()()));
    const uint16_t firstPort = LoopbackPort(), secondPort = LoopbackPort(); // Where the clients take connections.
    std::map<uint16_t, Socket> blocked; // Another program has them.
    Network network{port}; // Between the host and second. From first to second it goes another way.
    Computer host{port}, first{port, firstPort}, second{network.Port(), secondPort};
};

TEST_F(SharedClipboardTest, TextGoesFromTheHostToAClient)
{
    host.clipboard.CopyText("one\ntwo");
    GoToFirst();
    ASSERT_TRUE(GetsOffer(first, CopyKind::Text));
    EXPECT_EQ(host.clipboard.reads, 0) << "nothing is sent before the paste";
    const auto fetch = first.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Text(), "one\ntwo");
}

TEST_F(SharedClipboardTest, TextGoesFromAClientToTheHost)
{
    first.clipboard.CopyText("from the client");
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    const auto fetch = host.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Text(), "from the client");
}

TEST_F(SharedClipboardTest, TextGoesFromOneClientToTheOther)
{
    first.clipboard.CopyText("straight");
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    const auto fetch = second.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Text(), "straight");
}

TEST_F(SharedClipboardTest, FilesAndFoldersArrive)
{
    const std::string large(3'000'000, 'x');
    WriteAll(files / "a.txt", "content");
    fs::create_directories(files / "folder" / "inner");
    WriteAll(files / "folder" / "inner" / "large", large);
    WriteAll(files / "folder" / "empty", "");
    first.clipboard.CopyFiles({files / "a.txt", files / "folder"});
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Files));
    const auto fetch = second.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    const std::vector<fs::path> tops = fetch->Tops();
    ASSERT_EQ(tops.size(), 2U);
    EXPECT_EQ(tops[0].filename(), "a.txt");
    EXPECT_EQ(ReadAll(tops[0]), "content");
    EXPECT_EQ(ReadAll(tops[1] / "inner" / "large"), large);
    EXPECT_TRUE(fs::is_empty(tops[1] / "empty"));
}

// Who has the last copy, and who may have it.

TEST_F(SharedClipboardTest, OnlyTheLastOfSeveralCopiesCanBePasted)
{
    host.clipboard.CopyText("one");
    first.clipboard.CopyText("two");
    ASSERT_TRUE(WaitFor([&] { return StateOf(0).copied == OneText; }));
    EXPECT_EQ(StateOfHost().copied, Nothing);
    WriteAll(files / "three", "3");
    host.clipboard.CopyFiles({files / "three"});
    EXPECT_EQ(StateOfHost().copied, OneFile);
    EXPECT_EQ(StateOf(0).copied, Nothing);
    first.clipboard.CopyText("four");
    ASSERT_TRUE(WaitFor([&] { return StateOf(0).copied == OneText; }));
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    const auto fetch = second.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Text(), "four");
    EXPECT_EQ(host.clipboard.reads, 0);
    EXPECT_EQ(first.clipboard.reads, 1);
}

TEST_F(SharedClipboardTest, ACopyOnTheActiveComputerTakesThePlaceOfTheOffer)
{
    first.clipboard.CopyText("from first");
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    second.clipboard.CopyText("its own");
    ASSERT_TRUE(WaitFor([&] { return StateOf(1).copied == OneText; }));
    EXPECT_EQ(StateOf(0).copied, Nothing);
    LetTheHostLook();
    EXPECT_EQ(second.clipboard.Paste(), nullptr) << "it does not get its own copy from somewhere else";
    ComeBack();
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    const auto fetch = host.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Text(), "its own");
}

TEST_F(SharedClipboardTest, SomethingThatCannotBeSentTakesThePlaceOfTheCopy)
{
    first.clipboard.CopyText("text");
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    first.clipboard.CopySomethingElse();
    EXPECT_TRUE(LosesOffer(host));
    EXPECT_EQ(StateOf(0).copied, Nothing);

    first.clipboard.CopyText("text");
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    second.clipboard.Clear();
    LetTheHostLook();
    EXPECT_EQ(host.clipboard.Offered(), OneText) << "nobody has copied anything";
    second.clipboard.CopySomethingElse();
    EXPECT_TRUE(LosesOffer(host)) << "also on another computer";
}

TEST_F(SharedClipboardTest, WhatWasNotFetchedGoesAwayWithItsComputer)
{
    first.clipboard.CopyText("text");
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    ASSERT_TRUE(second.clipboard.Paste()->WaitForAll());
    ComeBack();
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    first.bridge.Stop();
    EXPECT_TRUE(LosesOffer(host));
    EXPECT_EQ(StateOf(0).copied, Nothing);
    LetTheHostLook();
    const auto again = second.clipboard.Paste();
    ASSERT_TRUE(again) << "what was fetched stays";
    EXPECT_TRUE(again->WaitForAll());
    EXPECT_EQ(again->Text(), "text");
}

TEST_F(SharedClipboardTest, APausedClientGivesNothing)
{
    first.clipboard.CopyText("before");
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    host.bridge.Host().SetStopped({1}, true);
    EXPECT_TRUE(LosesOffer(host));
    EXPECT_EQ(StateOf(0).copied, Nothing);
    first.clipboard.CopyText("while it is paused");
    LetTheHostLook();
    EXPECT_EQ(host.clipboard.Offered(), Nothing);
    EXPECT_EQ(StateOf(0).copied, Nothing);
    host.bridge.Host().SetStopped({1}, false);
    LetTheHostLook();
    first.clipboard.CopyText("after");
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    const auto fetch = host.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Text(), "after");
}

TEST_F(SharedClipboardTest, APausedClientGetsNothing)
{
    host.clipboard.CopyText("text");
    GoToFirst();
    ASSERT_TRUE(GetsOffer(first, CopyKind::Text));
    host.bridge.Host().SetStopped({1}, true);
    EXPECT_TRUE(LosesOffer(first));
    host.clipboard.CopyText("while it is paused");
    LetTheHostLook();
    EXPECT_EQ(first.clipboard.Offered(), Nothing);
    EXPECT_EQ(host.clipboard.reads, 0);
}

TEST_F(SharedClipboardTest, AClientThatIsPausedInTheMiddleGetsNoMore)
{
    const auto fetch = BeginSlowly(host, second);
    ASSERT_TRUE(fetch);
    host.bridge.Host().SetStopped({2}, true);
    EXPECT_TRUE(WaitFor([&] { return fetch->Ended(); }));
    EXPECT_TRUE(fetch->Failed()) << "it has come to its end as if nothing had happened";
}

TEST_F(SharedClipboardTest, TheOfferDoesNotOutliveItsComputer)
{
    const auto fetch = BeginSlowly(second, host);
    ASSERT_TRUE(fetch);
    ASSERT_TRUE(WaitFor([&] { return StateOfHost().getting == OneFile; }));
    // It may still come to its end, so the promise stays for now.
    host.bridge.Host().SetStopped({2}, true);
    ASSERT_TRUE(WaitFor([&] { return StateOf(1).copied == Nothing; }));
    host.bridge.Clipboard().Cancel();
    EXPECT_FALSE(fetch->WaitForAll());
    EXPECT_TRUE(LosesOffer(host)) << "nobody can keep this promise any more";
}

// Twice, and at the same time.

TEST_F(SharedClipboardTest, PastingTwiceSendsOnce)
{
    first.clipboard.CopyText("text");
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    ASSERT_TRUE(second.clipboard.Paste()->WaitForAll());
    const auto again = second.clipboard.Paste();
    ASSERT_TRUE(again->WaitForAll());
    EXPECT_EQ(again->Text(), "text");
    EXPECT_EQ(first.clipboard.reads, 1);
}

TEST_F(SharedClipboardTest, WhoeverOnlyLooksAtTheListDoesNotPaste)
{
    first.clipboard.CopyFiles(MakeTwo());
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    const auto look = second.clipboard.Look();
    ASSERT_TRUE(look->WaitForList());
    EXPECT_THAT(look->Entries(), SizeIs(2));
    LetTheHostLook();
    EXPECT_FALSE(look->Ended()) << "nobody has asked for the content";
    EXPECT_EQ(look->State().percent, 0);
    const auto paste = second.clipboard.Paste();
    EXPECT_EQ(paste, look);
    ASSERT_TRUE(paste->WaitForAll());
    EXPECT_EQ(ReadAll(paste->Tops().at(1)), "b");
    EXPECT_EQ(first.clipboard.reads, 1);
}

TEST_F(SharedClipboardTest, OnlyFilesThatHaveChangedAreFetchedAgain)
{
    WriteAll(files / "same", "same");
    WriteAll(files / "other", "old");
    first.clipboard.CopyFiles({files / "same", files / "other"});
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Files));
    const auto before = second.clipboard.Paste();
    ASSERT_TRUE(before->WaitForAll());
    WriteAll(files / "other", "newer");
    // A program asks several times for one paste. Only later it is another one.
    std::shared_ptr<Fetch> after;
    ASSERT_TRUE(WaitFor([&] { return (after = second.clipboard.Paste()) != before; }));
    ASSERT_TRUE(after->WaitForAll());
    EXPECT_EQ(first.clipboard.reads, 2);
    ASSERT_THAT(after->Tops(), SizeIs(2));
    EXPECT_EQ(ReadAll(after->Tops()[0]), "same");
    EXPECT_EQ(fs::hard_link_count(after->Tops()[0]), 2U) << "it is the file of the first paste";
    EXPECT_EQ(ReadAll(after->Tops()[1]), "newer");
    EXPECT_EQ(ReadAll(before->Tops()[1]), "old") << "somebody may still be reading it";
}

TEST_F(SharedClipboardTest, TwoPastesAtTheSameTimeShareOneTransfer)
{
    const auto fetch = BeginSlowly(host, second);
    ASSERT_TRUE(fetch);
    const auto again = second.clipboard.Paste();
    EXPECT_FALSE(fetch->Ended());
    EXPECT_EQ(again, fetch);
    auto waits = std::async(std::launch::async, [&] { return again->WaitForAll(); });
    network.slow = false;
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_TRUE(waits.get());
    EXPECT_EQ(host.clipboard.reads, 1);
}

TEST_F(SharedClipboardTest, AThirdComputerFetchesFromTheOneWithTheCopy)
{
    first.clipboard.CopyText("text");
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    ASSERT_TRUE(second.clipboard.Paste()->WaitForAll());
    ComeBack();
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    const auto fetch = host.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Text(), "text");
    EXPECT_EQ(first.clipboard.reads, 2);
    EXPECT_EQ(second.clipboard.reads, 0);
    EXPECT_EQ(StateOf(0).copied, OneText) << "it still has the last copy";
}

TEST_F(SharedClipboardTest, TheTransferGoesOnWhenTheCursorLeaves)
{
    const auto fetch = BeginSlowly(host, second);
    ASSERT_TRUE(fetch);
    ASSERT_TRUE(WaitFor([&] { return StateOf(1).getting == OneFile; }));
    ComeBack();
    EXPECT_FALSE(host.bridge.Host().Clients().at(1).active);
    const uint8_t percent = StateOf(1).percent;
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).percent > percent; })) << "its row keeps the progress";
    EXPECT_EQ(StateOf(1).getting, OneFile);
    EXPECT_FALSE(fetch->Ended());
    network.slow = false;
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_TRUE(WaitFor([&] { return StateOf(1) == CopyState{}; }));
}

TEST_F(SharedClipboardTest, TheOldTransferGoesOnToItsEnd)
{
    const auto fetch = BeginSlowly(host, second);
    ASSERT_TRUE(fetch);
    ASSERT_TRUE(WaitFor([&] { return StateOfHost().giving == OneFile; }));
    first.clipboard.CopyText("new");
    ASSERT_TRUE(WaitFor([&] { return StateOf(0).copied == OneText; }));
    EXPECT_EQ(StateOfHost().copied, Nothing);
    EXPECT_EQ(StateOfHost().giving, OneFile) << "until it is done";
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    // Also when it is made on the two computers themselves.
    host.clipboard.CopyText("newer");
    second.clipboard.CopyText("the newest");
    ASSERT_TRUE(WaitFor([&] { return StateOf(1).copied == OneText; }));
    EXPECT_FALSE(fetch->Ended());
    network.slow = false;
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fs::file_size(fetch->Tops().at(0)), LargeSize);
    EXPECT_TRUE(WaitFor([&] { return StateOfHost() == CopyState{}; }));
    EXPECT_TRUE(WaitFor([&] { return StateOf(1) == CopyState{.copied = OneText}; }));
}

// The user has pasted, and that is when the transfer begins. What the computers still have to do for it, nobody sees.
TEST_F(SharedClipboardTest, APasteThatHasJustBegunOutlivesANewCopy)
{
    host.clipboard.CopyText("old");
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    network.held = true;
    const auto fetch = second.clipboard.Paste();
    first.clipboard.CopyText("new");
    ASSERT_TRUE(WaitFor([&] { return StateOf(0).copied == OneText; }));
    network.held = false;
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Text(), "old");
}

TEST_F(SharedClipboardTest, FilesOfSeveralCopiesWaitInLineAndTextDoesNot)
{
    const auto one = BeginSlowly(host, second);
    ASSERT_TRUE(one);
    first.clipboard.CopyFiles(MakeTwo());
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    const auto two = second.clipboard.Paste();
    // Otherwise the next copy may come too early for it, see APasteThatHasJustBegunOutlivesANewCopy.
    ASSERT_TRUE(two->WaitForList());
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).waiting == 1; }));
    EXPECT_EQ(StateOf(1).getting, OneFile) << "the row shows the one that is going";

    WriteAll(files / "c", "c");
    host.clipboard.CopyFiles({files / "c"});
    ASSERT_TRUE(GetsOffer(second, OneFile));
    const auto three = second.clipboard.Paste();
    ASSERT_TRUE(three->WaitForList());
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).waiting == 2; }));

    first.clipboard.CopyText("text");
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    const auto text = second.clipboard.Paste();
    ASSERT_TRUE(text->WaitForAll());
    EXPECT_EQ(text->Text(), "text");
    EXPECT_FALSE(one->Ended());
    EXPECT_FALSE(two->Ended());
    EXPECT_EQ(two->State().percent, 0);
    EXPECT_EQ(three->State().percent, 0);

    network.slow = false;
    ASSERT_TRUE(three->WaitForAll());
    EXPECT_EQ(one->Problem(), CopyProblem::None);
    EXPECT_EQ(two->Problem(), CopyProblem::None);
    EXPECT_LT(one->EndedAt(), two->EndedAt());
    EXPECT_LT(two->EndedAt(), three->EndedAt());
    EXPECT_THAT(two->Tops(), SizeIs(2));
    EXPECT_TRUE(WaitFor([&] { return StateOf(1) == CopyState{}; }));
}

TEST_F(SharedClipboardTest, TwoComputersFetchFromTheSameOne)
{
    const auto slow = BeginSlowly(host, second);
    ASSERT_TRUE(slow);
    ASSERT_TRUE(WaitFor([&] { return StateOfHost().giving == OneFile; }));
    GoToFirst();
    ASSERT_TRUE(GetsOffer(first, CopyKind::Files));
    const auto fast = first.clipboard.Paste();
    ASSERT_TRUE(fast->WaitForAll());
    EXPECT_EQ(fs::file_size(fast->Tops().at(0)), LargeSize);
    EXPECT_FALSE(slow->Ended());
    LetTheHostLook();
    EXPECT_EQ(StateOfHost().giving, OneFile) << "until the last one is done";
    network.slow = false;
    ASSERT_TRUE(slow->WaitForAll());
    EXPECT_TRUE(WaitFor([&] { return StateOfHost().giving == Nothing; }));
    EXPECT_EQ(StateOfHost().copied, OneFile);
}

TEST_F(SharedClipboardTest, FilesThatAreHereDoNotWaitForAComputerThatHasGone)
{
    first.clipboard.CopyFiles(MakeTwo());
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    const auto before = second.clipboard.Paste();
    ASSERT_TRUE(before->WaitForAll());
    first.bridge.Stop();
    // Later than that it asks the other computer again, usually.
    std::this_thread::sleep_for(3100ms);
    const auto start = Clock::now();
    const auto after = second.clipboard.Paste();
    ASSERT_TRUE(after->WaitForAll());
    EXPECT_LT(Clock::now() - start, 2s) << "the program that pastes stands still for so long";
    EXPECT_EQ(ReadAll(after->Tops().at(1)), "b");
}

// What the window of the host shows.

TEST_F(SharedClipboardTest, TheHostShowsTheTransfer)
{
    for (const char* name : {"a", "c"}) WriteAll(files / name, name);
    network.slow = true;
    host.clipboard.CopyFiles({files / "a", MakeLarge("b"), files / "c"});
    constexpr CopyInfo Three{CopyKind::Files, 3};
    EXPECT_EQ(StateOfHost(), (CopyState{.copied = Three}));
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, Three));
    EXPECT_EQ(StateOf(1), CopyState{});
    const auto fetch = second.clipboard.Paste();

    ASSERT_TRUE(WaitFor([&] { return StateOf(1).getting == Three && StateOf(1).percent > 0; }));
    const CopyState early = StateOf(1);
    EXPECT_EQ(early.current, 2);
    EXPECT_LT(early.percent, 100);
    EXPECT_EQ(early.waiting, 0);
    EXPECT_TRUE(WaitFor([&] { return StateOfHost().giving == Three; }));
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).percent > early.percent; }));
    // The same is in the window of the client.
    const SharedClipboard::Progress own = second.bridge.Clipboard().Now();
    EXPECT_EQ(own.state.getting, Three);
    EXPECT_GE(own.state.percent, early.percent);
    EXPECT_EQ(own.from, OwnName());
    EXPECT_GE(own.time, 500ms);

    network.slow = false;
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_TRUE(WaitFor([&] { return StateOf(1) == CopyState{}; }));
    EXPECT_TRUE(WaitFor([&] { return StateOfHost() == CopyState{.copied = Three}; }));
}

TEST_F(SharedClipboardTest, TheHostShowsATransferToItself)
{
    const auto fetch = BeginSlowly(second, host);
    ASSERT_TRUE(fetch);
    EXPECT_TRUE(WaitFor([&] { return StateOfHost().getting == OneFile && StateOfHost().percent > 0; }));
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).giving == OneFile; }));
    network.slow = false;
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_TRUE(WaitFor([&] { return StateOfHost() == CopyState{}; }));
    EXPECT_TRUE(WaitFor([&] { return StateOf(1) == CopyState{.copied = OneFile}; }));
}

// The connection for the mouse has nothing to do with the transfer, so that one goes on.
TEST_F(SharedClipboardTest, TheHostStillShowsTheTransferAfterAReconnect)
{
    const auto fetch = BeginSlowly(second, host);
    ASSERT_TRUE(fetch);
    ASSERT_TRUE(WaitFor([&] { return StateOf(1).giving == OneFile; }));
    {
        // The host takes this for the same client, which has come back, and ends its old connection.
        const Stranger same(port, master, 2);
        ASSERT_TRUE(WaitFor([&] { return StateOf(1).giving == Nothing; }));
    }
    ASSERT_TRUE(WaitFor([&] { return second.status.Count(Status::Connected) == 2; }));
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).giving == OneFile || fetch->Ended(); }));
    EXPECT_FALSE(fetch->Ended()) << "all the time its row has said nothing";
}

TEST_F(SharedClipboardTest, TheHostHearsWhatWasWrong)
{
    first.clipboard.CopyText(std::string(MaxTextSize + 1, 'x'));
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    EXPECT_FALSE(second.clipboard.Paste()->WaitForAll());
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).problem == CopyProblem::TooLarge; }));
    EXPECT_EQ(StateOf(0).problem, CopyProblem::None);

    // One of two is not there any more: the other one comes.
    WriteAll(files / "a", "a");
    first.clipboard.CopyFiles({files / "a", files / "deleted"});
    ASSERT_TRUE(GetsOffer(second, CopyKind::Files));
    const auto fetch = second.clipboard.Paste();
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_THAT(fetch->Tops(), SizeIs(1));
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).problem == CopyProblem::LeftOut; }));

    first.clipboard.CopyText("good");
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    EXPECT_TRUE(second.clipboard.Paste()->WaitForAll());
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).problem == CopyProblem::None; })) << "the next paste was good";
}

TEST_F(SharedClipboardTest, AFileThatChangesOnTheWayIsNotInserted)
{
    const auto fetch = BeginSlowly(second, host);
    ASSERT_TRUE(fetch);
    fs::resize_file(files / "large", LargeSize + 1);
    network.slow = false;
    EXPECT_FALSE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::Changed);
    EXPECT_TRUE(WaitFor([&] { return StateOfHost().problem == CopyProblem::Changed; }));
}

TEST_F(SharedClipboardTest, CancelEndsOneTransferAndTheNextBegins)
{
    const auto one = BeginSlowly(host, second);
    ASSERT_TRUE(one);
    first.clipboard.CopyFiles(MakeTwo());
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    const auto two = second.clipboard.Paste();
    ASSERT_TRUE(WaitFor([&] { return StateOf(1).waiting == 1; }));
    second.bridge.Clipboard().Cancel();
    EXPECT_FALSE(one->WaitForAll());
    EXPECT_EQ(one->Problem(), CopyProblem::Cancelled);
    EXPECT_TRUE(two->WaitForAll());
    EXPECT_TRUE(WaitFor([&] { return StateOf(1) == CopyState{.problem = CopyProblem::Cancelled}; }));
    EXPECT_TRUE(WaitFor([&] { return StateOfHost().giving == Nothing; })) << "the other side does not go on sending";
}

TEST_F(SharedClipboardTest, ACancelledTransferLeavesNothingBehind)
{
    auto fetch = BeginSlowly(host, second);
    ASSERT_TRUE(fetch);
    ASSERT_TRUE(WaitFor([&] { return StateOf(1).getting == OneFile; }));
    second.bridge.Clipboard().Cancel();
    fetch.reset();
    EXPECT_TRUE(WaitFor([&] { return !HasFiles(second); }));
}

// On and off.

TEST_F(SharedClipboardTest, AClientWithTheClipboardOffGivesAndGetsNothing)
{
    first.bridge.Stop();
    ASSERT_TRUE(WaitFor(
        [&]
        {
            host.capture.RunTasks();
            return host.capture.sides.size() == 1;
        }));
    Settings settings;
    settings.isHost = false;
    settings.address = L"127.0.0.1";
    settings.id = {1};
    settings.shareClipboard = false;
    first.bridge.Start(settings, master);
    ASSERT_TRUE(WaitFor(
        [&]
        {
            host.capture.RunTasks();
            return first.status.Last() == Status::Connected && host.capture.sides.size() == 2;
        }));
    first.clipboard.CopyText("text");
    host.clipboard.CopyText("from the host");
    GoToFirst();
    LetTheHostLook();
    EXPECT_EQ(StateOf(0), CopyState{});
    EXPECT_EQ(first.clipboard.Offered(), Nothing);
    EXPECT_FALSE(IsOpen(firstPort));

    settings.shareClipboard = true;
    first.bridge.Update(settings);
    LetTheHostLook();
    first.clipboard.CopyText("now it is on");
    ComeBack();
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    const auto fetch = host.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Text(), "now it is on");
}

TEST_F(SharedClipboardTest, TurningItOffTakesTheCopyAway)
{
    first.clipboard.CopyText("text");
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    Share(first, false);
    EXPECT_TRUE(LosesOffer(host));
    EXPECT_EQ(StateOf(0).copied, Nothing);

    host.clipboard.CopyText("from the host");
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text)) << "the others go on";
    Share(second, false);
    EXPECT_EQ(second.clipboard.Offered(), Nothing);
}

TEST_F(SharedClipboardTest, TheLastCopyIsOfferedAfterTurningItOn)
{
    Share(first, false);
    host.clipboard.CopyText("text");
    GoToFirst();
    LetTheHostLook();
    Share(first, true);
    EXPECT_TRUE(GetsOffer(first, CopyKind::Text));
    ComeBack();
    LetTheHostLook();
    GoToFirst();
    EXPECT_TRUE(GetsOffer(first, CopyKind::Text));
}

TEST_F(SharedClipboardTest, WithTheClipboardOfTheHostOffNobodyGetsAnything)
{
    first.clipboard.CopyText("text");
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    Share(host, false);
    EXPECT_TRUE(LosesOffer(second)) << "not from another client either";
    EXPECT_EQ(StateOf(0).copied, Nothing);
    first.clipboard.CopyText("text");
    host.clipboard.CopyText("from the host");
    LetTheHostLook();
    EXPECT_EQ(second.clipboard.Offered(), Nothing);
    EXPECT_EQ(StateOf(0), CopyState{});
    EXPECT_EQ(StateOfHost(), CopyState{});

    Share(host, true);
    LetTheHostLook();
    first.clipboard.CopyText("now it is on");
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    EXPECT_TRUE(second.clipboard.Paste()->WaitForAll());
}

TEST_F(SharedClipboardTest, TurningItOffEndsWhatThisComputerGets)
{
    const auto fetch = BeginSlowly(host, second);
    ASSERT_TRUE(fetch);
    const auto start = Clock::now();
    Share(second, false);
    EXPECT_LT(Clock::now() - start, 2s);
    EXPECT_TRUE(fetch->Ended());
    EXPECT_FALSE(fetch->WaitForAll());
    EXPECT_EQ(second.clipboard.Offered(), Nothing);
    EXPECT_TRUE(WaitFor([&] { return StateOf(1) == CopyState{} && StateOfHost().giving == Nothing; }));
    EXPECT_EQ(StateOfHost().copied, OneFile) << "the others can still have it";

    network.slow = false;
    Share(second, true);
    first.clipboard.CopyText("text");
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    EXPECT_TRUE(second.clipboard.Paste()->WaitForAll());
}

TEST_F(SharedClipboardTest, TurningItOffEndsWhatThisComputerGives)
{
    const auto fetch = BeginSlowly(second, host);
    ASSERT_TRUE(fetch);
    const auto start = Clock::now();
    Share(second, false);
    EXPECT_LT(Clock::now() - start, 2s);
    network.slow = false;
    EXPECT_FALSE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::Lost);
    EXPECT_TRUE(WaitFor([&] { return StateOfHost().problem == CopyProblem::Lost; }));
    EXPECT_TRUE(WaitFor([&] { return StateOf(1) == CopyState{}; }));
}

TEST_F(SharedClipboardTest, TurningItOffOnTheHostEndsItsTransfers)
{
    const auto fetch = BeginSlowly(host, second);
    ASSERT_TRUE(fetch);
    const auto start = Clock::now();
    Share(host, false);
    EXPECT_LT(Clock::now() - start, 2s);
    network.slow = false;
    EXPECT_FALSE(fetch->WaitForAll());
    // Either its message or the end of the connection comes first.
    EXPECT_TRUE(fetch->Problem() == CopyProblem::Cancelled || fetch->Problem() == CopyProblem::Lost);
}

// Stop in the middle of a transfer.

TEST_F(SharedClipboardTest, AClientThatGivesStopsAtOnce)
{
    const auto fetch = BeginSlowly(second, host);
    ASSERT_TRUE(fetch);
    StopQuickly(second);
    network.slow = false;
    EXPECT_FALSE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::Lost);
    EXPECT_TRUE(WaitFor([&] { return StateOfHost().problem == CopyProblem::Lost; }));
}

TEST_F(SharedClipboardTest, AClientThatGetsSomethingStopsAtOnce)
{
    const auto fetch = BeginSlowly(host, second);
    ASSERT_TRUE(fetch);
    first.clipboard.CopyFiles(MakeTwo());
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    const auto waiting = second.clipboard.Paste();
    StopQuickly(second);
    EXPECT_TRUE(fetch->Ended());
    EXPECT_FALSE(fetch->WaitForAll());
    EXPECT_TRUE(waiting->Ended());
    EXPECT_FALSE(waiting->WaitForAll());
    EXPECT_TRUE(WaitFor([&] { return StateOfHost().giving == Nothing; }));
}

TEST_F(SharedClipboardTest, AHostThatGivesStopsAtOnce)
{
    const auto fetch = BeginSlowly(host, second);
    ASSERT_TRUE(fetch);
    StopQuickly(host);
    network.slow = false;
    EXPECT_FALSE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::Lost);
}

TEST_F(SharedClipboardTest, AHostThatGetsSomethingStopsAtOnce)
{
    const auto fetch = BeginSlowly(second, host);
    ASSERT_TRUE(fetch);
    StopQuickly(host);
    EXPECT_TRUE(fetch->Ended());
    EXPECT_FALSE(fetch->WaitForAll());
    EXPECT_TRUE(WaitFor([&] { return second.bridge.Clipboard().Now().state.giving == Nothing; }));
}

TEST_F(SharedClipboardTest, TwoClientsGoOnWithoutTheHost)
{
    first.clipboard.CopyFiles({MakeLarge("large")});
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Files));
    const auto fetch = second.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForList());
    host.bridge.Stop();
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fs::file_size(fetch->Tops().at(0)), LargeSize);
}

TEST_F(SharedClipboardTest, StopDoesNotWaitForAFolderWithManyFiles)
{
    uint16_t strangePort = 0;
    const Socket listener = ListenAnywhere(strangePort);
    Stranger stranger(port, master, 3);
    ASSERT_TRUE(WaitFor([&] { return host.bridge.Host().Clients().size() == 3; }));
    LetTheHostLook();
    stranger.TellPort(strangePort);
    stranger.Copy({CopyKind::Folder, 1}, 1);
    ASSERT_TRUE(WaitFor([&] { return stranger.TicketFor(1) != 0; }));
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Folder));
    const auto fetch = second.clipboard.Paste();
    auto gives = std::async(std::launch::async,
                            [&]
                            {
                                Ip4 peer = 0;
                                Session session{.socket = AcceptLocal(listener, peer), .tx = {}, .rx = {}};
                                Purpose purpose{};
                                uint64_t ticket = 0;
                                AskRole role{};
                                EXPECT_FALSE(Greet(session, master, true, purpose));
                                EXPECT_TRUE(ReceiveAsk(session, ticket, role));
                                Given given;
                                given.list.info = {CopyKind::Folder, 1};
                                given.list.entries.push_back({.path = "folder", .folder = true});
                                for (int i = 1; i < 60'000; ++i)
                                    given.list.entries.push_back({.path = "folder/" + std::to_string(i)});
                                given.places.resize(given.list.entries.size());
                                Give(session, given, [] {});
                                Close(session.socket);
                            });
    // It has the list and begins to make the files.
    ASSERT_TRUE(WaitFor([&] { return HasFiles(second); }));
    StopQuickly(second);
    EXPECT_FALSE(fetch->WaitForAll());
    gives.get();
    Close(listener);
}

// Two clients, and who connects to whom.

TEST_F(SharedClipboardTest, AProgramWithoutTheTicketGetsNothing)
{
    first.clipboard.CopyText("secret");
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    const auto fetch = second.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    const uint64_t ticket = fetch->Ticket();
    EXPECT_EQ(first.clipboard.reads, 1);
    EXPECT_EQ(Ask(firstPort, 0), "gone");
    EXPECT_EQ(Ask(firstPort, ticket + 1), "gone");
    EXPECT_EQ(Ask(port, ticket), "gone") << "only the computer with the copy gives it";
    EXPECT_EQ(Ask(secondPort, ticket), "gone");
    EXPECT_EQ(first.clipboard.reads, 1) << "nobody has even looked what is there";
    EXPECT_EQ(Ask(firstPort, ticket), "secret") << "the ticket is what was missing";

    host.clipboard.CopyText("new");
    ASSERT_TRUE(WaitFor([&] { return StateOf(0).copied == Nothing; }));
    EXPECT_EQ(Ask(firstPort, ticket), "secret") << "somebody may have pasted just before, and is only on the way";
    first.clipboard.CopyText("newer");
    EXPECT_EQ(Ask(firstPort, ticket), "gone") << "a ticket is for one copy";
}

TEST_F(SharedClipboardTest, AClientTakesNoInputFromAnybodyWhoConnects)
{
    for (const Purpose wanted : {Purpose::Input, Purpose::Clipboard})
    {
        const std::atomic<bool> stop{false};
        Session session{.socket = Connect(ThisComputer, firstPort, 2000, stop), .tx = {}, .rx = {}};
        ASSERT_NE(session.socket, NoSocket);
        PrepareForInput(session.socket, 2000);
        Purpose purpose = wanted;
        EXPECT_FALSE(Greet(session, master, false, purpose));
        Msg enter;
        enter.type = MsgType::Enter;
        uint8_t frame[sizeof(Msg) + CipherStream::TagSize];
        session.tx.Seal(reinterpret_cast<const uint8_t*>(&enter), sizeof(enter), frame);
        SendAll(session.socket, frame, sizeof(frame));
        uint8_t answer = 0;
        EXPECT_TRUE(WaitReadable(session.socket, 2000));
        EXPECT_EQ(ReceiveSome(session.socket, &answer, 1), 0U) << "the connection has ended";
        Close(session.socket);
    }
    Key256 wrong = master;
    wrong[0] ^= 1;
    const std::atomic<bool> stop{false};
    Session session{.socket = Connect(ThisComputer, firstPort, 2000, stop), .tx = {}, .rx = {}};
    PrepareForInput(session.socket, 2000);
    Purpose purpose = Purpose::Clipboard;
    EXPECT_EQ(Greet(session, wrong, false, purpose), LinkResult::WrongCode);
    Close(session.socket);

    host.clipboard.CopyText("text");
    GoToFirst();
    ASSERT_TRUE(GetsOffer(first, CopyKind::Text));
    EXPECT_TRUE(first.clipboard.Paste()->WaitForAll()) << "and it goes on working";
    first.bridge.Stop();
    EXPECT_THAT(first.desktop.Take(), ElementsAre("move 4,4")) << "only from the host";
}

TEST_F(SharedClipboardTest, AComputerThatCannotBeReachedIsCalled)
{
    uint16_t strangePort = 0;
    const Socket listener = ListenAnywhere(strangePort);
    Stranger stranger(port, master, 3);
    ASSERT_TRUE(WaitFor([&] { return host.bridge.Host().Clients().size() == 3; }));
    LetTheHostLook();
    stranger.TellPort(strangePort);
    stranger.Copy(OneText, 1);
    ASSERT_TRUE(WaitFor([&] { return stranger.TicketFor(1) != 0; }));
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));

    const auto connectAndGive = [&](const std::string& text, uint64_t ticket)
    {
        const std::atomic<bool> stop{false};
        Session session{.socket = Connect(ThisComputer, secondPort, 2000, stop), .tx = {}, .rx = {}};
        PrepareForInput(session.socket, 2000);
        Purpose purpose = Purpose::Clipboard;
        EXPECT_FALSE(Greet(session, master, false, purpose));
        EXPECT_TRUE(SendAsk(session, ticket, AskRole::Has));
        Given given;
        given.text = text;
        given.list.info = OneText;
        given.list.entries.push_back({.path = {}, .folder = false, .program = false, .size = text.size(), .changed = 0});
        Give(session, given, [] {});
        Close(session.socket);
    };
    const auto one = second.clipboard.Paste();
    ASSERT_TRUE(WaitReadable(listener, 2000)) << "first it tries the direct way";
    Ip4 peer = 0;
    Close(AcceptLocal(listener, peer));
    ASSERT_TRUE(WaitFor([&] { return stranger.Calls() == std::vector{secondPort}; }));
    connectAndGive("nobody has asked for this", stranger.TicketFor(1) + 1);
    EXPECT_FALSE(one->Ended());
    connectAndGive("one", stranger.TicketFor(1));
    ASSERT_TRUE(one->WaitForAll());
    EXPECT_EQ(one->Text(), "one");
    LetTheHostLook();

    stranger.Copy(OneText, 2);
    ASSERT_TRUE(WaitFor([&] { return stranger.TicketFor(2) != 0; }));
    std::shared_ptr<Fetch> two;
    ASSERT_TRUE(WaitFor([&] { return (two = second.clipboard.Paste()) != one; }));
    ASSERT_TRUE(WaitFor([&] { return stranger.Calls().size() == 2; }));
    EXPECT_FALSE(WaitReadable(listener, 0)) << "it remembers that this does not work";
    connectAndGive("two", stranger.TicketFor(2));
    ASSERT_TRUE(two->WaitForAll());
    EXPECT_EQ(two->Text(), "two");
    Close(listener);
}

// Another program has the port, so nobody can connect to first.
class FirstIsBlockedTest : public SharedClipboardTest
{
protected:
    FirstIsBlockedTest() { blocked[firstPort] = Listen(firstPort, ThisComputer); }
};

// Both at once: the direct way is closed, and the copy is not the last one any more.
TEST_F(FirstIsBlockedTest, APasteAtTheMomentOfANewCopyGetsTheOldOne)
{
    first.clipboard.CopyText("old");
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    const auto fetch = second.clipboard.Paste();
    host.clipboard.CopyText("new");
    ASSERT_TRUE(fetch->WaitForAll()) << static_cast<int>(fetch->Problem());
    EXPECT_EQ(fetch->Text(), "old");
}

TEST_F(FirstIsBlockedTest, ThenItConnectsItself)
{
    WriteAll(files / "a", "a");
    first.clipboard.CopyFiles({files / "a"});
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Files));
    const auto start = Clock::now();
    const auto fetch = second.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_LT(Clock::now() - start, 1s);
    EXPECT_EQ(ReadAll(fetch->Tops().at(0)), "a");
    EXPECT_FALSE(WaitReadable(blocked.at(firstPort), 0)) << "first has said that it takes no connections";

    // And the other way round nothing is different.
    second.clipboard.CopyText("back");
    GoToFirst();
    ASSERT_TRUE(GetsOffer(first, CopyKind::Text));
    const auto back = first.clipboard.Paste();
    ASSERT_TRUE(back->WaitForAll());
    EXPECT_EQ(back->Text(), "back");
}

class BothAreBlockedTest : public FirstIsBlockedTest
{
protected:
    BothAreBlockedTest() { blocked[secondPort] = Listen(secondPort, ThisComputer); }
};

TEST_F(BothAreBlockedTest, TheWindowSaysThatNeitherDirectionWorks)
{
    first.clipboard.CopyText("text");
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    const auto fetch = second.clipboard.Paste();
    EXPECT_FALSE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::Unreachable);
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).problem == CopyProblem::Unreachable; }));
    EXPECT_EQ(second.bridge.Clipboard().Now().state.problem, CopyProblem::Unreachable);
    EXPECT_EQ(first.clipboard.reads, 0);

    // With the host both can still talk, but the data does not go around through it.
    EXPECT_EQ(host.clipboard.reads, 0);
    ComeBack();
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    EXPECT_TRUE(host.clipboard.Paste()->WaitForAll());
}

TEST_F(BothAreBlockedTest, StopDoesNotWaitForTheOther)
{
    first.clipboard.CopyText("text");
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    const auto fetch = second.clipboard.Paste();
    StopQuickly(second);
    EXPECT_TRUE(fetch->Ended());
    EXPECT_FALSE(fetch->WaitForAll());
}
}
