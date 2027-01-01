#include "Updater.h"

#include <algorithm>
#include <cwchar>
#include <utility>

#include "Texts.h"
#include "Version.h"

Version Updater::OwnVersion() { return ParseVersion(INPUTHOP_VERSION); }

Updater::Updater(Bridge& bridge, SettingsStore& store, UpdateSystem& system, std::function<void()> onChange, Version own,
                 const Key256& publicKey)
    : m_bridge(bridge), m_store(store), m_system(system), m_onChange(std::move(onChange)), m_own(own), m_publicKey(publicKey),
      m_package(system.Package()), m_test(LoadSettings(store).testChannel)
{
    const std::wstring updating = store.Read(Updating);
    const Version tried = ParseVersion(std::string(updating.begin(), updating.end()));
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
    if (m_package.empty()) return UpdateState::ByHand;
    if (m_ordered) return UpdateState::Working;
    // When the channel offers another one, the failure is old.
    return m_failed && (!Offers() || m_release.version == m_failed) ? UpdateState::Failed : UpdateState::Ready;
}

void Updater::Changed()
{
    m_bridge.Host().SetWanted(m_test, m_release.version);
    m_bridge.TellHost(m_own, State());
    m_onChange();
}

void Updater::Works()
{
    if (!m_store.Read(Updating).empty()) m_store.Write(Updating, L"");
}

void Updater::Look()
{
    if (LoadSettings(m_store).checkUpdates) return Check();
    if (m_ordered) return; // What was clicked is still installed.
    m_release = {};
    Changed();
}

void Updater::SetChannel(bool test)
{
    if (std::exchange(m_test, test) == test) return;
    Settings settings = LoadSettings(m_store);
    settings.testChannel = test;
    SaveSettings(m_store, settings);
    m_release = {};
    Changed();
    Look();
}

void Updater::TakeNews()
{
    const auto order = m_bridge.TakeOrder();
    if (!order) return;
    SetChannel(order->test);
    if (order->update) Order(order->update);
}

// Also after a click the channel is read first: what the window shows may be an hour old.
void Updater::Order(Version version)
{
    if (m_package.empty() || m_ordered) return;
    m_ordered = version;
    Changed();
    Check();
}

void Updater::Check()
{
    if (std::exchange(m_busy, true)) return;
    const char* const channel = m_test ? "test" : "release";
    m_system.Fetch(ChannelUrl(channel),
                   [this, channel, test = m_test](const std::string& file)
                   {
                       m_busy = false;
                       // It was turned off in the meantime.
                       if (!m_ordered && !m_orderedForClients && !LoadSettings(m_store).checkUpdates) return;
                       // It was changed in the meantime.
                       if (test != m_test) return Check();
                       const wchar_t* const name = test ? L"issueTest" : L"issueRelease";
                       const uint64_t last = std::wcstoull(m_store.Read(name).c_str(), nullptr, 10);
                       const auto release = ReadRelease(file, channel, m_package, m_publicKey);
                       // An older one: GitHub keeps old files for some minutes, or somebody wants to bring a bad version back.
                       if (release && release->issue >= last)
                       {
                           if (release->issue > last) m_store.Write(name, std::to_wstring(release->issue));
                           m_release = *release;
                       }
                       OrderClients();
                       if (m_ordered) Install();
                       else Changed();
                   });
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
                       const std::string version = ToText(m_ordered);
                       m_store.Write(Updating, {version.begin(), version.end()});
                       if (m_system.Install(package)) return;
                       Works();
                       Fail();
                   });
}

void Updater::Fail()
{
    m_failed = std::exchange(m_ordered, 0);
    Changed();
    // Another channel was chosen during the download.
    if (!m_release.version) Look();
}

UpdateView Updater::View() const
{
    UpdateView view;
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
        view.button = m_package.empty() ? DownloadText : UpdateButtonText;
        view.enabled = state != UpdateState::Working;
        view.newProtocol = Offers() && Major(m_release.version) != Major(m_own);
    }
    if (view.clients || !view.button.empty()) view.text = UpdateText(m_release.version, m_own, state);
    return view;
}

void Updater::Press()
{
    if (!View().enabled) return;
    if (m_package.empty()) m_system.OpenPage(PageUrl(m_release.version));
    else Order(m_release.version);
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
    m_bridge.Host().SetWanted(m_test, m_release.version);
    m_bridge.Host().UpdateClients();
}
