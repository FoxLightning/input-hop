#pragma once
#include <QNetworkAccessManager>
#include <functional>
#include <string>
#include <utility>

#include "Updater.h"

// Replaces InputHop in the folder of the user. The package is the program itself.
class LinuxUpdates final : public UpdateSystem
{
public:
    // restart: ends the connection and this program, and starts the installed one.
    explicit LinuxUpdates(std::function<void()> restart) : m_restart(std::move(restart)) {}

    [[nodiscard]] std::string Package() const override { return "InputHop-linux"; }
    [[nodiscard]] bool CanInstall() const override;
    void Fetch(const std::string& url, std::function<void(std::string)> done) override;
    bool Install(const std::string& package) override;
    void Open(const std::string& url) override;

private:
    QNetworkAccessManager m_web;
    std::function<void()> m_restart;
};
