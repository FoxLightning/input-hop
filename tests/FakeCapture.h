#pragma once
#include <atomic>
#include <string>
#include <utility>
#include <vector>

#include "HostInput.h"

// Catches nothing: the test makes the events itself. Writes down what HostInput asks for.
class FakeCapture final : public Capture
{
public:
    bool allowed = true;
    bool buttonDown = false;
    bool cursorCaptured = false;
    std::atomic<HostInput*> host{nullptr};
    std::atomic<int32_t> guestLeft{-1};

    std::vector<std::string> Take() { return std::exchange(m_log, {}); }

    bool Start(HostInput& h) override
    {
        if (allowed) host = &h;
        return allowed;
    }
    void Stop() override { host = nullptr; }
    void GuestLeft(int32_t ratio) override { guestLeft = ratio; }

    [[nodiscard]] bool AnyButtonDown() const override { return buttonDown; }
    [[nodiscard]] bool CursorIsCaptured() const override { return cursorCaptured; }
    void Hold() override { m_log.emplace_back("hold"); }
    void Release(ScreenPoint p) override { m_log.push_back("release " + std::to_string(p.x) + "," + std::to_string(p.y)); }

private:
    std::vector<std::string> m_log;
};
