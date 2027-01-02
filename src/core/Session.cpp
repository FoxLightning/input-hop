#include "Session.h"

#include <cstring>
#include <string>

#include "Message.h"
#include "System.h"
#include "Version.h"

namespace
{
constexpr char Magic[3] = {'M', 'B', 'R'};
// Raise it when an older InputHop cannot work with this one. See docs/ADR/001_ProtocolVersion.md.
constexpr char ProtocolVersion = '5';
static_assert(INPUTHOP_VERSION[0] == ProtocolVersion && INPUTHOP_VERSION[1] == '.', "the first number of the app version");

// Not encrypted. Its layout must never change: this is how any two versions recognize each other.
struct Greeting
{
    char magic[3];
    char version;
    uint8_t nonce[16];
};
static_assert(sizeof(Greeting) == 20, "wire format");

Key256 SessionKey(const Key256& master, const char* label, const Greeting& host, const Greeting& guest)
{
    std::string text(label);
    text.append(reinterpret_cast<const char*>(host.nonce), sizeof(host.nonce));
    text.append(reinterpret_cast<const char*>(guest.nonce), sizeof(guest.nonce));
    return DeriveKey(master, text);
}
}

std::optional<LinkResult> Greet(Session& session, const Key256& master, bool accepts, Purpose& purpose)
{
    Greeting mine{}, theirs{};
    std::memcpy(mine.magic, Magic, sizeof(Magic));
    mine.version = ProtocolVersion;
    if (!RandomBytes(mine.nonce, sizeof(mine.nonce))) return LinkResult::HandshakeFailed;
    if (!SendAll(session.socket, &mine, sizeof(mine)) || !ReceiveAll(session.socket, &theirs, sizeof(theirs)))
        return LinkResult::HandshakeFailed;
    if (std::memcmp(theirs.magic, Magic, sizeof(Magic)) != 0) return LinkResult::HandshakeFailed;
    if (theirs.version != ProtocolVersion) return LinkResult::WrongVersion;

    // For the keys, the computer that accepts is the host. With the clipboard it can also be a client.
    const Greeting& host = accepts ? mine : theirs;
    const Greeting& guest = accepts ? theirs : mine;
    const Key256 hostToGuest = SessionKey(master, "host->guest", host, guest);
    const Key256 guestToHost = SessionKey(master, "guest->host", host, guest);
    session.tx.Init(accepts ? hostToGuest : guestToHost);
    session.rx.Init(accepts ? guestToHost : hostToGuest);
    uint64_t numbers[2];
    std::memcpy(&numbers[0], mine.nonce, sizeof(numbers[0]));
    std::memcpy(&numbers[1], theirs.nonce, sizeof(numbers[1]));
    session.number = numbers[0] ^ numbers[1];

    // Both sides prove that they know the code: a Hello made with another code does not decrypt.
    constexpr size_t FrameSize = sizeof(Msg) + CipherStream::TagSize;
    Msg hello;
    hello.type = MsgType::Hello;
    if (!accepts) hello.a = static_cast<uint8_t>(purpose);
    uint8_t frame[FrameSize];
    session.tx.Seal(reinterpret_cast<const uint8_t*>(&hello), sizeof(hello), frame);
    if (!SendAll(session.socket, frame, sizeof(frame)) || !ReceiveAll(session.socket, frame, sizeof(frame)))
        return LinkResult::HandshakeFailed;

    Msg reply;
    if (!session.rx.Open(frame, sizeof(Msg), reinterpret_cast<uint8_t*>(&reply)) || reply.type != MsgType::Hello)
        return LinkResult::WrongCode;
    if (!accepts) return {};
    if (reply.a > static_cast<uint8_t>(Purpose::Clipboard)) return LinkResult::HandshakeFailed;
    purpose = static_cast<Purpose>(reply.a);
    return {};
}
