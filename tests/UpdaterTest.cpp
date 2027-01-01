#include "Updater.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "Computers.h"
#include "FakeStore.h"
#include "FakeUpdates.h"

namespace
{
constexpr Version V410 = 0x04010000, V420 = 0x04020000, V500 = 0x05000000;

// A computer with its window: what comes from the other threads is done in Pump.
struct Updated : Computer
{
    Updated(uint16_t port, FakeGitHub& web, Version own, std::string package = "InputHop.msi")
        : Computer(port), system(web, std::move(package)),
          updater(bridge, store, system, [this] { ++changes; }, own, web.publicKey)
    {
    }
    void Pump()
    {
        capture.RunTasks();
        updater.TakeNews();
        system.Deliver();
    }

    FakeStore store;
    FakeUpdates system;
    int changes = 0;
    Updater updater;
};

class UpdaterTest : public ComputersTest
{
protected:
    bool Until(const std::function<bool()>& ready)
    {
        return WaitFor(
            [&]
            {
                for (Updated* c : {&host, &first, &second}) c->Pump();
                return ready();
            });
    }
    std::optional<UpdateState> Row(uint8_t id)
    {
        for (const ClientState& c : host.bridge.Host().Clients())
            if (c.client.id[0] == id && c.connected && c.version) return c.update;
        return {};
    }
    bool Knows(uint8_t id, Version version)
    {
        for (const ClientState& c : host.bridge.Host().Clients())
            if (c.client.id[0] == id) return c.version == version;
        return false;
    }
    void ConnectBoth()
    {
        host.StartAsHost(master);
        first.StartAsClient(master, 1);
        second.StartAsClient(master, 2);
        ASSERT_TRUE(Until([&] { return Knows(1, V410) && Knows(2, V410); }));
    }

