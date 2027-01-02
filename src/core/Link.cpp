#include "Link.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>
#include <utility>

#include "Settings.h"
#include "System.h"
#include "Version.h"

namespace
{
constexpr size_t FrameSize = sizeof(Msg) + CipherStream::TagSize;
constexpr char Magic[3] = {'M', 'B', 'R'};
// Raise it when an older InputHop cannot work with this one. See docs/ADR/001_ProtocolVersion.md.
constexpr char ProtocolVersion = '4';
static_assert(INPUTHOP_VERSION[0] == ProtocolVersion && INPUTHOP_VERSION[1] == '.', "the first number of the app version");
constexpr uint32_t DeadPeerTimeoutMs = 3500;
constexpr std::chrono::milliseconds PingInterval{100};
// Usually one or two come at a time. More only after a delay in the network.
constexpr size_t MaxFramesAtOnce = 64;

// A person notices when these wait, and they are few. Movements and the wheel come in floods.
bool IsUrgent(MsgType type)
{
    return type == MsgType::Button || type == MsgType::Key || type == MsgType::Enter || type == MsgType::Leave;
}

// After a delay in the network many movements come at once. One step to the end is enough then. But not while a button is held:
// whoever draws needs the whole way.
class LateMoves
{
public:
    explicit LateMoves(const std::function<void(const Msg&)>& onMessage) : m_onMessage(onMessage) {}

    void Take(const Msg& msg)
    {
        if (msg.type == MsgType::Move && !m_heldButtons)
        {
            m_move.type = MsgType::Move;
            m_move.x += msg.x;
            m_move.y += msg.y;
            return;
        }
        Finish();
        if (msg.type == MsgType::Button && msg.a < ButtonCount)
        {
            const unsigned bit = 1u << msg.a;
            m_heldButtons = msg.b ? m_heldButtons | bit : m_heldButtons & ~bit;
        }
        // The client has released everything then, and no message says so. After an Enter too: it may have left by itself before.
        if (msg.type == MsgType::Leave || msg.type == MsgType::Enter) m_heldButtons = 0;
        m_onMessage(msg);
    }

