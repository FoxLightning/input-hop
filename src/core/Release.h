#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "Crypto.h"

// X.Y.Z as one number, one byte each for X and Y: the bigger one is newer, and 0 is none.
using Version = uint32_t;
constexpr uint32_t Major(Version v) { return v >> 24; }
Version ParseVersion(std::string_view text);
std::string ToText(Version version);
// The same file goes from the test channel into the release channel, so a version itself does not know it. released: what the
// release channel has, or 0 if it is not known.
constexpr bool IsTest(Version version, Version released) { return released && version > released; }

// What a channel offers: the files test.json and release.json in the branch "updates".
struct Release
{
    uint64_t issue = 0; // Grows with every change of the channel: when it was made, in seconds.
    Version version = 0;
    Key256 hash{}; // Of the file for this system.
};
constexpr size_t MaxChannelFile = 4096;
// The key that belongs to the secret one of the owner.
Key256 PublicKey();
// package: the name of the file for this system. None if the owner has not signed it or it is for another channel.
std::optional<Release> ReadRelease(const std::string& file, std::string_view channel, std::string_view package,
                                   const Key256& publicKey);
// The other way round, for tools/channel.cpp and the tests: a file with this JSON, which begins with {"channel":
std::string SignRelease(const std::string& json, const std::array<uint8_t, 64>& secretKey);
Key256 HashOf(const std::string& data);

std::string ChannelUrl(std::string_view channel);
std::string PackageUrl(Version version, std::string_view package);
// For people.
std::string PageUrl(Version version);
