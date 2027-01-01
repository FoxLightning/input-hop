#include "WindowsUpdates.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

namespace
{
namespace fs = std::filesystem;

// msiexec refuses the file at once, without a window. The program has to start all the same.
TEST(WindowsUpdatesTest, TheProgramStartsAlsoAfterAFailure)
{
    const fs::path folder = fs::temp_directory_path() / L"InputHop \x0416 & %PATH% ^ !x! 'test'";
    const fs::path exe = folder / L"InputHop (1).exe", msi = folder / L"InputHop.msi";
    const fs::path started = fs::temp_directory_path() / L"InputHopTest.started";
    fs::remove_all(folder);
    fs::remove(started);
    fs::create_directories(folder);
    std::ofstream(msi) << "not an installer";
    wchar_t system[MAX_PATH];
    GetSystemDirectoryW(system, MAX_PATH);
    fs::copy_file(fs::path(system) / L"cmd.exe", exe);

    SetEnvironmentVariableW(L"INPUTHOP_STARTED", started.c_str());
    const HANDLE installer = PrepareInstall(msi, exe, L"/d /c mkdir \"%INPUTHOP_STARTED%\"");
    ASSERT_TRUE(installer);
    Sleep(1000);
    EXPECT_FALSE(fs::exists(started)) << "it waits for ResumeThread";
    ResumeThread(installer);
    CloseHandle(installer);
    for (int i = 0; i < 200 && !fs::exists(started); ++i) Sleep(100);
    EXPECT_TRUE(fs::exists(started));
    Sleep(500); // The copy of cmd.exe is still ending.
    fs::remove_all(folder);
    fs::remove(started);
}
}
