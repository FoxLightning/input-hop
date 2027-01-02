#pragma once
#include <optional>
#include <string>
#include <vector>

#include "Message.h"
#include "Settings.h"

// A client that has connected to this host at least once.
struct KnownClient
{
    ClientId id{};
    std::string name; // UTF-8.
    std::optional<Side> side; // None: Manual, only the keyboard leads there.
    bool stopped = false; // The user does not want the cursor to go there.
    bool swapCtrlAndWin = false; // Ctrl works there as Win (Command on a Mac) and the other way round.
    int rate = DefaultRate; // How many times a second movements go there at most.
    bool operator==(const KnownClient&) const = default;
};

// The clients of this host in the order in which they came. At every side stands one or nobody.
class ClientList
{
public:
    [[nodiscard]] const std::vector<KnownClient>& All() const { return m_clients; }

    // One that was stored. Without a side if somebody stands there already.
    void Add(KnownClient client);
    // A client has introduced itself. A new one gets this side if it is free, otherwise another free one or none.
    void Meet(const ClientInfo& client, Side side);
    // Whoever stands there takes the old side.
    void Place(const ClientId& id, std::optional<Side> side);
    void SetStopped(const ClientId& id, bool stopped);
    void SetSwap(const ClientId& id, bool swapCtrlAndWin);
    void SetRate(const ClientId& id, int rate);
    void Forget(const ClientId& id);
    bool operator==(const ClientList&) const = default;

private:
    KnownClient* Find(const ClientId& id);
    KnownClient* FindAt(Side side);

    std::vector<KnownClient> m_clients;
};

ClientList LoadClients(const SettingsStore& store);
// Writes only what has changed.
void SaveClients(SettingsStore& store, const ClientList& clients);
