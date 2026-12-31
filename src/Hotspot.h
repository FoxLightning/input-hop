#pragma once
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

// Own Wi-Fi network for the second computer: the Windows Mobile hotspot.
// Windows gives out the addresses and shares this computer's internet, if there is any.
class Hotspot
{
public:
    // onChange is called from the worker thread when Text() changes.
    explicit Hotspot(std::function<void()> onChange) : m_onChange(std::move(onChange)) {}
    ~Hotspot() { Stop(); }

    // An empty password turns the hotspot off. Before Windows 11 24H2 the network has the name and password from Windows Settings.
    void Set(const std::wstring& password);
    // Waits until the hotspot is off. It cannot be turned on again after that.
    void Stop();
    std::wstring Text();

private:
    void ThreadMain();
    void SetText(const std::wstring& text);

    std::function<void()> m_onChange;
    std::mutex m_mutex;
    std::condition_variable m_signal;
    std::wstring m_password;
    bool m_quit = false;
    std::wstring m_text;
    std::thread m_thread;
};
