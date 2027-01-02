#pragma once
#include <sys/types.h>
#include <functional>

#include "Updater.h"

// Replaces the whole InputHop.app. Nothing happens to the running one before the new one is complete and checked.
class MacUpdates final : public UpdateSystem
{
public:
    // stop: ends the connection, and tells whether there was one: then the new app has to get one too. works: it has got one.
    // start: it has not, so this one goes on.
    MacUpdates(std::function<bool()> stop, std::function<bool()> works, std::function<void()> start)
        : m_stop(std::move(stop)), m_works(std::move(works)), m_start(std::move(start))
    {
    }

    [[nodiscard]] std::string Package() const override { return "InputHop-mac.dmg"; }
    [[nodiscard]] bool CanInstall() const override;
    void Fetch(const std::string& url, std::function<void(std::string)> done) override;
    bool Install(const std::string& package) override;
    void Open(const std::string& url) override;

private:
    [[nodiscard]] bool TakesOver(pid_t process, bool connected) const;

    std::function<bool()> m_stop, m_works;
    std::function<void()> m_start;
};