    // Nothing more has come for now.
    void Finish()
    {
        if (m_move.type == MsgType::Move) m_onMessage(std::exchange(m_move, {}));
    }

private:
    const std::function<void(const Msg&)>& m_onMessage;
    Msg m_move; // A Ping while there is none.
    unsigned m_heldButtons = 0;
};

// Wraps around every 71 minutes, so it is only good for differences.
uint32_t NowUs()
{
    using namespace std::chrono;
    return static_cast<uint32_t>(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
}

// Not encrypted. Its layout must never change: this is how any two versions recognize each other.
struct Greeting
{
    char magic[3];
    char version;
    uint8_t nonce[16];
};
static_assert(sizeof(Greeting) == 20, "wire format");

// Sent by the client right after its Hello.
struct Introduction
{
    uint8_t id[sizeof(ClientId)];
    char name[MaxNameSize]; // UTF-8, the rest is zero.
};
static_assert(sizeof(Introduction) == 80, "wire format");
constexpr size_t IntroductionFrameSize = sizeof(Introduction) + CipherStream::TagSize;

Key256 SessionKey(const Key256& master, const char* label, const Greeting& host, const Greeting& guest)
{
    std::string text(label);
    text.append(reinterpret_cast<const char*>(host.nonce), sizeof(host.nonce));
    text.append(reinterpret_cast<const char*>(guest.nonce), sizeof(guest.nonce));
    return DeriveKey(master, text);
}
}

bool Link::Handshake(const Key256& master, bool isHost, ClientInfo& client, CipherStream& tx, CipherStream& rx,
                     LinkResult& failure)
{
    failure = LinkResult::HandshakeFailed;
    Greeting mine{}, theirs{};
    std::memcpy(mine.magic, Magic, sizeof(Magic));
    mine.version = ProtocolVersion;
    if (!RandomBytes(mine.nonce, sizeof(mine.nonce))) return false;
    if (!SendAll(m_socket, &mine, sizeof(mine)) || !ReceiveAll(m_socket, &theirs, sizeof(theirs))) return false;
    if (std::memcmp(theirs.magic, Magic, sizeof(Magic)) != 0) return false;
    if (theirs.version != ProtocolVersion)
    {
        failure = LinkResult::WrongVersion;
        return false;
    }

    const Greeting& host = isHost ? mine : theirs;
    const Greeting& guest = isHost ? theirs : mine;
    const Key256 hostToGuest = SessionKey(master, "host->guest", host, guest);
    const Key256 guestToHost = SessionKey(master, "guest->host", host, guest);
    tx.Init(isHost ? hostToGuest : guestToHost);
    rx.Init(isHost ? guestToHost : hostToGuest);

    // Both sides prove that they know the code: a Hello made with another code does not decrypt.
    Msg hello;
    hello.type = MsgType::Hello;
    uint8_t frame[FrameSize];
    if (!SendMessages(tx, {hello}) || !ReceiveAll(m_socket, frame, sizeof(frame))) return false;

    Msg reply;
    if (!rx.Open(frame, sizeof(Msg), reinterpret_cast<uint8_t*>(&reply)) || reply.type != MsgType::Hello)
    {
        failure = LinkResult::WrongCode;
        return false;
    }

    Introduction introduction{};
    uint8_t introductionFrame[IntroductionFrameSize];
    if (!isHost)
    {
        const std::string name = CleanName(client.name);
        std::ranges::copy(client.id, introduction.id);
        std::ranges::copy(name, introduction.name);
        tx.Seal(reinterpret_cast<const uint8_t*>(&introduction), sizeof(introduction), introductionFrame);
        return SendAll(m_socket, introductionFrame, sizeof(introductionFrame));
    }
    if (!ReceiveAll(m_socket, introductionFrame, sizeof(introductionFrame))
        || !rx.Open(introductionFrame, sizeof(introduction), reinterpret_cast<uint8_t*>(&introduction)))
        return false;
    std::ranges::copy(introduction.id, client.id.begin());
    client.name = CleanName({introduction.name, std::ranges::find(introduction.name, '\0')});
    return true;
}

LinkResult Link::Run(Socket socket, const Key256& master, bool isHost, ClientInfo& client, const std::function<void()>& onReady,
                     const std::function<void(const Msg&)>& onMessage)
{
    PrepareForInput(socket, DeadPeerTimeoutMs);
    {
        std::scoped_lock lock(m_socketMutex);
        m_socket = socket;
    }

    LinkResult result = LinkResult::HandshakeFailed;
    CipherStream tx, rx;
    if (Handshake(master, isHost, client, tx, rx, result))
    {
        {
            std::scoped_lock lock(m_queueMutex);
            m_queue.clear();
            m_urgent = false;
            m_open = true;
        }
        TakePing();
        std::thread sender([&] { SendLoop(tx); });
        // Only now: whoever does not know the code gets no priority. On its own thread, because Windows may have to start a service
        // for it, and the input must not wait for that.
        std::thread priority([socket] { Prioritize(socket); });
        onReady();
        ReceiveLoop(rx, onMessage);

        {
            std::scoped_lock lock(m_queueMutex);
            m_open = false;
        }
        m_queueSignal.notify_all();
        Shutdown(socket);
        sender.join();
        priority.join();
        result = LinkResult::Disconnected;
    }

    {
        std::scoped_lock lock(m_socketMutex);
        m_socket = NoSocket;
    }
    Close(socket);
    return result;
}

// Until the link breaks or something forged comes.
void Link::ReceiveLoop(CipherStream& rx, const std::function<void(const Msg&)>& onMessage)
{
    LateMoves moves(onMessage);
    std::array<uint8_t, MaxFramesAtOnce * FrameSize> buffer;
    size_t size = 0;
    for (;;)
    {
        const size_t more = ReceiveSome(m_socket, buffer.data() + size, buffer.size() - size);
        if (!more) return;
        size += more;

        size_t used = 0;
        for (; size - used >= FrameSize; used += FrameSize)
        {
            Msg msg;
            if (!rx.Open(&buffer[used], sizeof(Msg), reinterpret_cast<uint8_t*>(&msg))) return moves.Finish();
            if (msg.type == MsgType::Ping)
            {
                // Time of receipt; SendLoop replaces it with the waiting time.
                msg.type = MsgType::Pong;
                msg.y = static_cast<int32_t>(NowUs());
                Post(msg);
            }
            else if (msg.type == MsgType::Pong)
            {
                RecordPing(NowUs() - static_cast<uint32_t>(msg.x) - static_cast<uint32_t>(msg.y));
            }
            else
            {
                moves.Take(msg);
            }
        }
        moves.Finish();
        // The beginning of the next frame, if only a part of it has come.
        std::copy(buffer.begin() + used, buffer.begin() + size, buffer.begin());
        size -= used;
    }
}

void Link::Interrupt()
{
    std::scoped_lock lock(m_socketMutex);
    if (m_socket != NoSocket) Shutdown(m_socket);
}

void Link::Post(const Msg& msg)
{
    const bool urgent = IsUrgent(msg.type);
    bool wake = urgent;
    {
        std::scoped_lock lock(m_queueMutex);
        if (!m_open) return;
        // Otherwise SendLoop knows already that there is something. A fast mouse must not wake it for every movement.
        wake |= m_queue.empty();
        m_urgent |= urgent;
        if (msg.type == MsgType::Move && !m_queue.empty() && m_queue.back().type == MsgType::Move)
        {
            m_queue.back().x += msg.x;
            m_queue.back().y += msg.y;
        }
        else
        {
            m_queue.push_back(msg);
        }
    }
    if (wake) m_queueSignal.notify_one();
}

void Link::RecordPing(uint32_t rttUs)
{
    std::scoped_lock lock(m_pingMutex);
    ++m_pingCount;
    m_pingLast = rttUs;
    m_pingSum += rttUs;
    m_pingMax = std::max(m_pingMax, rttUs);
}

PingStats Link::TakePing()
{
    std::scoped_lock lock(m_pingMutex);
    PingStats stats;
    if (m_pingCount) stats = {m_pingCount, m_pingLast, static_cast<uint32_t>(m_pingSum / m_pingCount), m_pingMax};
    m_pingCount = m_pingLast = m_pingMax = 0;
    m_pingSum = 0;
    return stats;
}

// A 1000-8000 Hz mouse would flood Wi-Fi with packets, so movements that come faster than m_rate are merged. A click or a key does
// not wait, and takes along what came before it.
void Link::SendLoop(CipherStream& tx)
{
    KeepThreadFast();
    std::vector<Msg> batch;
    auto nextPing = std::chrono::steady_clock::now();
    auto nextInput = nextPing;
    for (;;)
    {
        batch.clear();
        {
            std::unique_lock lock(m_queueMutex);
            m_queueSignal.wait_until(lock, nextPing, [&] { return !m_open || !m_queue.empty(); });
            if (!m_queue.empty()) m_queueSignal.wait_until(lock, nextInput, [&] { return !m_open || m_urgent; });
            if (!m_open) return;
            m_urgent = false;
            batch.swap(m_queue);
        }

        bool hasInput = false;
        for (Msg& msg : batch)
        {
            if (msg.type == MsgType::Pong) msg.y = static_cast<int32_t>(NowUs() - static_cast<uint32_t>(msg.y));
            else hasInput = true;
        }
        // The Ping also tells the other side that the link is alive.
        if (const auto now = std::chrono::steady_clock::now(); now >= nextPing)
        {
            Msg ping;
            ping.x = static_cast<int32_t>(NowUs());
            batch.push_back(ping);
            nextPing = now + PingInterval;
        }
        if (batch.empty()) continue;

        if (!SendMessages(tx, batch))
        {
            Interrupt();
            return;
        }
        // Service messages must not delay the movement that comes right after them.
        if (!hasInput) continue;
        const auto now = std::chrono::steady_clock::now();
        const std::chrono::microseconds interval(1'000'000 / m_rate);
        // The system always wakes this thread a little late. Counted from now, these delays would add up, and the rate would be lower.
        const bool inTime = now >= nextInput && now - nextInput < interval;
        nextInput = (inTime ? nextInput : now) + interval;
    }
}

bool Link::SendMessages(CipherStream& tx, const std::vector<Msg>& messages) const
{
    std::vector<uint8_t> wire(messages.size() * FrameSize);
    for (size_t i = 0; i < messages.size(); ++i)
        tx.Seal(reinterpret_cast<const uint8_t*>(&messages[i]), sizeof(Msg), &wire[i * FrameSize]);
    return SendAll(m_socket, wire.data(), wire.size());
}
