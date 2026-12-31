#pragma once

// What the window tells about the connection.
enum class Status {
    Stopped,
    Waiting,
    Connecting,
    Connected,
    WrongVersion,
    WrongCode,
    HostNotFound,
    Unreachable,
    PortBusy,
    HookFailed
};
