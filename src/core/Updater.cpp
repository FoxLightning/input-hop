#include "Updater.h"

#include <algorithm>
#include <cwchar>
#include <utility>

#include "Texts.h"
#include "Version.h"

namespace
{
Version ReadVersion(const SettingsStore& store, const wchar_t* name)
{
    const std::wstring text = store.Read(name);
    return ParseVersion(std::string(text.begin(), text.end()));
}

void WriteVersion(SettingsStore& store, const wchar_t* name, Version version)
{
    const std::string text = ToText(version);
    store.Write(name, {text.begin(), text.end()});
}

const char* ChannelFile(bool test) { return test ? "test" : "release"; }
}

Version Updater::OwnVersion() { return ParseVersion(INPUTHOP_VERSION); }

Updater::Updater(Bridge& bridge, SettingsStore& store, UpdateSystem& system, std::function<void()> onChange, Version own,
                 const Key256& publicKey)
    : m_bridge(bridge), m_store(store), m_system(system), m_onChange(std::move(onChange)), m_own(own), m_publicKey(publicKey),
      m_package(system.Package()), m_canInstall(system.CanInstall()), m_test(LoadSettings(store).testChannel),
      m_released(ReadVersion(store, Released)), m_orderedTest(m_test)
{
    const Version tried = ReadVersion(store, Updating);
    // If it is this one, Works is for later: on a Mac the version before still waits for it.
    if (tried != own)
    {
        m_failed = tried;
        Works();
    }
    Changed();
}

UpdateState Updater::State() const
{
    if (!m_canInstall) return UpdateState::ByHand;
    if (m_ordered) return UpdateState::Working;
    // When its channel offers another one, the failure is old.
    const bool old = m_orderedTest == m_test && Offers() && m_release.version != m_failed;
    return m_failed && !old ? UpdateState::Failed : UpdateState::Ready;
}

void Updater::Changed()
{
    m_bridge.Host().SetWanted(m_release.version, m_test);
    m_bridge.Host().SetReleased(m_released);
    m_bridge.TellHost(m_own, State());
    m_onChange();
}

void Updater::Works()
{
    if (!m_store.Read(Updating).empty()) m_store.Write(Updating, L"");
}

void Updater::Look()
{
    if (LoadSettings(m_store).checkUpdates)
    {
        if (m_test) LookAtRelease();
        return Check();
    }
    if (m_ordered) return; // What was clicked is still installed.
    m_release = {};
    m_released = 0;
    Changed();
}

void Updater::SetChannel(bool test)
{
    if (std::exchange(m_test, test) == test) return;
    Settings settings = LoadSettings(m_store);
    settings.testChannel = test;
    SaveSettings(m_store, settings);
    // What is being installed is from the channel before. It ends with a failure.
    m_orderedTest = test;
    m_release = {};
    Changed();
    Look();
}

void Updater::TakeNews()
{
    if (const auto order = m_bridge.TakeOrder()) Order(order->update, order->test);
}

// Also after a click the channel is read first: what the window shows may be an hour old.
void Updater::Order(Version version, bool test)
{
    if (!m_canInstall || m_ordered) return;
    m_ordered = version;
    m_orderedTest = test;
    Changed();
    Check();
}

void Updater::Check()
{
    if (std::exchange(m_busy, true)) return;
    const bool test = TestIsNext();
    m_system.Fetch(ChannelUrl(ChannelFile(test)),
                   [this, test](const std::string& file)
                   {
                       m_busy = false;
                       // It was turned off in the meantime.
                       if (!m_ordered && !m_orderedForClients && !LoadSettings(m_store).checkUpdates) return;
                       // In the meantime it was changed, or the host wants a version from the other one.
                       if (test != TestIsNext()) return Check();
                       if (const auto release = Take(file, test)) m_release = *release;
                       OrderClients();
                       if (m_ordered) Install();
                       else Changed();
                   });
}

