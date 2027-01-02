#pragma once
#include <functional>
#include <optional>
#include <string>

#include "Bridge.h"
#include "Release.h"
#include "Settings.h"

// What the updates need from the system. Everything here is called on the thread of the window.
class UpdateSystem
{
public:
    UpdateSystem() = default;
    virtual ~UpdateSystem() = default;
    UpdateSystem(const UpdateSystem&) = delete;
    UpdateSystem& operator=(const UpdateSystem&) = delete;

    // The file in a release for this system.
    [[nodiscard]] virtual std::string Package() const = 0;
    // False: this copy of the app cannot be replaced, so the user installs the package by hand.
    [[nodiscard]] virtual bool CanInstall() const = 0;
    // Does not wait. Calls done later on the thread of the window, with nothing if it did not work.
    virtual void Fetch(const std::string& url, std::function<void(std::string)> done) = 0;
    // Installs the package and starts InputHop again. True: this program is about to end. False: it goes on as before.
    virtual bool Install(const std::string& package) = 0;
    // In the browser. It downloads what is not a page.
    virtual void Open(const std::string& url) = 0;
};

// What the window shows about updates: a line of text, and below it the two buttons.
struct UpdateView
{
    std::wstring text;   // Empty: nothing is shown.
    std::wstring button; // Update or Download... Empty: it is hidden.
    bool enabled = false;
    bool clients = false; // The button Update clients is shown.
    bool clientsEnabled = false;
    bool newProtocol = false; // On a host the window has to ask before Press: see ProtocolText.
    bool test = false;        // This version is not released yet: see TitleText.
};

// Looks which version the channel has, and brings this computer and the clients of this host there. Only for the thread of the
// window, so it needs no locks.
class Updater
{
public:
    // The version that is being installed, in the store. The next start finds it there: with another version it has not worked.
    static constexpr const wchar_t* Updating = L"updating";
    // The last known released version, in the store: the title needs it before the first answer.
    static constexpr const wchar_t* Released = L"released";

    // onChange: View may be another one now.
    Updater(Bridge& bridge, SettingsStore& store, UpdateSystem& system, std::function<void()> onChange,
            Version own = OwnVersion(), const Key256& publicKey = PublicKey());

    // At the start, every hour and after a change of the settings.
    void Look();
    // Only for this computer. Its clients have their own.
    void SetChannel(bool test);
    // Something has come from the host or from a client. The same function of the window as for the clients calls it.
    void TakeNews();
    // This version does what it has to: the one before, if it still waits, can end.
    void Works();

    [[nodiscard]] UpdateView View() const;
    // The button Update or Download...
    void Press();
    void UpdateClients();

    [[nodiscard]] Version Offer() const { return m_release.version; }
    static Version OwnVersion();

private:
    void Check();
    void LookAtRelease();
    std::optional<Release> Take(const std::string& file, bool test);
    void OrderClients();
    void Order(Version version, bool test);
    void Install();
    void Fail();
    void Changed();
    [[nodiscard]] bool Offers() const { return m_release.version && m_release.version != m_own; }
    // Up to 5.0.0 a release has nothing that an installed InputHop on Linux could use.
    [[nodiscard]] bool HasPackage() const { return m_release.hash != Key256{}; }
    [[nodiscard]] bool Installs() const { return m_canInstall && HasPackage(); }
    // What is read next.
    [[nodiscard]] bool TestIsNext() const { return m_ordered ? m_orderedTest : m_test; }
    [[nodiscard]] UpdateState State() const;

    Bridge& m_bridge;
    SettingsStore& m_store;
    UpdateSystem& m_system;
    std::function<void()> m_onChange;
    const Version m_own;
    const Key256 m_publicKey;
    const std::string m_package;
    const bool m_canInstall;
    bool m_test;
    Release m_release;     // What the channel has. Without a version: not known.
    Version m_released;    // What the release channel has, or 0 if it is not known.
    bool m_busy = false;   // Something is being downloaded.
    Version m_ordered = 0; // Somebody has pressed Update for this one.
    bool m_orderedTest;    // The channel that has it. The one of the host if it was pressed there. Stays after a failure.
    Version m_orderedForClients = 0; // The same for Update clients.
    Version m_failed = 0;  // The last one that did not work.
};
