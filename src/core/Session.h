#pragma once
#include <cstdint>
#include <optional>

#include "Crypto.h"
#include "Net.h"

enum class LinkResult { HandshakeFailed, WrongVersion, WrongCode, Disconnected };

// What a connection is for. The computer that connects says it.
enum class Purpose : uint8_t {
    Input,    // The mouse and the keyboard: one for each client, as long as it is connected.
    Clipboard // One for each transfer, so that the mouse does not wait behind a large file.
};

// An encrypted connection. Does not own the socket.
struct Session
{
    Socket socket = NoSocket;
    CipherStream tx, rx;
    uint64_t number = 0; // Of this connection. Both sides know it, and no other has the same.
};

// The beginning of every connection: both sides find out whether they have the same protocol and the same code.
// accepts: the other computer has connected to this one. Then purpose is what it wants, otherwise what this one wants.
// Empty if it worked. The socket needs a timeout: nobody knows yet who is there.
std::optional<LinkResult> Greet(Session& session, const Key256& master, bool accepts, Purpose& purpose);