// The file of the test channel does not say whether this version is released by now.
void Updater::LookAtRelease()
{
    m_system.Fetch(ChannelUrl(ChannelFile(false)),
                   [this](const std::string& file)
                   {
                       // It was turned off in the meantime.
                       if (LoadSettings(m_store).checkUpdates && Take(file, false)) Changed();
                   });
}

// What a channel has. None if the file is not good or older than the last one: GitHub keeps old files for some minutes, or
// somebody wants to bring a bad version back.
std::optional<Release> Updater::Take(const std::string& file, bool test)
{
    const wchar_t* const name = test ? L"issueTest" : L"issueRelease";
    const uint64_t last = std::wcstoull(m_store.Read(name).c_str(), nullptr, 10);
    const auto release = ReadRelease(file, ChannelFile(test), m_package, m_publicKey);
    if (!release || release->issue < last) return {};
    if (release->issue > last) m_store.Write(name, std::to_wstring(release->issue));
    if (!test)
    {
        m_released = release->version;
        if (ReadVersion(m_store, Released) != m_released) WriteVersion(m_store, Released, m_released);
    }
    return release;
}

void Updater::Install()
{
    // Only what was clicked. The channel may have something else by now, even one that does not connect to the host.
    if (m_release.version != m_ordered || !Offers()) return Fail();
    m_busy = true;
    m_system.Fetch(PackageUrl(m_ordered, m_package),
                   [this, hash = m_release.hash](const std::string& package)
                   {
                       m_busy = false;
                       // Without a version: the channel was changed in the meantime.
                       if (m_release.version != m_ordered || package.empty() || HashOf(package) != hash) return Fail();
                       WriteVersion(m_store, Updating, m_ordered);
                       if (m_system.Install(package)) return;
                       Works();
                       Fail();
                   });
}

void Updater::Fail()
{
    m_failed = std::exchange(m_ordered, 0);
    // The host has a version from another channel. Here the own one counts again.
    if (m_orderedTest != m_test) m_release = {};
    Changed();
    // That, or another channel was chosen during the download.
    if (!m_release.version) Look();
}

UpdateView Updater::View() const
{
    UpdateView view;
    view.test = IsTest(m_own, m_released);
    for (const ClientState& client : m_bridge.Host().Clients())
    {
        if (!client.update || client.update == UpdateState::ByHand) continue;
        view.clients = true;
        view.clientsEnabled |= client.update != UpdateState::Working;
    }
    // While the channel is being read, and when this computer is about to end.
    if (m_orderedForClients || m_ordered) view.clientsEnabled = false;
    const UpdateState state = State();
    if (Offers() || state == UpdateState::Working)
    {
        view.button = state == UpdateState::Working || Installs() ? UpdateButtonText : DownloadText;
        view.enabled = state != UpdateState::Working;
        view.newProtocol = Offers() && Major(m_release.version) != Major(m_own);
    }
    // A version that only the host wanted is not the one that is offered here.
    const bool other = state == UpdateState::Failed && m_release.version != m_failed;
    if (view.clients || !view.button.empty())
        view.text = UpdateText(m_release.version, m_own, other ? UpdateState::Ready : state);
    return view;
}

void Updater::Press()
{
    if (!View().enabled) return;
    if (Installs()) Order(m_release.version, m_test);
    else m_system.Open(HasPackage() ? PackageUrl(m_release.version, m_package) : PageUrl(m_release.version));
}

// As in Order: a client takes only what the channel has now, so an old order would do nothing there.
void Updater::UpdateClients()
{
    if (!View().clientsEnabled) return;
    m_orderedForClients = m_release.version;
    m_onChange();
    Check();
}

void Updater::OrderClients()
{
    const Version ordered = std::exchange(m_orderedForClients, 0);
    // If the channel has something else by now, the window shows that, and the user decides again.
    if (!ordered || ordered != m_release.version) return;
    m_bridge.Host().SetWanted(m_release.version, m_test);
    m_bridge.Host().UpdateClients();
}
