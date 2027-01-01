#pragma once
#include <string>

#include "Message.h"

// The type and the fields that are not zero.
inline std::string Text(const Msg& msg)
{
    static constexpr const char* Names[] = {"?", "Hello", "Ping", "Enter", "Leave", "Move", "Button", "Wheel", "Pong", "Key"};
    std::string out = Names[static_cast<size_t>(msg.type)];
    if (msg.a) out += " a" + std::to_string(msg.a);
    if (msg.b) out += " b" + std::to_string(msg.b);
    if (msg.x) out += " x" + std::to_string(msg.x);
    if (msg.y) out += " y" + std::to_string(msg.y);
    return out;
}
