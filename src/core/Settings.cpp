#include "Settings.h"

#include <algorithm>
#include <cwchar>

#include "Crypto.h"
#include "System.h"

namespace
{
// People have settings under these names: a renamed one is lost.
constexpr const wchar_t* Role = L"role";
constexpr const wchar_t* SideNumber = L"side";
constexpr const wchar_t* Code = L"code";
constexpr const wchar_t* Address = L"address";
constexpr const wchar_t* Speed = L"speed";
constexpr const wchar_t* Id = L"id";
constexpr const wchar_t* Updates = L"updates";
constexpr const wchar_t* ChannelName = L"channel";
constexpr const wchar_t *ClipboardName = L"clipboard", *TextAheadName = L"textAhead";
constexpr const wchar_t *LimitGigabytes = L"limitGb", *LimitFiles = L"limitFiles";
constexpr const wchar_t *KeepName = L"keepMinutes", *LeaveFreeName = L"leaveFreeGb";

int ParseNumber(const std::wstring& text, int otherwise, int min, int max)
{
    wchar_t* end = nullptr;
    const long number = std::wcstol(text.c_str(), &end, 10);
    return end == text.c_str() ? otherwise : static_cast<int>(std::clamp<long>(number, min, max));
}
}

Settings LoadSettings(const SettingsStore& store)
{
    Settings s;
    s.isHost = store.Read(Role) != L"guest";
    s.side = static_cast<Side>(ParseNumber(store.Read(SideNumber), 0, 0, static_cast<int>(Side::Bottom)));
    s.code = store.Read(Code);
    s.address = store.Read(Address);
    s.speedPercent = ParseSpeed(store.Read(Speed), s.speedPercent);
    if (!FromHex(store.Read(Id), s.id.data(), s.id.size())) RandomBytes(s.id.data(), s.id.size());
    s.checkUpdates = store.Read(Updates) != L"0";
    s.testChannel = store.Read(ChannelName) == L"test";
    s.shareClipboard = store.Read(ClipboardName) != L"0";
    s.textAhead = store.Read(TextAheadName) == L"1";
    s.limits.gigabytes = ParseLimitGigabytes(store.Read(LimitGigabytes), s.limits.gigabytes);
    s.limits.files = ParseLimitFiles(store.Read(LimitFiles), s.limits.files);
    s.keepMinutes = ParseKeepMinutes(store.Read(KeepName), s.keepMinutes);
    s.leaveFreeGb = ParseLeaveFree(store.Read(LeaveFreeName), s.leaveFreeGb);
    return s;
}

void SaveSettings(SettingsStore& store, const Settings& settings)
{
    store.Write(Role, settings.isHost ? L"host" : L"guest");
    store.Write(SideNumber, std::to_wstring(static_cast<int>(settings.side)));
    store.Write(Code, settings.code);
    store.Write(Address, settings.address);
    store.Write(Speed, std::to_wstring(settings.speedPercent));
    store.Write(Id, ToHex(settings.id.data(), settings.id.size()));
    store.Write(Updates, settings.checkUpdates ? L"1" : L"0");
    store.Write(ChannelName, settings.testChannel ? L"test" : L"release");
    store.Write(ClipboardName, settings.shareClipboard ? L"1" : L"0");
    store.Write(TextAheadName, settings.textAhead ? L"1" : L"0");
    store.Write(LimitGigabytes, std::to_wstring(settings.limits.gigabytes));
    store.Write(LimitFiles, std::to_wstring(settings.limits.files));
    store.Write(KeepName, std::to_wstring(settings.keepMinutes));
    store.Write(LeaveFreeName, std::to_wstring(settings.leaveFreeGb));
}

std::wstring ToHex(const uint8_t* data, size_t size)
{
    std::wstring out;
    for (size_t i = 0; i < size; ++i)
    {
        out += L"0123456789abcdef"[data[i] >> 4];
        out += L"0123456789abcdef"[data[i] & 15];
    }
    return out;
}

bool FromHex(const std::wstring& text, uint8_t* out, size_t size)
{
    if (text.size() != size * 2) return false;
    for (size_t i = 0; i < text.size(); ++i)
    {
        const wchar_t c = text[i];
        const bool digit = c >= L'0' && c <= L'9';
        if (!digit && (c < L'a' || c > L'f')) return false;
        const auto half = static_cast<uint8_t>(digit ? c - L'0' : c - L'a' + 10);
        out[i / 2] = static_cast<uint8_t>(i % 2 ? out[i / 2] | half : half << 4);
    }
    return true;
}

std::string CleanName(const std::string& name)
{
    std::string out;
    for (const char c : name)
        if (static_cast<uint8_t>(c) >= 0x20 && c != 0x7F) out += c;
    if (out.size() <= MaxNameSize) return out;
    // Not in the middle of a letter: its later bytes are 10xxxxxx.
    size_t end = MaxNameSize;
    while (end && (static_cast<uint8_t>(out[end]) & 0xC0) == 0x80) --end;
    return out.substr(0, end);
}

int ParseSpeed(const std::wstring& text, int old) { return ParseNumber(text, old, 10, 500); }

int ParseLimitGigabytes(const std::wstring& text, int old) { return ParseNumber(text, old, 1, LargestLimits.gigabytes); }

int ParseLimitFiles(const std::wstring& text, int old) { return ParseNumber(text, old, 1, LargestLimits.files); }

int ParseRate(const std::wstring& text, int old) { return ParseNumber(text, old, 30, 1000); }

int ParseKeepMinutes(const std::wstring& text, int old) { return ParseNumber(text, old, 0, 24 * 60); }

// Not 0: a system gets into trouble on a disk that is full.
int ParseLeaveFree(const std::wstring& text, int old) { return ParseNumber(text, old, 1, 1000); }

Missing FindMissing(const Settings& settings)
{
    if (NormalizePairingCode(settings.code).empty()) return Missing::Code;
    if (!settings.isHost && settings.address.empty()) return Missing::Address;
    return Missing::Nothing;
}
