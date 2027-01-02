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
#include "GivenCopy.h"
#include "Texts.h"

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
            End(*way);
        }
        Close(m_listener);
    }
    Network(const Network&) = delete;
    Network& operator=(const Network&) = delete;

    // Here the client finds its host.
    [[nodiscard]] uint16_t Port() const { return m_port; }

    std::atomic<bool> slow{false};
    std::atomic<bool> held{false}; // Nothing comes through at all.
    std::atomic<bool> down{false}; // Every connection breaks, and there are no new ones.
    std::atomic<bool> half{false}; // The same once, but only the client notices. Is false again when it is done.
    std::atomic<uint64_t> passed{0}; // How many bytes in both directions.
    std::atomic<uint64_t> most{UINT64_MAX}; // A new connection breaks when the host has sent more than that.
    std::atomic<bool> spareNext{false}; // But not the next one.
    std::atomic<int> connections{0};

private:
    struct Way
    {
        Socket client, host;
        uint64_t most = UINT64_MAX;
        std::atomic<bool> half{false};
        std::atomic<int> passing{2}; // How many of the two threads have not ended yet.
        std::thread there, back;
    };

    static void End(Way& way)
    {
        way.there.join();
        way.back.join();
        Close(way.client);
        Close(way.host);
    }

    // Not only at the end of the test: whoever is just sending may hear only by this that nobody reads any more, see Abort.
    void CloseEnded()
    {
        std::erase_if(m_ways,
                      [](const auto& way)
                      {
                          // With half the host must not notice anything.
                          if (way->passing || way->half) return false;
                          End(*way);
                          return true;
                      });
    }

    void Accept()
    {
        while (!m_over)
        {
            if (const bool once = half; once || down)
            {
                for (const auto& way : m_ways)
                {
                    way->half = way->half || once;
                    Shutdown(way->client);
                    if (!way->half) Shutdown(way->host);
                }
                half = false;
            }
            CloseEnded();
            if (!WaitReadable(m_listener, 20)) continue;
            Ip4 peer = 0;
            const Socket client = AcceptLocal(m_listener, peer);
            if (down)
            {
                if (client != NoSocket) Close(client);
                continue;
            }
            const Socket host = client == NoSocket ? NoSocket : Connect(ThisComputer, m_host, 2000, m_over);
            if (host == NoSocket)
            {
                if (client != NoSocket) Close(client);
                continue;
            }
            // Longer than any test: the two at the ends decide themselves when it has been silent for too long.
            for (const Socket s : {client, host}) PrepareForInput(s, 60'000);
            m_ways.push_back(std::make_unique<Way>());
            Way& way = *m_ways.back();
            way.client = client;
            way.host = host;
            way.most = spareNext.exchange(false) ? UINT64_MAX : most.load();
            ++connections;
            way.there = std::thread([&, client, host] { Pass(client, host, way); });
            way.back = std::thread([&, client, host] { Pass(host, client, way); });
        }
    }

    void Pass(Socket from, Socket to, Way& way)
    {
        uint64_t left = from == way.host ? way.most : UINT64_MAX;
        std::vector<char> block(65'536);
        while (const size_t size = ReceiveSome(from, block.data(), slow ? block.size() / 4 : block.size()))
        {
            if (slow) std::this_thread::sleep_for(10ms);
            while (held && !m_over) std::this_thread::sleep_for(1ms);
            passed += size;
            if (size > left || !SendAll(to, block.data(), size))
            {
                // This is for nobody any more. But what goes the other way still arrives: it may be the last words.
                if (from == way.client || !way.half) Abort(from);
                break;
            }
            left -= size;
        }
        for (const Socket s : {from, to})
            if (s == way.client || !way.half) Shutdown(s);
        --way.passing;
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

    void TextAhead(bool on)
    {
        Settings settings;
        settings.textAhead = on;
        host.bridge.Update(settings);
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
        EXPECT_TRUE(SendAsk(session, {.ticket = ticket, .role = AskRole::Wants}));
        Fetch fetch(ticket, {CopyKind::Text, 1}, {}, nullptr, [] {});
        if (!fetch.Receive(session, [] { return true; })) fetch.GiveUp();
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

// The program that pastes does not wait so long, and then the next paste has it at once.
TEST_F(SharedClipboardTest, ASlowTextIsThereForTheNextPaste)
{
    const std::string text(200'000, 'x');
    host.clipboard.CopyText(text);
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    network.held = true;
    auto fetch = second.clipboard.Paste();
    EXPECT_FALSE(fetch->WaitForAll(300ms));
    EXPECT_TRUE(fetch->SetLate());
    EXPECT_EQ(second.bridge.Clipboard().Now().lateTexts, 0U);
    fetch.reset();
    network.held = false;
    EXPECT_TRUE(WaitFor([&] { return host.clipboard.reads > 0; }));
    std::this_thread::sleep_for(300ms);
    fetch = second.clipboard.Paste();
    EXPECT_TRUE(fetch->WaitForAll(50ms));
    EXPECT_TRUE(fetch->Text() == text);
    EXPECT_EQ(host.clipboard.reads, 1);
    EXPECT_FALSE(fetch->SetLate()) << "it is there";
    EXPECT_EQ(second.bridge.Clipboard().Now().lateTexts, 1U) << "the user hears about it once";
    EXPECT_EQ(second.bridge.Clipboard().Now().lateProblem, CopyProblem::None);

    host.clipboard.Lose();
    host.clipboard.CopyText("lost");
    for (int i = 0; i < 3; ++i) LetTheHostLook();
    network.held = true;
    fetch = second.clipboard.Paste();
    EXPECT_FALSE(fetch->WaitForAll(300ms));
    EXPECT_TRUE(fetch->SetLate());
    network.held = false;
    EXPECT_TRUE(WaitFor([&] { return second.bridge.Clipboard().Now().lateTexts == 2U; }));
    EXPECT_NE(second.bridge.Clipboard().Now().lateProblem, CopyProblem::None);
}

// Only if somebody has turned it on, and on the host for all computers.
TEST_F(SharedClipboardTest, TextCanBeThereBeforeThePaste)
{
    TextAhead(true);
    first.clipboard.CopyText("one");
    ASSERT_TRUE(WaitFor([&] { return first.clipboard.reads == 1; })) << "the cursor is on the host";
    GoToSecond();
    ASSERT_TRUE(WaitFor([&] { return first.clipboard.reads == 2; }));
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(StateOf(1), CopyState{}) << "nobody has pasted yet";

    // Now it does not matter any more whether the other one is there.
    network.held = true;
    first.bridge.Stop();
    const auto fetch = second.clipboard.Paste();
    ASSERT_TRUE(fetch);
    EXPECT_TRUE(fetch->WaitForAll(50ms));
    EXPECT_EQ(fetch->Text(), "one");
}

TEST_F(SharedClipboardTest, FilesAreNeverSentBeforeThePaste)
{
    TextAhead(true);
    GoToSecond();
    host.clipboard.CopyFiles(MakeTwo());
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(host.clipboard.reads, 0);
    EXPECT_FALSE(HasFiles(second));
}

TEST_F(SharedClipboardTest, WithoutTheSettingNothingIsSentAhead)
{
    TextAhead(true);
    TextAhead(false);
    GoToSecond();
    host.clipboard.CopyText("secret");
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(host.clipboard.reads, 0);
}

// Nobody has asked for it, so nobody hears that it did not work. The paste tries it again.
TEST_F(SharedClipboardTest, AnEarlyAttemptThatFailsIsQuiet)
{
    TextAhead(true);
    GoToSecond();
    host.clipboard.Lose();
    host.clipboard.CopyText("text");
    ASSERT_TRUE(WaitFor([&] { return host.clipboard.reads > 0; }));
    std::this_thread::sleep_for(200ms);
    EXPECT_EQ(StateOf(1).problem, CopyProblem::None);
    host.clipboard.Lose(false);
    const auto fetch = second.clipboard.Paste();
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Text(), "text");

    // But what somebody pastes is told as always.
    host.clipboard.CopyText("other");
    ASSERT_TRUE(WaitFor([&] { return host.clipboard.reads > 2; }));
    std::this_thread::sleep_for(200ms);
    host.clipboard.Lose();
    host.clipboard.CopyText("third");
    ASSERT_TRUE(WaitFor([&] { return host.clipboard.reads > 3; }));
    std::this_thread::sleep_for(200ms);
    EXPECT_FALSE(second.clipboard.Paste()->WaitForAll());
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).problem == CopyProblem::Gone; }));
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

// The host has sent it before it heard of the picture.
TEST_F(SharedClipboardTest, AnOfferThatIsOnItsWayDoesNotReplaceAPicture)
{
    first.clipboard.CopyText("text");
    ASSERT_TRUE(WaitFor([&] { return StateOf(0).copied == OneText; }));
    network.held = true;
    GoToSecond();
    LetTheHostLook();
    second.clipboard.CopySomethingElse();
    std::atomic<bool> over{false}, replaced{false};
    std::thread looks(
        [&]
        {
            while (!over)
            {
                if (second.clipboard.Offered() == OneText) replaced = true;
                std::this_thread::sleep_for(100us);
            }
        });
    network.held = false;
    EXPECT_TRUE(WaitFor([&] { return StateOf(0).copied == Nothing; }));
    LetTheHostLook();
    over = true;
    looks.join();
    EXPECT_FALSE(replaced);
}

// The host answers a picture too. Otherwise the next offer would be taken for an older one, and it does not come twice.
TEST_F(SharedClipboardTest, RightAfterAPictureTheNextOfferIsTaken)
{
    GoToSecond();
    second.clipboard.CopySomethingElse();
    LetTheHostLook();
    first.clipboard.CopyText("text");
    EXPECT_TRUE(GetsOffer(second, CopyKind::Text));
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

// Explorer asks for the list first, also for a paste. Without it, it does nothing and says nothing.
TEST_F(SharedClipboardTest, TheWindowSaysWhyThereIsNoList)
{
    first.clipboard.CopyFiles({files / "deleted"});
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Files));
    EXPECT_FALSE(second.clipboard.Look()->WaitForList());
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).problem == CopyProblem::Nothing; }));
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

