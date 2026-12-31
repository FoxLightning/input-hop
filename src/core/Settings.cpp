#include "Settings.h"

#include <algorithm>
#include <cwchar>

#include "Crypto.h"

namespace
{
// People have settings under these names: a renamed one is lost.
constexpr const wchar_t* Role = L"role";
constexpr const wchar_t* SideNumber = L"side";
constexpr const wchar_t* Code = L"code";
constexpr const wchar_t* Address = L"address";
constexpr const wchar_t* Speed = L"speed";
constexpr const wchar_t* Swap = L"ctrlAsCommand";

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
    s.swapCtrlAndWin = store.Read(Swap) == L"1";
    return s;
}

void SaveSettings(SettingsStore& store, const Settings& settings)
{
    store.Write(Role, settings.isHost ? L"host" : L"guest");
    store.Write(SideNumber, std::to_wstring(static_cast<int>(settings.side)));
    store.Write(Code, settings.code);
    store.Write(Address, settings.address);
    store.Write(Speed, std::to_wstring(settings.speedPercent));
    store.Write(Swap, settings.swapCtrlAndWin ? L"1" : L"0");
}

int ParseSpeed(const std::wstring& text, int old) { return ParseNumber(text, old, 10, 500); }

Missing FindMissing(const Settings& settings)
{
    if (NormalizePairingCode(settings.code).empty()) return Missing::Code;
    if (!settings.isHost && settings.address.empty()) return Missing::Address;
    return Missing::Nothing;
}
