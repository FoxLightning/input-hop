#pragma once
#include <gtest/gtest.h>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "HostInput.h"

// Catches nothing: the test makes the events itself, so its thread is the thread of the events. Writes down what HostInput
// asks for.
class FakeCapture final : public Capture
{
public:
    std::atomic<bool> allowed{true};
    bool buttonDown = false;
    bool cursorCaptured = false;
    std::atomic<HostInput*> host{nullptr};
    std::vector<Side> sides;
    std::function<void()> beforeStart = [] {}, onHold = [] {};
    std::function<void(ScreenPoint)> onRelease = [](ScreenPoint) {};

    std::vector<std::string> Take() { return std::exchange(m_log, {}); }
    // Does what has come from the other threads.
    void RunTasks()
    {
        const std::scoped_lock lock(m_mutex);
        for (const auto& task : std::exchange(m_tasks, {})) task();
    }

    bool Start(HostInput& h) override
    {
        beforeStart();
        const std::scoped_lock lock(m_mutex);
        // Windows would end the program.
        EXPECT_FALSE(std::exchange(m_started, true)) << "Start without Stop";
        if (allowed) host = &h;
        return allowed;
    }
    void Stop() override
    {
        const std::scoped_lock lock(m_mutex);
        // As the real ones: first the cursor comes back.
        if (HostInput* const h = host) h->Reset();
        host = nullptr;
        m_started = false;
        m_tasks.clear();
    }
    void Run(std::function<void()> task) override
    {
        const std::scoped_lock lock(m_mutex);
        if (host) m_tasks.push_back(std::move(task));
    }
    void SetSides(const std::vector<Side>& s) override { sides = s; }

    [[nodiscard]] bool AnyButtonDown() const override { return buttonDown; }
    [[nodiscard]] bool CursorIsCaptured() const override { return cursorCaptured; }
    void Hold() override
    {
        m_log.emplace_back("hold");
        onHold();
    }
    void Release(ScreenPoint p) override
    {
        m_log.push_back("release " + std::to_string(p.x) + "," + std::to_string(p.y));
        onRelease(p);
    }

private:
    std::mutex m_mutex;
    bool m_started = false;
    std::vector<std::function<void()>> m_tasks;
    std::vector<std::string> m_log;
};