// With very many files. Otherwise every program that looks would make the other computer go through all of them once more.
TEST_F(SharedClipboardTest, AListThatTakesLongIsNotAskedForTwice)
{
    first.clipboard.readTakes = 3200ms; // Longer than a list is good for.
    first.clipboard.CopyFiles(MakeTwo());
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    const auto look = second.clipboard.Look();
    std::this_thread::sleep_for(3100ms);
    EXPECT_EQ(second.clipboard.Look(), look) << "it is still on its way";
    ASSERT_TRUE(look->WaitForList());
    const auto paste = second.clipboard.Paste();
    EXPECT_EQ(paste, look) << "it has only just come";
    EXPECT_TRUE(paste->WaitForAll());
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

    // A Mac still has to give the files to the user then, so the next offer must leave them there.
    first.clipboard.CopyText("the last one");
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    EXPECT_EQ(fs::file_size(fetch->Tops().at(0)), LargeSize);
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

// The host cannot reach a client, so it always calls it. While one transfer lasts, the client has to hear the next call.
TEST_F(SharedClipboardTest, WhatTheHostCallsForWaitsInLineTooAndTextDoesNot)
{
    const auto one = BeginSlowly(second, host);
    ASSERT_TRUE(one);
    second.clipboard.CopyFiles(MakeTwo());
    ASSERT_TRUE(GetsOffer(host, TwoFiles));
    const auto two = host.clipboard.Paste();
    ASSERT_TRUE(two->WaitForList()) << static_cast<int>(two->Problem());

    second.clipboard.CopyText("text");
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    const auto text = host.clipboard.Paste();
    ASSERT_TRUE(text->WaitForAll()) << static_cast<int>(text->Problem());
    EXPECT_EQ(text->Text(), "text");
    EXPECT_FALSE(one->Ended());
    EXPECT_FALSE(two->Ended());

    network.slow = false;
    ASSERT_TRUE(two->WaitForAll());
    EXPECT_EQ(one->Problem(), CopyProblem::None);
    EXPECT_LT(one->EndedAt(), two->EndedAt());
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

TEST_F(SharedClipboardTest, TheHostShowsHowFastATransferIs)
{
    const auto fetch = BeginSlowly(host, second);
    ASSERT_TRUE(fetch);
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).speed > 0; }));
    EXPECT_GT(second.bridge.Clipboard().Now().state.speed, 0U) << "its own window shows it too";
    EXPECT_EQ(StateOfHost().speed, 0U) << "it only gives";
    EXPECT_EQ(StateOf(0).speed, 0U);
    second.bridge.Clipboard().Cancel();
    EXPECT_TRUE(WaitFor([&] { return StateOf(1) == CopyState{.problem = CopyProblem::Cancelled}; }));
}

