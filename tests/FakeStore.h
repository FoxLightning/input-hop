#pragma once
#include <map>
#include <string>

#include "Settings.h"

// Keeps the settings only for one test.
class FakeStore final : public SettingsStore
{
public:
    std::map<std::wstring, std::wstring> texts;
    int writes = 0;

    [[nodiscard]] std::wstring Read(const wchar_t* name) const override
    {
        const auto found = texts.find(name);
        return found == texts.end() ? L"" : found->second;
    }
    void Write(const wchar_t* name, const std::wstring& text) override
    {
        texts[name] = text;
        ++writes;
    }
};
