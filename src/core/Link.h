#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

#include "Crypto.h"
#include "Message.h"
#include "Net.h"
#include "Session.h"
#include "Settings.h"

// Time to the second computer and back, without the wait in the send queue.
struct PingStats
{
    uint32_t count = 0;
    uint32_t lastUs = 0, averageUs = 0, maxUs = 0;
};

class Link
{
public:
    // Blocks the thread until the link breaks. Owns the socket.
    // client: on the client what it tells about itself, on the host what has come, known from onReady on.
    // onClipboard: only on the host, if the other computer has connected for the clipboard. The connection ends after it, and
    // the rest is not called.
    LinkResult Run(Socket socket, const Key256& master, bool isHost, ClientInfo& client, const std::function<void()>& onReady,
                   const std::function<void(const Msg&)>& onMessage, const std::function<void(Session&)>& onClipboard = {});

    void Post(const Msg& msg);
    void Interrupt();
    // How many times a second movements are sent at most. Can be changed at any time.
    void SetRate(int rate) { m_rate = rate; }
    // Measurements since the previous call.
    PingStats TakePing();

private:
    void Talk(Session& session, const std::function<void()>& onReady, const std::function<void(const Msg&)>& onMessage);
    void SendLoop(Session& session);
    void ReceiveLoop(Session& session, const std::function<void(const Msg&)>& onMessage);
    void RecordPing(uint32_t rttUs);

    std::mutex m_socketMutex;
    Socket m_socket = NoSocket;

    std::mutex m_queueMutex;
    std::condition_variable m_queueSignal;
    std::vector<Msg> m_queue;
    bool m_urgent = false; // Something in the queue must not wait.
    bool m_open = false;
    std::atomic<int> m_rate{DefaultRate};

    std::mutex m_pingMutex;
    uint32_t m_pingCount = 0, m_pingLast = 0, m_pingMax = 0;
    uint64_t m_pingSum = 0;
};