// Nobody tells anything then, and the last number would stay.
TEST_F(SharedClipboardTest, TheSpeedGoesAwayWhenNothingComes)
{
    const auto fetch = BeginSlowly(second, host);
    ASSERT_TRUE(fetch);
    ASSERT_TRUE(WaitFor([&] { return StateOfHost().speed > 0; }));
    network.held = true;
    std::this_thread::sleep_for(4s);
    EXPECT_TRUE(WaitFor([&] { return StateOfHost().speed == 0; }));
    EXPECT_EQ(StateOfHost().getting, OneFile) << "the transfer itself still waits";
    EXPECT_FALSE(StateOfHost().broken);
}

// One setting is enough: both clients have only those of the host.
TEST_F(SharedClipboardTest, TheHostSetsTheLimitsForAll)
{
    const auto set = [&](const CopyLimits& limits)
    {
        Settings settings;
        settings.limits = limits;
        host.bridge.Update(settings);
        LetTheHostLook();
    };
    const auto paste = [&](Computer& c)
    {
        const auto fetch = c.clipboard.Paste();
        return !fetch ? CopyProblem::Unreachable : fetch->WaitForAll() ? CopyProblem::None : fetch->Problem();
    };
    set({.files = 1});
    first.clipboard.CopyFiles(MakeTwo());
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    EXPECT_EQ(paste(second), CopyProblem::TooLarge);
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).problem == CopyProblem::TooLarge; }));
    ComeBack();
    ASSERT_TRUE(GetsOffer(host, TwoFiles));
    EXPECT_EQ(paste(host), CopyProblem::TooLarge) << "for the host too";

    // The same copy can be pasted then.
    set({.files = 2});
    std::this_thread::sleep_for(1100ms); // So long a failure is the answer for everybody who asks again.
    EXPECT_EQ(paste(second), CopyProblem::None);
    EXPECT_EQ(paste(host), CopyProblem::None);
}

// Each for itself, so that a mistake on one side is not hidden by the other one.
TEST_F(SharedClipboardTest, BothSidesCheckTheLimits)
{
    for (Computer* const strict : {&first, &second})
    {
        first.bridge.Clipboard().Handle(LimitsMessage({}));
        second.bridge.Clipboard().Handle(LimitsMessage({}));
        strict->bridge.Clipboard().Handle(LimitsMessage({.files = 1}));
        // A new copy every time: what was given once may be given again.
        first.clipboard.CopyFiles(MakeTwo());
        GoToSecond();
        LetTheHostLook();
        ASSERT_TRUE(GetsOffer(second, TwoFiles));
        const auto fetch = second.clipboard.Paste();
        EXPECT_FALSE(fetch->WaitForAll());
        EXPECT_EQ(fetch->Problem(), CopyProblem::TooLarge) << (strict == &first ? "the one that gives" : "the one that gets");
    }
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

// On Linux a list of very many files may be too long, or its program does not give all of it.
TEST_F(SharedClipboardTest, TheHostHearsWhyNothingCouldBeRead)
{
    first.clipboard.Lose();
    first.clipboard.problem = CopyProblem::TooLarge;
    first.clipboard.CopyFiles(MakeTwo());
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    EXPECT_FALSE(second.clipboard.Look()->WaitForList());
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).problem == CopyProblem::TooLarge; }));

    first.clipboard.problem = CopyProblem::Gone;
    first.clipboard.CopyText("half of it");
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    EXPECT_FALSE(second.clipboard.Paste()->WaitForAll());
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).problem == CopyProblem::Gone; }));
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

