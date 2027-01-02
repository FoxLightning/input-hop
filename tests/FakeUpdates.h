#pragma once
#include <array>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "Updater.h"

// The files on GitHub, signed with a key of the test.
class FakeGitHub
{
public:
    FakeGitHub()
    {
        Key256 seed{1, 2, 3};
        crypto_eddsa_key_pair(m_secretKey.data(), publicKey.data(), seed.data());
    }
    void Put(const std::string& channel, Version version)
    {
        const std::string package = "InputHop.msi of " + ToText(version);
        const Key256 hash = HashOf(package);
        const std::wstring hex = ToHex(hash.data(), hash.size());
        files[PackageUrl(version, "InputHop.msi")] = package;
        const std::string start = "{\"channel\":\"" + channel + "\",\"issue\":" + std::to_string(++m_issue);
        files[ChannelUrl(channel)] = Sign(start + ",\"version\":\"" + ToText(version) + "\",\"InputHop.msi\":\""
                                          + std::string(hex.begin(), hex.end()) + "\"}");
    }
    std::string Sign(const std::string& json) const { return SignRelease(json, m_secretKey); }

    std::map<std::string, std::string> files;
    Key256 publicKey{};

private:
    std::array<uint8_t, 64> m_secretKey{};
    int m_issue = 0;
};

// Downloads only in Deliver, and writes down what it would install.
class FakeUpdates final : public UpdateSystem
{
public:
    FakeUpdates(const FakeGitHub& web, bool canInstall) : m_web(web), m_canInstall(canInstall) {}

    std::vector<std::pair<std::string, std::function<void(std::string)>>> waiting;
    std::vector<std::string> installed;
    std::string opened;
    bool works = true;

    void Deliver()
    {
        for (const auto& [url, done] : std::exchange(waiting, {}))
        {
            const auto file = m_web.files.find(url);
            done(file == m_web.files.end() ? "" : file->second);
        }
    }
    [[nodiscard]] std::string Package() const override { return "InputHop.msi"; }
    [[nodiscard]] bool CanInstall() const override { return m_canInstall; }
    void Fetch(const std::string& url, std::function<void(std::string)> done) override
    {
        waiting.emplace_back(url, std::move(done));
    }
    bool Install(const std::string& package) override
    {
        if (works) installed.push_back(package);
        return works;
    }
    void Open(const std::string& url) override { opened = url; }

private:
    const FakeGitHub& m_web;
    bool m_canInstall;
};
