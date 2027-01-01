#include "Release.h"

#include <charconv>

#include "Settings.h"

namespace
{
constexpr std::string_view SignatureStart = "{\"signature\":\"", SignatureEnd = "\",\n";
constexpr size_t SignatureSize = 64;

const uint8_t* Bytes(std::string_view text) { return reinterpret_cast<const uint8_t*>(text.data()); }

template <size_t Size>
bool ReadHex(std::string_view text, std::array<uint8_t, Size>& out)
{
    return FromHex(std::wstring(text.begin(), text.end()), out.data(), Size);
}

// Not a whole JSON reader: only for a file that the owner has signed, so build.sh has written it, without spaces.
std::string_view Field(std::string_view json, std::string_view name)
{
    const std::string start = '"' + std::string(name) + "\":";
    const size_t at = json.find(start);
    if (at == std::string_view::npos) return {};
    json.remove_prefix(at + start.size());
    const bool quoted = json.starts_with('"');
    if (quoted) json.remove_prefix(1);
    return json.substr(0, json.find_first_of(quoted ? "\"" : ",}"));
}
}

Version ParseVersion(std::string_view text)
{
    uint32_t parts[3]{};
    const char *p = text.data(), *const end = p + text.size();
    for (int i = 0; i < 3; ++i)
    {
        if (i && (p == end || *p++ != '.')) return 0;
        const auto [next, error] = std::from_chars(p, end, parts[i]);
        if (error != std::errc{}) return 0;
        p = next;
    }
    if (p != end || parts[0] > 255 || parts[1] > 255 || parts[2] > 65535) return 0;
    return parts[0] << 24 | parts[1] << 16 | parts[2];
}

std::string ToText(Version v)
{
    return std::to_string(Major(v)) + '.' + std::to_string(v >> 16 & 255) + '.' + std::to_string(v & 65535);
}

Key256 PublicKey()
{
    Key256 key{};
    ReadHex("8a31a9ebbec642379525412a85376b1c2ed164fb90387902701b3e6b4185bb72", key);
    return key;
}

std::optional<Release> ReadRelease(const std::string& file, std::string_view channel, std::string_view package,
                                   const Key256& publicKey)
{
    constexpr size_t SignedAt = SignatureStart.size() + SignatureSize * 2 + SignatureEnd.size();
    const std::string_view text = file;
    if (text.size() > MaxChannelFile || text.size() < SignedAt || !text.starts_with(SignatureStart)) return {};
    if (!text.substr(0, SignedAt).ends_with(SignatureEnd)) return {};
    const std::string_view json = text.substr(SignedAt);
    std::array<uint8_t, SignatureSize> signature{};
    if (!ReadHex(text.substr(SignatureStart.size(), SignatureSize * 2), signature)
        || crypto_eddsa_check(signature.data(), publicKey.data(), Bytes(json), json.size()) != 0)
        return {};

    Release out;
    const std::string_view issue = Field(json, "issue");
    std::from_chars(issue.data(), issue.data() + issue.size(), out.issue);
    out.version = ParseVersion(Field(json, "version"));
    ReadHex(Field(json, package), out.hash);
    if (Field(json, "channel") != channel || !out.version) return {};
    return out;
}

std::string SignRelease(const std::string& json, const std::array<uint8_t, 64>& secretKey)
{
    // The signature becomes the first field. Signed is everything after the first line.
    const std::string rest = json.substr(1);
    std::array<uint8_t, SignatureSize> signature{};
    crypto_eddsa_sign(signature.data(), secretKey.data(), Bytes(rest), rest.size());
    const std::wstring hex = ToHex(signature.data(), signature.size());
    return std::string(SignatureStart) + std::string(hex.begin(), hex.end()) + std::string(SignatureEnd) + rest;
}

Key256 HashOf(const std::string& data)
{
    Key256 out{};
    crypto_blake2b(out.data(), out.size(), Bytes(data), data.size());
    return out;
}

std::string ChannelUrl(std::string_view channel)
{
    return "https://raw.githubusercontent.com/FoxLightning/input-hop/updates/" + std::string(channel) + ".json";
}

std::string PackageUrl(Version version, std::string_view package)
{
    return "https://github.com/FoxLightning/input-hop/releases/download/v" + ToText(version) + '/' + std::string(package);
}

std::string PageUrl(Version version) { return "https://github.com/FoxLightning/input-hop/releases/tag/v" + ToText(version); }