// After a failure a program hears the same once more for a moment. But this is none.
TEST_F(SharedClipboardTest, ATransferThatStoppedForNowGoesOnAtOnce)
{
    WriteAll(files / "small", "small");
    network.slow = true;
    host.clipboard.CopyFiles({files / "small", MakeLarge("large")});
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    const auto fetch = second.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitFor(1, 1));
    fetch->StopForNow();
    network.slow = false;
    const auto next = second.clipboard.Look();
    ASSERT_NE(next, fetch);
    ASSERT_TRUE(next->WaitForAll());
    ASSERT_THAT(next->Tops(), SizeIs(2));
    EXPECT_EQ(fs::hard_link_count(next->Tops()[0]), 2U) << "it is the file that had come before";
    EXPECT_EQ(fs::file_size(next->Tops()[1]), LargeSize);
    EXPECT_TRUE(WaitFor([&] { return StateOf(1).getting == Nothing; }));
    EXPECT_EQ(CopyText(StateOf(1)), L"") << "nothing was wrong";
}

// The files that have come.

TEST_F(SharedClipboardTest, FilesGoWhenNobodyHasReadThemForAWhile)
{
    SharedClipboard& clipboard = second.bridge.Clipboard();
    host.clipboard.CopyFiles(MakeTwo());
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    const auto fetch = second.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(clipboard.SizeOfFiles(), 2U);
    const fs::path a = fetch->Tops().at(0);
    {
        // A program takes its time.
        const Fetch::Hold hold(fetch);
        clipboard.SetFileRules(200ms, 0);
        std::this_thread::sleep_for(600ms);
        EXPECT_EQ(ReadAll(a), "a");
        // And this system does not tell when a program is done.
        second.clipboard.mayStillRead = 1h;
    }
    std::this_thread::sleep_for(600ms);
    EXPECT_EQ(ReadAll(a), "a");
    second.clipboard.mayStillRead = 0s;
    EXPECT_TRUE(WaitFor([&] { return clipboard.SizeOfFiles() == 0 && !fs::exists(a); }));

    // They can still be pasted, and come once more.
    EXPECT_EQ(second.clipboard.Offered(), TwoFiles);
    clipboard.SetFileRules(0ms, 0);
    const auto again = second.clipboard.Paste();
    ASSERT_TRUE(again->WaitForAll());
    EXPECT_EQ(ReadAll(again->Tops().at(0)), "a");
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(clipboard.SizeOfFiles(), 2U) << "only at the next copy";
}

TEST_F(SharedClipboardTest, CleanDeletesAllThatNobodyUses)
{
    SharedClipboard& clipboard = second.bridge.Clipboard();
    first.clipboard.CopyFiles(MakeTwo());
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    // The system may have an older one for longer.
    const auto old = second.clipboard.Paste();
    ASSERT_TRUE(old->WaitForAll());
    first.clipboard.CopyText("between");
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    const auto coming = BeginSlowly(host, second);
    ASSERT_TRUE(coming);
    EXPECT_GT(clipboard.SizeOfFiles(), 2U);
    clipboard.CleanFiles();
    EXPECT_TRUE(old->IsDropped());
    EXPECT_TRUE(WaitFor([&] { return !fs::exists(old->PathOf(0)); }));
    EXPECT_GT(clipboard.SizeOfFiles(), 0U) << "it still comes";
    network.slow = false;
    ASSERT_TRUE(coming->WaitForAll());
    EXPECT_EQ(clipboard.SizeOfFiles(), LargeSize);
    clipboard.CleanFiles();
    EXPECT_EQ(clipboard.SizeOfFiles(), 0U);
    EXPECT_TRUE(WaitFor([&] { return !fs::exists(coming->PathOf(0)); }));
    EXPECT_EQ(second.clipboard.Offered(), OneFile);
}

// The other computer has gone, and what was here was the last of it.
TEST_F(SharedClipboardTest, WhatIsNowhereAnyMoreCannotBePasted)
{
    first.clipboard.CopyFiles(MakeTwo());
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    ASSERT_TRUE(second.clipboard.Paste()->WaitForAll());
    first.bridge.Stop();
    ASSERT_TRUE(WaitFor([&] { return !host.bridge.Host().Clients().at(0).connected; }));
    for (int i = 0; i < 3; ++i) LetTheHostLook();
    EXPECT_EQ(second.clipboard.Offered(), TwoFiles) << "it is here";
    second.bridge.Clipboard().CleanFiles();
    EXPECT_EQ(second.clipboard.Offered(), Nothing);
}

TEST_F(SharedClipboardTest, LargeFilesLeaveRoomOnTheDisk)
{
    constexpr uintmax_t Size = 65 << 20;
    WriteAll(files / "a", "a");
    WriteAll(files / "large", "begin");
    fs::resize_file(files / "large", Size);
    // More than any disk has.
    second.bridge.Clipboard().SetFileRules(0ms, UINT64_MAX);
    GoToSecond();
    host.clipboard.CopyFiles({files / "large"});
    ASSERT_TRUE(GetsOffer(second, OneFile));
    const auto large = second.clipboard.Paste();
    EXPECT_FALSE(large->WaitForAll());
    EXPECT_EQ(large->Problem(), CopyProblem::NoSpace);
    host.clipboard.CopyFiles({files / "a", files / "a"});
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    EXPECT_TRUE(second.clipboard.Paste()->WaitForAll()) << "a small one makes no difference";
}

