#pragma once
#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

#include "ClientList.h"
#include "CopyRouter.h"
#include "Desktop.h"
#include "HostInput.h"
#include "Link.h"
#include "Release.h"
#include "SharedClipboard.h"
#include "Status.h"

// What the window shows about a client.
struct ClientState
{
    KnownClient client;
    bool connected = false;
    bool active = false; // The cursor is there.
    Ip4 address = 0;     // Only while it is connected.
    Version version = 0; // 0: it is not connected or is 4.0.0, which does not tell it.
    std::optional<UpdateState> update = {}; // None: it has the right version.
    bool test = false; // Its version is not released yet.
    CopyState copy = {};
};

// The host: every client has its own connection and thread, so a slow one does not stop the others. One thread, the one in Run,
// looks at what has changed and decides which clients HostInput gets. So nothing has to happen in a certain order.
class HostServer
{
public:
    // onClients: something in Clients has changed. Both functions are called on different threads and must not wait.
    // clipboard: the one of this computer.
    HostServer(Desktop& desktop, Capture& capture, SharedClipboard& clipboard, std::function<void(Status)> onStatus,
               std::function<void()> onClients, uint16_t port, Ip4 listenOn);

    // Blocks the thread until stop is set.
    void Run(const Key256& master, const std::atomic<bool>& stop);

    // The rest is for any thread, also while Run does not work. The list is not stored here: that is for the window.
    void SetList(ClientList clients);
    [[nodiscard]] ClientList List() const;
    [[nodiscard]] std::vector<ClientState> Clients() const;
    void Place(const ClientId& id, std::optional<Side> side);
    // The cursor does not go there, but the client stays connected.
    void SetStopped(const ClientId& id, bool stopped);
    // Counts from the next time that the cursor goes there.
    void SetSwap(const ClientId& id, bool swapCtrlAndWin);
    // How many times a second movements go there at most. Counts at once.
    void SetRate(const ClientId& id, int rate);
    // False if the client is connected: it would come back at once.
    bool Forget(const ClientId& id);
    // For new clients, if it is free.
    void SetFirstSide(Side side);
    // Measurements since the previous call. Empty if this client is not connected.
    PingStats TakePing(const ClientId& id);
    // The version that the clients should have, or 0 if it is not known, and the channel that has it.
    void SetWanted(Version version, bool testChannel);
    // What the release channel has, or 0 if it is not known.
    void SetReleased(Version version);
    // Those who have another version and can update themselves.
    void UpdateClients();
    // Off: no computer gets what another one has copied.
    void SetClipboard(bool on)
    {
        if (!on) m_clipboardWasOff = true;
        m_clipboardOn = on;
    }
    void SetTextAhead(bool ahead) { m_router.SetTextAhead(ahead); }
    // For all computers.
    void SetLimits(const CopyLimits& limits) { m_router.SetLimits(limits); }
    // From the clipboard of this computer.
    void HandleClipboard(const Msg& msg);
    // What is with the clipboard of this computer.
    [[nodiscard]] CopyState OwnCopy() const { return m_router.StateOf(CopyRouter::Host); }

private:
    struct Connection;
    using ConnectionPtr = std::shared_ptr<Connection>;
    // What HostInput has: the connection, its side, and whether Ctrl and Win are swapped.
    using Given = std::tuple<uint32_t, std::optional<Side>, bool>;

    void Accept(Socket socket, Ip4 address, const Key256& master);
    void TakeNews();
    void Meet(const ConnectionPtr& connection);
    void GiveClients();
    void RouteCopies();
    void Report();
    void Change(const std::function<void(ClientList&)>& change);
    [[nodiscard]] ConnectionPtr FindOnline(const ClientId& id) const;

    Capture& m_capture;
    SharedClipboard& m_clipboard;
    std::function<void(Status)> m_onStatus;
    std::function<void()> m_onClients;
    const uint16_t m_port;
    const Ip4 m_listenOn;
    HostInput m_input;
    std::atomic<uint32_t> m_active{0}; // The connection that has the cursor, or 0.
    CopyRouter m_router;
    std::atomic<bool> m_clipboardOn{true}, m_clipboardWasOff{false}; // Since the last look. It may be on again already.
    std::atomic<int> m_transfers{0}; // Connections that are only for the clipboard.

    mutable std::mutex m_mutex; // For the next seven. Nothing slow happens while it is locked.
    ClientList m_list;
    std::vector<ConnectionPtr> m_online; // They have introduced themselves. One for each client.
    Side m_side = Side::Right;
    Version m_wanted = 0;
    bool m_wantedTest = false; // The channel that has it.
    std::map<ClientId, Version> m_ordered; // What UpdateClients has asked each client for last. Stays after a disconnect.
    Version m_released = 0;

    // Only for the thread in Run.
    uint32_t m_lastNumber = 0;
    std::vector<ConnectionPtr> m_connections;
    std::vector<Given> m_given;
    bool m_capturing = false;
    bool m_captureFailed = false;
    std::chrono::steady_clock::time_point m_nextTry;
    Status m_quiet = Status::Waiting; // While nobody is connected: waiting, or what was wrong with the last one.
    std::optional<Status> m_reported;
};