    FakeGitHub web;
    Updated host{port, web, V410}, first{port, web, V410}, second{port, web, V410, ""};
};

TEST_F(UpdaterTest, OffersWhateverIsDifferent)
{
    host.updater.Look();
    host.Pump();
    EXPECT_EQ(host.updater.View().button, L"") << "there is no file";
    for (const Version version : {V420, 0x04000900U})
    {
        web.Put("release", version);
        host.updater.Look();
        host.Pump();
        EXPECT_EQ(host.updater.View().button, L"Update");
    }
    web.Put("release", V410);
    host.updater.Look();
    host.Pump();
    EXPECT_EQ(host.updater.View().button, L"");
}

TEST_F(UpdaterTest, InstallsOnlyAfterAClick)
{
    web.Put("release", V420);
    host.updater.Look();
    host.Pump();
    host.Pump();
    EXPECT_TRUE(host.system.installed.empty());
    host.updater.Press();
    EXPECT_FALSE(host.updater.View().enabled);
    host.updater.Press();
    EXPECT_TRUE(Until([&] { return !host.system.installed.empty(); }));
    EXPECT_EQ(host.system.installed, std::vector<std::string>{"InputHop.msi of 4.2.0"});
}

TEST_F(UpdaterTest, RefusesAnOldFileOfTheChannel)
{
    web.Put("release", V420);
    const std::string old = web.files[ChannelUrl("release")];
    web.Put("release", V410);
    host.updater.Look();
    host.Pump();
    web.files[ChannelUrl("release")] = old;
    host.updater.Look();
    host.Pump();
    EXPECT_EQ(host.updater.View().button, L"");
}

TEST_F(UpdaterTest, ChecksTheDownload)
{
    web.Put("release", V420);
    web.files[PackageUrl(V420, "InputHop.msi")] += "!";
    host.updater.Press();
    host.updater.Look();
    host.Pump();
    host.updater.Press();
    EXPECT_TRUE(Until([&] { return host.updater.View().enabled; }));
    EXPECT_TRUE(host.system.installed.empty());
    EXPECT_NE(host.updater.View().text.find(L"did not work"), std::wstring::npos);
    // The next try may go well.
    web.Put("release", V420);
    host.updater.Press();
    EXPECT_TRUE(Until([&] { return !host.system.installed.empty(); }));
}

TEST_F(UpdaterTest, TheChannelIsReadAgainAfterAChangeWhileItWasRead)
{
    web.Put("release", V420);
    web.Put("test", V500);
    host.updater.Look();
    host.updater.SetChannel(true);
    EXPECT_TRUE(Until([&] { return host.updater.View().button == L"Update"; }));
    EXPECT_NE(host.updater.View().text.find(L"5.0.0"), std::wstring::npos);
    EXPECT_NE(host.updater.View().text.find(L"first update the clients"), std::wstring::npos);
    EXPECT_EQ(host.store.Read(L"channel"), L"test");
}

TEST_F(UpdaterTest, NothingIsReadWhenItIsTurnedOff)
{
    web.Put("release", V420);
    host.store.texts[L"updates"] = L"0";
    host.updater.Look();
    EXPECT_TRUE(host.system.waiting.empty());
    EXPECT_EQ(host.updater.View().button, L"");
}

TEST_F(UpdaterTest, WhoCannotInstallOpensThePage)
{
    web.Put("release", V420);
    second.updater.Look();
    second.Pump();
    EXPECT_EQ(second.updater.View().button, L"Download...");
    second.updater.Press();
    EXPECT_EQ(second.system.opened, PageUrl(V420));
}

TEST_F(UpdaterTest, TheClientsGetTheChannelOfTheHost)
{
    web.Put("release", V410);
    web.Put("test", V420);
    host.StartAsHost(master);
    first.StartAsClient(master, 1);
    ASSERT_TRUE(Until([&] { return Knows(1, V410); }));
    host.updater.SetChannel(true);
    EXPECT_TRUE(Until([&] { return first.store.Read(L"channel") == L"test"; })) << "it is connected";
    second.StartAsClient(master, 2);
    EXPECT_TRUE(Until([&] { return second.store.Read(L"channel") == L"test"; })) << "it came later";
    EXPECT_TRUE(Until([&] { return first.updater.View().button == L"Update"; }));
    EXPECT_TRUE(first.system.installed.empty()) << "nobody has pressed Update";
}

TEST_F(UpdaterTest, UpdatesTheClientsThatCan)
{
    web.Put("release", V420);
    ConnectBoth();
    host.updater.Look();
    ASSERT_TRUE(Until([&] { return host.updater.View().clientsEnabled; }));
    EXPECT_EQ(Row(1), UpdateState::Ready);
    EXPECT_EQ(Row(2), UpdateState::ByHand);
    host.updater.UpdateClients();
    EXPECT_FALSE(host.updater.View().clientsEnabled);
    EXPECT_TRUE(Until([&] { return !first.system.installed.empty(); }));
    EXPECT_TRUE(second.system.installed.empty());
    EXPECT_TRUE(host.system.installed.empty());
    first.bridge.Stop();
    EXPECT_TRUE(Until([&] { return !host.updater.View().clients; })) << "the other one is updated by hand";
}

// The host has read the channel an hour ago, and since then somebody has published another version.
TEST_F(UpdaterTest, TheClientsGetWhatTheChannelHasNow)
{
    web.Put("release", V420);
    ConnectBoth();
    host.updater.Look();
    ASSERT_TRUE(Until([&] { return host.updater.View().clientsEnabled; }));
    web.Put("release", 0x04020001);
    host.updater.UpdateClients();
    EXPECT_TRUE(Until([&] { return host.updater.View().text.find(L"4.2.1") != std::wstring::npos; }));
    EXPECT_TRUE(Until([&] { return host.updater.View().clientsEnabled; }));
    EXPECT_TRUE(first.system.installed.empty()) << "nobody has seen this version yet";
    host.updater.UpdateClients();
    EXPECT_TRUE(Until([&] { return !first.system.installed.empty(); }));
    EXPECT_EQ(first.system.installed, std::vector<std::string>{"InputHop.msi of 4.2.1"});
}

// Every change of the settings looks again.
TEST_F(UpdaterTest, TurningTheCheckOffDoesNotStopAnUpdate)
{
    web.Put("release", V420);
    host.updater.Look();
    host.system.Deliver();
    host.updater.Press();
    host.system.Deliver(); // The channel once more. Now the package is on its way.
    Settings settings = LoadSettings(host.store);
    settings.checkUpdates = false;
    SaveSettings(host.store, settings);
    host.updater.Look();
    host.system.Deliver();
    EXPECT_EQ(host.system.installed.size(), 1u);
}

TEST_F(UpdaterTest, AnAnswerAfterTurningTheCheckOffIsIgnored)
{
    web.Put("release", V420);
    host.updater.Look();
    Settings settings = LoadSettings(host.store);
    settings.checkUpdates = false;
    SaveSettings(host.store, settings);
    host.updater.Look();
    host.system.Deliver();
    EXPECT_TRUE(host.updater.View().text.empty());
}

TEST_F(UpdaterTest, AClientThatFailsCanTryAgain)
{
    web.Put("release", V420);
    first.system.works = false;
    ConnectBoth();
    host.updater.Look();
    ASSERT_TRUE(Until([&] { return host.updater.View().clientsEnabled; }));
    host.updater.UpdateClients();
    EXPECT_TRUE(Until([&] { return Row(1) == UpdateState::Failed; }));
    EXPECT_EQ(first.status.Last(), Status::Connected);
    EXPECT_EQ(first.store.Read(Updater::Updating), L"");
    first.system.works = true;
    host.updater.UpdateClients();
    EXPECT_TRUE(Until([&] { return !first.system.installed.empty(); }));
    EXPECT_EQ(first.store.Read(Updater::Updating), L"4.2.0");
}

// The file of the channel may be another one than the host has: a bad version was taken back, or GitHub has given an old one.
TEST_F(UpdaterTest, InstallsOnlyTheVersionThatWasClicked)
{
    web.Put("release", V420);
    host.updater.Look();
    host.Pump();
    web.Put("release", V500);
    host.updater.Press();
    EXPECT_TRUE(Until([&] { return host.updater.View().enabled; }));
    EXPECT_TRUE(host.system.installed.empty());
    EXPECT_NE(host.updater.View().text.find(L"5.0.0 is available"), std::wstring::npos);
    EXPECT_TRUE(host.updater.View().newProtocol);

    FakeGitHub old;
    old.Put("release", V410);
    Updated third{port, old, V410};
    host.StartAsHost(master);
    third.StartAsClient(master, 3);
    ASSERT_TRUE(Until([&] { third.Pump(); return host.updater.View().clientsEnabled; }));
    host.updater.UpdateClients();
    EXPECT_TRUE(Until([&] { third.Pump(); return Row(3) == UpdateState::Failed; }));
    EXPECT_TRUE(third.system.installed.empty());
}

TEST_F(UpdaterTest, AnotherChannelDuringADownload)
{
    web.Put("release", V420);
    web.Put("test", V500);
    host.updater.Look();
    host.Pump();
    host.updater.Press();
    host.system.Deliver(); // The channel. Now it waits for the package.
    host.updater.SetChannel(true);
    EXPECT_TRUE(Until([&] { return host.updater.View().enabled; }));
    EXPECT_TRUE(host.system.installed.empty());
    EXPECT_NE(host.updater.View().text.find(L"5.0.0 is available"), std::wstring::npos);
}

// On Windows nobody waits for the new version: the next start finds out what has happened.
TEST_F(UpdaterTest, TheNextStartKnowsWhetherItHasWorked)
{
    web.Put("release", V420);
    FakeStore store;
    const auto start = [&](Version own)
    { return std::make_unique<Updater>(host.bridge, store, host.system, [] {}, own, web.publicKey); };
    store.texts[Updater::Updating] = L"4.2.0";
    auto updater = start(V410);
    EXPECT_EQ(store.Read(Updater::Updating), L"");
    updater->Look();
    host.system.Deliver();
    EXPECT_NE(updater->View().text.find(L"did not work"), std::wstring::npos);
    EXPECT_TRUE(updater->View().enabled);
    web.Put("release", 0x04020001);
    updater->Look();
    host.system.Deliver();
    EXPECT_NE(updater->View().text.find(L"4.2.1 is available"), std::wstring::npos);

    store.texts[Updater::Updating] = L"4.2.0";
    updater = start(V420);
    EXPECT_EQ(store.Read(Updater::Updating), L"4.2.0") << "on a Mac the version before still waits";
    updater->Works();
    EXPECT_EQ(store.Read(Updater::Updating), L"");
}

TEST_F(UpdaterTest, AClientWithoutInternetSaysSo)
{
    FakeGitHub nothing;
    Updated third{port, nothing, V410};
    web.Put("release", V420);
    host.StartAsHost(master);
    third.StartAsClient(master, 3);
    host.updater.Look();
    ASSERT_TRUE(Until([&] { third.Pump(); return host.updater.View().clientsEnabled; }));
    host.updater.UpdateClients();
    EXPECT_TRUE(Until([&] { third.Pump(); return Row(3) == UpdateState::Failed; }));
}

TEST_F(UpdaterTest, AClientOfVersion400IsUpdatedByHand)
{
    web.Put("release", V420);
    Computer old{port};
    host.StartAsHost(master);
    old.StartAsClient(master, 4);
    host.updater.Look();
    EXPECT_TRUE(Until(
        [&]
        {
            const auto clients = host.bridge.Host().Clients();
            return clients.size() == 1 && clients[0].update == UpdateState::ByHand && !clients[0].version;
        }));
    EXPECT_EQ(host.updater.View().button, L"Update");
}
}
