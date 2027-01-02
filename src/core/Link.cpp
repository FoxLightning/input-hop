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

namespace
{
constexpr size_t FrameSize = sizeof(Msg) + CipherStream::TagSize;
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

// Sent by the client right after its Hello.
struct Introduction
{
    uint8_t id[sizeof(ClientId)];
    char name[MaxNameSize]; // UTF-8, the rest is zero.
};
static_assert(sizeof(Introduction) == 80, "wire format");
constexpr size_t IntroductionFrameSize = sizeof(Introduction) + CipherStream::TagSize;

bool Introduce(Session& session, bool isHost, ClientInfo& client)
{
    Introduction introduction{};
    uint8_t frame[IntroductionFrameSize];
    if (!isHost)
    {
        const std::string name = CleanName(client.name);
        std::ranges::copy(client.id, introduction.id);
        std::ranges::copy(name, introduction.name);
        session.tx.Seal(reinterpret_cast<const uint8_t*>(&introduction), sizeof(introduction), frame);
        return SendAll(session.socket, frame, sizeof(frame));
    }
    if (!ReceiveAll(session.socket, frame, sizeof(frame))
        || !session.rx.Open(frame, sizeof(introduction), reinterpret_cast<uint8_t*>(&introduction)))
        return false;
    std::ranges::copy(introduction.id, client.id.begin());
    client.name = CleanName({introduction.name, std::ranges::find(introduction.name, '\0')});
    return true;
}

bool SendMessages(Session& session, const std::vector<Msg>& messages)
{
    std::vector<uint8_t> wire(messages.size() * FrameSize);
    for (size_t i = 0; i < messages.size(); ++i)
        session.tx.Seal(reinterpret_cast<const uint8_t*>(&messages[i]), sizeof(Msg), &wire[i * FrameSize]);
    return SendAll(session.socket, wire.data(), wire.size());
}
}

LinkResult Link::Run(Socket socket, const Key256& master, bool isHost, ClientInfo& client, const std::function<void()>& onReady,
                     const std::function<void(const Msg&)>& onMessage, const std::function<void(Session&)>& onClipboard)
{
    PrepareForInput(socket, DeadPeerTimeoutMs);
    {
        std::scoped_lock lock(m_socketMutex);
        m_socket = socket;
    }

    Session session{.socket = socket, .tx = {}, .rx = {}};
    Purpose purpose = Purpose::Input;
    LinkResult result = Greet(session, master, isHost, purpose).value_or(LinkResult::Disconnected);
    if (result == LinkResult::Disconnected && purpose == Purpose::Clipboard)
    {
        if (onClipboard) onClipboard(session);
    }
    else if (result == LinkResult::Disconnected)
    {
        if (Introduce(session, isHost, client)) Talk(session, onReady, onMessage);
        else result = LinkResult::HandshakeFailed;
    }

    {
        std::scoped_lock lock(m_socketMutex);
        m_socket = NoSocket;
    }
    Close(socket);
    return result;
}

void Link::Talk(Session& session, const std::function<void()>& onReady, const std::function<void(const Msg&)>& onMessage)
{
    {
        std::scoped_lock lock(m_queueMutex);
        m_queue.clear();
        m_urgent = false;
        m_open = true;
    }
    TakePing();
    std::thread sender([&] { SendLoop(session); });
    // Only now: whoever does not know the code gets no priority. On its own thread, because Windows may have to start a service for
    // it, and the input must not wait for that. The clipboard gets none: that is what the mouse has to overtake.
    std::thread priority([socket = session.socket] { Prioritize(socket); });
    onReady();
    ReceiveLoop(session, onMessage);

    {
        std::scoped_lock lock(m_queueMutex);
        m_open = false;
    }
    m_queueSignal.notify_all();
    Shutdown(session.socket);
    sender.join();
    priority.join();
}

// Until the link breaks or something forged comes.
void Link::ReceiveLoop(Session& session, const std::function<void(const Msg&)>& onMessage)
{
    LateMoves moves(onMessage);
    std::array<uint8_t, MaxFramesAtOnce * FrameSize> buffer;
    size_t size = 0;
    for (;;)
    {
        const size_t more = ReceiveSome(session.socket, buffer.data() + size, buffer.size() - size);
        if (!more) return;
        size += more;

        size_t used = 0;
        for (; size - used >= FrameSize; used += FrameSize)
        {
            Msg msg;
            if (!session.rx.Open(&buffer[used], sizeof(Msg), reinterpret_cast<uint8_t*>(&msg))) return moves.Finish();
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
void Link::SendLoop(Session& session)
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

        if (!SendMessages(session, batch))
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
