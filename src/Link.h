#pragma once
#include <winsock2.h>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

#include "Crypto.h"

enum class MsgType : uint8_t { Hello = 1, Ping, Enter, Leave, Move, Button, Wheel, Pong, Key };

// The side of the first computer where the second one stands.
enum class Side : uint8_t { Right = 0, Left, Top, Bottom };

struct Msg
{
    MsgType type = MsgType::Ping;
    uint8_t a = 0; // Enter: Side; Button: index; Wheel: 1 = horizontal; Key: 1 = extended
    uint8_t b = 0; // Button, Key: 1 = pressed
    uint8_t reserved = 0;
    // Move: dx; Wheel: delta; Enter/Leave: position along the edge, 0..EdgeScale; Ping/Pong: time the Ping was sent, us;
    // Key: scan code
    int32_t x = 0;
    int32_t y = 0; // Move: dy; Pong: how long the reply waited to be sent, us; Key: virtual code
};
static_assert(sizeof(Msg) == 12, "wire format");

constexpr int32_t EdgeScale = 65535;

// Time to the second computer and back, without the wait in the send queue.
struct PingStats
{
    uint32_t count = 0;
    uint32_t lastUs = 0, averageUs = 0, maxUs = 0;
};

enum class LinkResult { HandshakeFailed, WrongVersion, WrongCode, Disconnected };

class Link
{
public:
    // Blocks the thread until the link breaks. Owns the socket.
    LinkResult Run(SOCKET socket, const Key256& master, bool isHost, const std::function<void()>& onReady,
                   const std::function<void(const Msg&)>& onMessage);

    void Post(const Msg& msg);
    void Interrupt();
    // Measurements since the previous call.
    PingStats TakePing();

private:
    bool Handshake(const Key256& master, bool isHost, CipherStream& tx, CipherStream& rx, LinkResult& failure);
    void SendLoop(CipherStream& tx);
    void RecordPing(uint32_t rttUs);
    bool SendMessages(CipherStream& tx, const std::vector<Msg>& messages) const;

    std::mutex m_socketMutex;
    SOCKET m_socket = INVALID_SOCKET;

    std::mutex m_queueMutex;
    std::condition_variable m_queueSignal;
    std::vector<Msg> m_queue;
    bool m_open = false;

    std::mutex m_pingMutex;
    uint32_t m_pingCount = 0, m_pingLast = 0, m_pingMax = 0;
    uint64_t m_pingSum = 0;
};
