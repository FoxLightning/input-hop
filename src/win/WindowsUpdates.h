#pragma once
#include <windows.h>
#include <functional>
#include <string>

#include "Updater.h"

// Ready to run msiexec with this file without any questions, and after it, also if it has failed, the program. Starts with
// ResumeThread. Nothing if Windows does not allow it.
HANDLE PrepareInstall(const std::wstring& msi, const std::wstring& exe, const std::wstring& arguments);

// Lets the MSI replace InputHop.exe. If that fails, Windows itself puts the old one back.
class WindowsUpdates final : public UpdateSystem
{
public:
    // later: does the task on the thread of the window. arguments: for the next start. quit: ends the connection and this
    // program.
    WindowsUpdates(std::function<void(std::function<void()>)> later, std::function<std::wstring()> arguments,
                   std::function<void()> quit)
        : m_later(std::move(later)), m_arguments(std::move(arguments)), m_quit(std::move(quit))
    {
    }

    [[nodiscard]] std::string Package() const override { return "InputHop.msi"; }
    [[nodiscard]] bool CanInstall() const override;
    void Fetch(const std::string& url, std::function<void(std::string)> done) override;
    bool Install(const std::string& package) override;
    void Open(const std::string& url) override;

private:
    std::function<void(std::function<void()>)> m_later;
    std::function<std::wstring()> m_arguments;
    std::function<void()> m_quit;
};
