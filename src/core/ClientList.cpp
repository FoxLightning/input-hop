#include "ClientList.h"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace
{
// One text for each client: the number, the side, a digit, and the name. The digit: 1 = stopped, 2 = swapped Ctrl and Win, 3 = both.
// The name is plain ASCII, with %XX for everything else: the file of Windows cannot keep other letters.
constexpr wchar_t Manual = L'0' + NoSide;

std::wstring StoreName(size_t index) { return L"client" + std::to_wstring(index + 1); }

bool IsPlain(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
}

std::wstring ToText(const KnownClient& client)
{
    std::wstring out = ToHex(client.id.data(), client.id.size());
    out += L' ';
    out += client.side ? static_cast<wchar_t>(L'0' + static_cast<int>(*client.side)) : Manual;
    out += L' ';
    out += static_cast<wchar_t>(L'0' + (client.stopped ? 1 : 0) + (client.swapCtrlAndWin ? 2 : 0));
    out += L' ';
    for (const char c : client.name)
    {
        const auto byte = static_cast<uint8_t>(c);
        if (IsPlain(c)) out += static_cast<wchar_t>(byte);
        else out += L'%' + ToHex(&byte, 1);
    }
    return out;
}

bool FromText(const std::wstring& text, KnownClient& out)
{
    constexpr size_t IdSize = sizeof(ClientId) * 2, SideAt = IdSize + 1, DigitAt = SideAt + 2, NameAt = DigitAt + 2;
    if (text.size() <= DigitAt || !FromHex(text.substr(0, IdSize), out.id.data(), out.id.size())) return false;
    const wchar_t side = text[SideAt];
    if (side < L'0' || side > Manual) return false;
    if (side != Manual) out.side = static_cast<Side>(side - L'0');
    const wchar_t digit = text[DigitAt];
    out.stopped = digit == L'1' || digit == L'3';
    out.swapCtrlAndWin = digit == L'2' || digit == L'3';
    for (size_t i = NameAt; i < text.size(); ++i)
    {
        uint8_t byte = 0;
        if (text[i] == L'%' && FromHex(text.substr(i + 1, 2), &byte, 1)) i += 2;
        else byte = text[i] < 128 ? static_cast<uint8_t>(text[i]) : '?';
        out.name += static_cast<char>(byte);
    }
    out.name = CleanName(out.name);
    return true;
}
}

KnownClient* ClientList::Find(const ClientId& id)
{
    const auto it = std::ranges::find(m_clients, id, &KnownClient::id);
    return it == m_clients.end() ? nullptr : &*it;
}

KnownClient* ClientList::FindAt(Side side)
{
    const auto it = std::ranges::find(m_clients, side, &KnownClient::side);
    return it == m_clients.end() ? nullptr : &*it;
}

void ClientList::Add(KnownClient client)
{
    if (Find(client.id)) return;
    if (client.side && FindAt(*client.side)) client.side.reset();
    m_clients.push_back(std::move(client));
}

void ClientList::Meet(const ClientInfo& client, Side side)
{
    if (KnownClient* const known = Find(client.id))
    {
        known->name = client.name;
        return;
    }
    KnownClient added;
    added.id = client.id;
    added.name = client.name;
    for (const Side s : {side, Side::Right, Side::Left, Side::Top, Side::Bottom})
        if (!added.side && !FindAt(s)) added.side = s;
    m_clients.push_back(std::move(added));
}

void ClientList::Place(const ClientId& id, std::optional<Side> side)
{
    KnownClient* const client = Find(id);
    if (!client || client->side == side) return;
    if (KnownClient* const other = side ? FindAt(*side) : nullptr) other->side = client->side;
    client->side = side;
}

void ClientList::SetStopped(const ClientId& id, bool stopped)
{
    if (KnownClient* const client = Find(id)) client->stopped = stopped;
}

void ClientList::SetSwap(const ClientId& id, bool swapCtrlAndWin)
{
    if (KnownClient* const client = Find(id)) client->swapCtrlAndWin = swapCtrlAndWin;
}

void ClientList::Forget(const ClientId& id)
{
    std::erase_if(m_clients, [&](const KnownClient& client) { return client.id == id; });
}

ClientList LoadClients(const SettingsStore& store)
{
    ClientList out;
    for (size_t i = 0;; ++i)
    {
        const std::wstring text = store.Read(StoreName(i).c_str());
        if (text.empty()) return out;
        KnownClient client;
        // Somebody may have changed the file by hand.
        if (FromText(text, client)) out.Add(std::move(client));
    }
}

void SaveClients(SettingsStore& store, const ClientList& clients)
{
    const auto write = [&store](size_t index, const std::wstring& text)
    {
        const std::wstring name = StoreName(index);
        if (store.Read(name.c_str()) == text) return false;
        store.Write(name.c_str(), text);
        return true;
    };
    size_t i = 0;
    for (const KnownClient& client : clients.All()) write(i++, ToText(client));
    // The list may have been longer.
    while (write(i, L"")) ++i;
}