// InputHop has crashed, and since then nobody has started the connection.
TEST(LeftFilesTest, WhatAnEarlierInputHopHasLeftCanBeCleaned)
{
    FakeClipboard system;
    SharedClipboard clipboard(system, [] {}, 1, 1, ThisComputer);
    EXPECT_EQ(clipboard.SizeOfFiles(), 0U);
    fs::create_directories(system.Folder() / "old" / "1");
    WriteAll(system.Folder() / "old" / "1" / "0", "12345");
    EXPECT_EQ(clipboard.SizeOfFiles(), 5U);
    clipboard.CleanFiles();
    EXPECT_EQ(clipboard.SizeOfFiles(), 0U);
    EXPECT_TRUE(WaitFor([&] { return fs::is_empty(system.Folder()); }));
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

// Faster than the host looks.
TEST_F(SharedClipboardTest, TurningItOffAndOnAtOnceOnTheHostTakesTheCopyAway)
{
    host.clipboard.CopyText("text");
    GoToFirst();
    ASSERT_TRUE(GetsOffer(first, CopyKind::Text));
    Share(host, false);
    Share(host, true);
    EXPECT_TRUE(LosesOffer(first));
    EXPECT_TRUE(WaitFor([&] { return StateOfHost().copied == Nothing; }));
    LetTheHostLook(); // Once more: for one look it was off.
    host.clipboard.CopyText("new");
    EXPECT_TRUE(GetsOffer(first, CopyKind::Text));
}

TEST_F(SharedClipboardTest, AfterTurningItOffAndOnAtOnceTheHostGetsTheOfferAgain)
{
    first.clipboard.CopyText("text");
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    Share(host, false);
    Share(host, true);
    EXPECT_TRUE(GetsOffer(host, CopyKind::Text));
    ASSERT_TRUE(host.clipboard.Paste()->WaitForAll());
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
    LetTheHostLook(); // Otherwise it would end the next paste.
    Share(second, true);
    first.clipboard.CopyText("text");
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    const auto text = second.clipboard.Paste();
    EXPECT_TRUE(text->WaitForAll()) << static_cast<int>(text->Problem());
}

// Somebody connects for a paste here, and the connection breaks so soon that nobody had noticed it. Later it comes back.
TEST_F(SharedClipboardTest, AConnectionThatBreaksAtOnceCountsToo)
{
    Stranger stranger(port, master, 3);
    ASSERT_TRUE(WaitFor([&] { return host.bridge.Host().Clients().size() == 3; }));
    LetTheHostLook();
    const Given given = GivenCopy::Files({MakeLarge("large")});
    stranger.Copy(OneFile, 1);
    ASSERT_TRUE(GetsOffer(host, CopyKind::Files));
    const uint64_t ticket = stranger.TicketFor(1);
    ASSERT_TRUE(ticket);
    uint64_t first = 0;
    const auto give = [&](bool breaks)
    {
        const std::atomic<bool> stop{false};
        Session session{.socket = Connect(ThisComputer, port, 2000, stop), .tx = {}, .rx = {}};
        PrepareForInput(session.socket, 20'000);
        Purpose purpose = Purpose::Clipboard;
        EXPECT_FALSE(Greet(session, master, false, purpose));
        EXPECT_TRUE(SendAsk(session, {.ticket = ticket, .role = breaks ? AskRole::Has : AskRole::Again, .first = first}));
        if (breaks) first = session.number;
        const GiveEnd end = Give(session, given,
                                 [&]
                                 {
                                     if (breaks) Shutdown(session.socket);
                                 });
        Close(session.socket);
        return end;
    };
    const auto fetch = host.clipboard.Paste();
    ASSERT_TRUE(WaitFor([&] { return stranger.Calls().size() == 1; }));
    EXPECT_EQ(give(true), GiveEnd::Broken);
    // Longer than somebody is waited for who has never connected.
    std::this_thread::sleep_for(5500ms);
    EXPECT_TRUE(fetch->BrokenSince());
    EXPECT_EQ(give(false), GiveEnd::Done);
    EXPECT_TRUE(fetch->WaitForAll());
}

// The computer with the copy could tell only later where it takes connections, and then something newer was copied.
TEST_F(SharedClipboardTest, ATransferKnowsWhereItsComputerIsAlsoAfterANewerCopy)
{
    const uint16_t place = LoopbackPort();
    const Socket listener = Listen(place, ThisComputer);
    Stranger stranger(port, master, 3);
    ASSERT_TRUE(WaitFor([&] { return host.bridge.Host().Clients().size() == 3; }));
    LetTheHostLook();
    const Given given = GivenCopy::Files({MakeLarge("large")});
    stranger.Copy(OneFile, 1);
    ASSERT_TRUE(WaitFor([&] { return stranger.TicketFor(1) != 0; }));
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Files));
    stranger.TellPort(place);
    for (int i = 0; i < 3; ++i) LetTheHostLook();
    const auto serve = [&](bool breaks)
    {
        Ip4 peer = 0;
        Session session{.socket = AcceptLocal(listener, peer), .tx = {}, .rx = {}};
        PrepareForInput(session.socket, 20'000);
        Purpose purpose = Purpose::Input;
        EXPECT_FALSE(Greet(session, master, true, purpose));
        struct Ask ask;
        EXPECT_TRUE(ReceiveAsk(session, ask));
        Give(session, given,
             [&]
             {
                 if (!breaks) return;
                 second.clipboard.CopyText("newer");
                 Shutdown(session.socket);
             });
        Close(session.socket);
    };
    const auto fetch = second.clipboard.Paste();
    ASSERT_TRUE(WaitReadable(listener, 3000));
    serve(true);
    const bool comesBack = WaitReadable(listener, 4000);
    EXPECT_TRUE(comesBack);
    if (comesBack) serve(false);
    EXPECT_TRUE(WaitFor([&] { return fetch->Ended(); }));
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    Close(listener);
}

// Two pastes, and there is room for only one of them.
TEST_F(SharedClipboardTest, WhatIsOnItsWayNeedsRoomToo)
{
    const auto fetch = BeginSlowly(host, second);
    ASSERT_TRUE(fetch);
    EXPECT_EQ(second.clipboard.othersNeed, 0U);
    host.clipboard.CopyFiles(MakeTwo());
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    const auto next = second.clipboard.Look();
    ASSERT_TRUE(next->WaitForList());
    EXPECT_GT(second.clipboard.othersNeed, 0U);
    EXPECT_LT(second.clipboard.othersNeed, 2 * LargeSize) << "twice, without what is there";
    fetch->Cancel();
}

// The host tells both computers at the same time, and the other one may be faster.
TEST_F(SharedClipboardTest, WhoeverComesBeforeTheAnswerOfTheHostWaitsForIt)
{
    FakeClipboard clipboard;
    const uint16_t own = LoopbackPort();
    std::atomic<int32_t> number{0};
    SharedClipboard shared(clipboard, [] {}, port, own, ThisComputer);
    shared.Start(master, false,
                 [&](const Msg& msg)
                 {
                     if (msg.type == MsgType::Copied) number = msg.y;
                 });
    shared.Connected(ThisComputer);
    ASSERT_TRUE(WaitFor([&] { return IsOpen(own); }));

    constexpr uint64_t Ticket = 5;
    clipboard.CopyText("new");
    auto asked = std::async(std::launch::async, [&] { return Ask(own, Ticket); });
    EXPECT_EQ(asked.wait_for(200ms), std::future_status::timeout);
    shared.Handle(TicketMessage(MsgType::Ticket, Ticket));
    Msg grant;
    grant.type = MsgType::Grant;
    grant.x = number;
    shared.Handle(grant);
    EXPECT_EQ(asked.get(), "new");

    const auto start = Clock::now();
    EXPECT_EQ(Ask(own, Ticket + 1), "gone");
    EXPECT_LT(Clock::now() - start, 500ms) << "the host has answered, so nothing else will come";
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
                                struct Ask ask;
                                EXPECT_FALSE(Greet(session, master, true, purpose));
                                EXPECT_TRUE(ReceiveAsk(session, ask));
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

TEST_F(SharedClipboardTest, TurningItOffDoesNotWaitUntilOldFilesAreDeleted)
{
    fs::create_directories(files / "many");
    for (int i = 0; i < 10'000; ++i) std::ofstream(files / "many" / std::to_string(i));
    first.clipboard.CopyFiles({files / "many"});
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, CopyKind::Files));
    ASSERT_TRUE(second.clipboard.Paste()->WaitForAll());
    first.clipboard.CopyText("new");
    ASSERT_TRUE(GetsOffer(second, CopyKind::Text));
    Share(second, false);
    EXPECT_TRUE(HasFiles(second)) << "it has waited";
    EXPECT_TRUE(WaitFor(
        [&]
        {
            std::error_code error;
            for (const auto& left : fs::directory_iterator(second.clipboard.Folder(), error))
                if (!fs::is_empty(left, error)) return false;
            return true;
        }));
}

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
        EXPECT_TRUE(SendAsk(session, {.ticket = ticket, .role = AskRole::Has}));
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

// A large file is on its way between the host and second, and the network breaks.
class BrokenNetworkTest : public SharedClipboardTest
{
protected:
    // Until second has noticed that its host is gone, and a bit longer.
    void Break(const std::shared_ptr<Fetch>& fetch)
    {
        ASSERT_TRUE(fetch);
        ASSERT_FALSE(fetch->Ended());
        network.down = true;
        network.slow = false;
        ASSERT_TRUE(WaitFor([&] { return fetch->BrokenSince().has_value(); }));
        EXPECT_FALSE(fetch->Ended());
    }
    // It is connected again, and the cursor can go there.
    void WaitForSecond()
    {
        ASSERT_TRUE(WaitFor([&] { return host.bridge.Host().Clients().at(1).connected; }));
        for (int i = 0; i < 3; ++i)
        {
            LetTheHostLook();
            host.capture.RunTasks();
        }
    }
    void ExpectTheRest(const std::shared_ptr<Fetch>& fetch)
    {
        const uint64_t before = network.passed;
        const uint64_t had = fetch->State().percent * LargeSize / 100;
        network.down = false;
        ASSERT_TRUE(fetch->WaitForAll()) << static_cast<int>(fetch->Problem());
        EXPECT_EQ(fetch->Problem(), CopyProblem::None);
        EXPECT_EQ(fs::file_size(fetch->Tops().at(0)), LargeSize);
        EXPECT_TRUE(ReadAll(fetch->Tops().at(0)) == ReadAll(files / "large"));
        EXPECT_GT(had, 0U);
        EXPECT_LT(network.passed - before, LargeSize - had + (1 << 20)) << "only the rest";
    }
};

TEST_F(BrokenNetworkTest, AClientGetsTheRestFromTheHost)
{
    const auto fetch = BeginSlowly(host, second);
    Break(fetch);
    ExpectTheRest(fetch);
    EXPECT_TRUE(WaitFor([&] { return StateOfHost().giving == Nothing; }));
}

// The client has to come back, because the host cannot reach it.
TEST_F(BrokenNetworkTest, TheHostGetsTheRestFromAClient)
{
    const auto fetch = BeginSlowly(second, host);
    Break(fetch);
    EXPECT_TRUE(WaitFor([&] { return StateOfHost().broken; }));
    ExpectTheRest(fetch);
    EXPECT_TRUE(WaitFor([&] { return StateOfHost() == CopyState{}; }));
}

// Without the host the client forgets what was copied there, and the user may have copied something else.
TEST_F(BrokenNetworkTest, TheRestAlsoComesIfThereIsANewerCopy)
{
    const auto fetch = BeginSlowly(second, host);
    Break(fetch);
    second.clipboard.CopyText("newer");
    ExpectTheRest(fetch);
}

// On a Mac the user can put what has come back into the clipboard, and then it is a copy of that Mac.
TEST_F(SharedClipboardTest, ReceivedFilesStayWhileTheyAreGiven)
{
    WriteAll(files / "small", "small");
    first.clipboard.CopyFiles({MakeLarge("large"), files / "small"});
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    const auto received = second.clipboard.Paste();
    ASSERT_TRUE(received->WaitForAll());

    network.slow = true;
    // Only one of them, so that the host can tell this copy from the first one.
    second.clipboard.CopyFiles({received->Tops().front()});
    ComeBack();
    ASSERT_TRUE(GetsOffer(host, OneFile));
    const auto fetch = host.clipboard.Paste();
    ASSERT_TRUE(WaitFor([&] { return fetch->State().percent > 0; }));
    second.bridge.Clipboard().CleanFiles();
    EXPECT_FALSE(received->IsDropped());
    network.slow = false;
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    const auto clean = [&]
    {
        second.bridge.Clipboard().CleanFiles();
        return received->IsDropped();
    };
    EXPECT_TRUE(WaitFor(clean)) << "nobody needs them any more";
}

TEST_F(BrokenNetworkTest, ALowerLimitDoesNotEndWhatHasBegun)
{
    network.slow = true;
    WriteAll(files / "small", "small");
    host.clipboard.CopyFiles({files / "small", MakeLarge("large")});
    GoToSecond();
    ASSERT_TRUE(GetsOffer(second, TwoFiles));
    const auto fetch = second.clipboard.Paste();
    ASSERT_TRUE(WaitFor([&] { return fetch->State().percent > 0; }));
    Break(fetch);
    Settings settings;
    settings.limits.files = 1;
    host.bridge.Update(settings);
    LetTheHostLook();
    network.down = false;
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
}

// The Wi-Fi is there again, but not good yet: whenever the host says what it still wants, the connection is gone.
TEST_F(BrokenNetworkTest, ItCanBreakAgainBeforeTheRestIsWanted)
{
    const auto fetch = BeginSlowly(second, host);
    Break(fetch);
    // The first one is for the input. Without it the client does not know where its host is. The next one may come right after
    // it, so the network has to know before that which one breaks.
    constexpr size_t Greeting = 20 + sizeof(Msg) + CipherStream::TagSize;
    network.spareNext = true;
    network.most = Greeting;
    const int before = network.connections;
    network.down = false;
    ASSERT_TRUE(WaitFor([&] { return network.connections > before + 1; }));
    std::this_thread::sleep_for(100ms);
    EXPECT_FALSE(fetch->Ended());
    network.most = UINT64_MAX;
    EXPECT_TRUE(WaitFor([&] { return fetch->Ended(); }));
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    EXPECT_TRUE(ReadAll(fetch->Tops().at(0)) == ReadAll(files / "large"));
}

// Only this side has noticed it.
TEST_F(BrokenNetworkTest, WhoeverComesBackTakesThePlaceOfItsOldConnection)
{
    const auto fetch = BeginSlowly(second, host);
    ASSERT_TRUE(fetch);
    network.slow = false;
    network.half = true;
    ASSERT_TRUE(WaitFor([&] { return !network.half; }));
    const auto start = Clock::now();
    EXPECT_TRUE(fetch->WaitForAll());
    EXPECT_LT(Clock::now() - start, 15s) << "the old one would be silent for longer";
    EXPECT_EQ(fetch->Problem(), CopyProblem::None);
}

TEST_F(BrokenNetworkTest, CancelMeanwhileLeavesNothing)
{
    const auto fetch = BeginSlowly(second, host);
    Break(fetch);
    // As soon as it is shown.
    ASSERT_TRUE(WaitFor([&] { return host.bridge.Clipboard().Now().state.broken; }));
    host.bridge.Clipboard().Cancel();
    EXPECT_TRUE(WaitFor([&] { return fetch->Ended(); }));
    EXPECT_EQ(fetch->Problem(), CopyProblem::Cancelled);
    EXPECT_TRUE(WaitFor([&] { return !HasFiles(host); }));
    network.down = false;
    // And the client does not come back for ever: the next paste works as always.
    ASSERT_NO_FATAL_FAILURE(WaitForSecond());
    second.clipboard.CopyText("next");
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    EXPECT_TRUE(host.clipboard.Paste()->WaitForAll());
}

TEST_F(BrokenNetworkTest, APausedComputerDoesNotComeBack)
{
    const auto fetch = BeginSlowly(second, host);
    Break(fetch);
    Share(second, false);
    Share(second, true);
    network.down = false;
    ASSERT_TRUE(WaitFor([&] { return host.bridge.Host().Clients().at(1).connected; }));
    std::this_thread::sleep_for(1500ms);
    EXPECT_FALSE(fetch->Ended());
    EXPECT_TRUE(fetch->BrokenSince()) << "it has forgotten what it gave";
    StopQuickly(host);
    EXPECT_TRUE(fetch->Ended());
}

// The host goes through its files once more, and in this moment somebody copies something else there.
TEST_F(BrokenNetworkTest, ANewerCopyWhileItLooksAgainDoesNotEndIt)
{
    const auto fetch = BeginSlowly(host, second);
    Break(fetch);
    host.clipboard.readTakes = 300ms;
    const int before = host.clipboard.reads;
    network.down = false;
    ASSERT_TRUE(WaitFor([&] { return host.clipboard.reads > before; }));
    host.clipboard.CopyText("newer");
    ExpectTheRest(fetch);
}

// The Wi-Fi is away for a moment, and the user does not know that.
TEST_F(BrokenNetworkTest, WhatIsCopiedWithoutTheHostIsToldLater)
{
    second.clipboard.CopyText("before");
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    network.down = true;
    ASSERT_TRUE(LosesOffer(host));
    second.clipboard.CopyText("meanwhile");
    network.down = false;
    ASSERT_TRUE(GetsOffer(host, CopyKind::Text));
    const auto fetch = host.clipboard.Paste();
    ASSERT_TRUE(fetch->WaitForAll());
    EXPECT_EQ(fetch->Text(), "meanwhile");

    // But only once: what somebody has copied since then is newer.
    network.down = true;
    ASSERT_TRUE(WaitFor([&] { return !host.bridge.Host().Clients().at(1).connected; }));
    host.clipboard.CopyText("newer");
    network.down = false;
    ASSERT_NO_FATAL_FAILURE(WaitForSecond());
    std::this_thread::sleep_for(300ms);
    EXPECT_EQ(StateOfHost().copied, OneText);
    EXPECT_EQ(host.clipboard.Offered(), Nothing);
}

TEST_F(BrokenNetworkTest, AComputerThatIsOffSaysSo)
{
    Share(host, false);
    const auto start = Clock::now();
    EXPECT_EQ(Ask(port, 5), "gone");
    EXPECT_LT(Clock::now() - start, 1s);
}

TEST_F(BrokenNetworkTest, StopDoesNotWaitForTheNetwork)
{
    const auto fetch = BeginSlowly(second, host);
    Break(fetch);
    StopQuickly(second);
    StopQuickly(host);
    EXPECT_TRUE(fetch->Ended());
}

// A program reads the files while they come, because there is no room for them.
class NoRoomTest : public BrokenNetworkTest
{
protected:
    void SetUp() override
    {
        ASSERT_NO_FATAL_FAILURE(BrokenNetworkTest::SetUp());
        for (Computer* c : {&host, &second}) c->clipboard.keeps = false;
    }
    static std::string Read(const std::shared_ptr<Fetch>& fetch, size_t entry)
    {
        std::string out(fetch->Entries().at(entry).size, '\0');
        Fetch::Reader reader(fetch, entry);
        for (size_t at = 0; at < out.size();)
        {
            const size_t size = std::min<size_t>(out.size() - at, 100'000);
            if (!reader.Read(at, &out[at], size)) return "failed";
            at += size;
        }
        return out;
    }
    static uintmax_t OnTheDisk(const Computer& c)
    {
        uintmax_t size = 0;
        std::error_code error;
        // Something in it may be going away in this moment.
        for (fs::recursive_directory_iterator it(c.clipboard.Folder(), error), end; !error && it != end; it.increment(error))
            if (std::error_code gone; it->is_regular_file(gone)) size += it->file_size(gone);
        return size;
    }
};

TEST_F(NoRoomTest, FilesComeWithoutTheDiskAndMoreThanOnce)
{
    std::vector<fs::path> copied = MakeTwo();
    copied.push_back(MakeLarge("large"));
    second.clipboard.CopyFiles(copied);
    ASSERT_TRUE(GetsOffer(host, CopyKind::Files));
    for (int i = 0; i < 2; ++i)
    {
        const auto fetch = host.clipboard.Look();
        ASSERT_TRUE(fetch->WaitForList());
        EXPECT_EQ(Read(fetch, 0), "a");
        EXPECT_TRUE(WaitFor([&] { return StateOfHost().getting.kind == CopyKind::Files; })) << "the window shows it";
        EXPECT_EQ(Read(fetch, 1), "b");
        EXPECT_TRUE(Read(fetch, 2) == ReadAll(files / "large"));
        EXPECT_EQ(OnTheDisk(host), 0U);
        EXPECT_TRUE(WaitFor([&] { return fetch->Ended(); }));
        EXPECT_EQ(fetch->Problem(), CopyProblem::None);
    }
    EXPECT_TRUE(WaitFor([&] { return StateOfHost() == CopyState{}; }));
}

// Two windows paste the same files. When one of them has read everything, the other one may be between two files.
TEST_F(NoRoomTest, WhatIsJustEndingIsNotGivenToTheNextOne)
{
    network.slow = false;
    WriteAll(files / "a", "content");
    second.clipboard.CopyFiles({files / "a"});
    ASSERT_TRUE(GetsOffer(host, OneFile));
    for (int i = 0; i < 30; ++i)
    {
        const auto fetch = host.clipboard.Look();
        ASSERT_TRUE(fetch->WaitForList());
        ASSERT_EQ(Read(fetch, 0), "content");
        while (!fetch->IsOver()) std::this_thread::yield();
        const auto next = host.clipboard.Look();
        ASSERT_TRUE(next->WaitForList());
        ASSERT_EQ(Read(next, 0), "content") << i;
        // Whoever begins in the moment of its end knows it from Reader::IsLate. This is not about that.
        while (!next->IsOver()) std::this_thread::yield();
    }
}

TEST_F(NoRoomTest, ItGoesOnAfterABrokenNetwork)
{
    for (const auto& [from, to] : {std::pair{&second, &host}, std::pair{&host, &second}})
    {
        network.slow = true;
        from->clipboard.CopyFiles({MakeLarge("large")});
        if (to == &second) GoToSecond();
        ASSERT_TRUE(GetsOffer(*to, CopyKind::Files));
        const auto fetch = to->clipboard.Look();
        auto reads = std::async(std::launch::async, [&, fetch] { return fetch->WaitForList() ? Read(fetch, 0) : "no list"; });
        ASSERT_TRUE(WaitFor([&, fetch] { return fetch->State().percent > 0; }));
        Break(fetch);
        std::this_thread::sleep_for(300ms);
        network.down = false;
        EXPECT_TRUE(reads.get() == ReadAll(files / "large"));
        EXPECT_EQ(OnTheDisk(*to), 0U);
        ASSERT_NO_FATAL_FAILURE(WaitForSecond());
    }
}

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
