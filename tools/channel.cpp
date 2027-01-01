// Makes and signs the files of the channels, for ./build.sh publish and promote. The secret key comes from the standard input:
// other programs can see the arguments.
//   channel key                         prints the public key for src/core/Release.cpp
//   channel build VERSION FILE...       the file that stays with a release: the version and the hashes of these files
//   channel test|release VERSION BUILD OLD  the file of a channel, made from that one. OLD: what the channel has now
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>

#include "Release.h"
#include "Settings.h"

namespace
{
[[noreturn]] void Fail(const std::string& why)
{
    std::cerr << why << '\n';
    std::exit(1);
}

std::string ReadFile(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    std::string data{std::istreambuf_iterator(file), {}};
    if (!file || data.empty()) Fail("Cannot read " + path);
    return data;
}

std::string Hex(const Key256& data)
{
    const std::wstring hex = ToHex(data.data(), data.size());
    return {hex.begin(), hex.end()};
}
}

int main(int argc, char** argv)
{
    const std::string what = argc > 1 ? argv[1] : "", version = argc > 2 ? argv[2] : "";
    std::string hex;
    Key256 seed{}, publicKey{};
    std::array<uint8_t, 64> secretKey{};
    std::cin >> hex;
    if (!FromHex({hex.begin(), hex.end()}, seed.data(), seed.size())) Fail("No secret key.");
    crypto_eddsa_key_pair(secretKey.data(), publicKey.data(), seed.data());
    if (what == "key") return std::cout << Hex(publicKey) << '\n', 0;
    if (publicKey != PublicKey()) Fail("This is not the key in src/core/Release.cpp: no app would take the update.");
    const bool isBuild = what == "build";
    if (argc < (isBuild ? 4 : 5) || ToText(ParseVersion(version)) != version) Fail("Wrong arguments.");

    auto issue = static_cast<uint64_t>(std::time(nullptr));
    // Nothing is known of the very first file, which is empty.
    if (const auto old = isBuild ? std::nullopt : ReadRelease(ReadFile(argv[4]), what, "", publicKey))
    {
        // Also if the clock was wrong the last time: the apps ignore a smaller number.
        issue = std::max(issue, old->issue + 1);
        if (Major(ParseVersion(version)) < Major(old->version))
            std::cerr << "Careful: clients that have " << ToText(old->version)
                      << " already do not connect to a host with " << version
                      << ".\nThey can only be updated at their own mouse. A repaired version with a higher number is better.\n";
    }
    std::string json = "{\"channel\":\"" + what + "\",\"issue\":" + std::to_string(issue) + ",\"version\":\"" + version + '"';
    if (isBuild)
    {
        for (int i = 3; i < argc; ++i)
        {
            const std::string path = argv[i];
            json += ",\"" + path.substr(path.rfind('/') + 1) + "\":\"" + Hex(HashOf(ReadFile(path))) + '"';
        }
        json += "}\n";
    }
    else
    {
        // Only hashes that were signed here: what lies on GitHub now may be something else.
        const std::string build = ReadFile(argv[3]), start = ",\"version\":\"" + version + '"';
        const auto release = ReadRelease(build, "build", "", publicKey);
        if (!release || release->version != ParseVersion(version)) Fail("This is not the signed file of " + version + '.');
        json += build.substr(build.find(start) + start.size());
    }
    const std::string file = SignRelease(json, secretKey);
    if (!ReadRelease(file, what, "", publicKey)) Fail("The app would not understand this file.");
    std::cout << file;
}
