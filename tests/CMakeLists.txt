include(FetchContent)
FetchContent_Declare(googletest
    URL https://github.com/google/googletest/releases/download/v1.18.0/googletest-1.18.0.tar.gz
    URL_HASH SHA256=6e3191c1455468b3fc35a417fb565c1c5071aee1b7e7f85e30cf48a98d37d8b5
    DOWNLOAD_EXTRACT_TIMESTAMP OFF
    SYSTEM)
set(INSTALL_GTEST OFF)
FetchContent_MakeAvailable(googletest)

add_executable(InputHopTests
    BridgeTest.cpp ClientListTest.cpp CopyRouterTest.cpp CryptoTest.cpp FileListTest.cpp GuestInputTest.cpp HostInputTest.cpp
    HostServerTest.cpp LinkTest.cpp NetTest.cpp ReleaseTest.cpp ScreenTest.cpp SettingsTest.cpp SharedClipboardTest.cpp
    SpeedTest.cpp TextsTest.cpp TransferTest.cpp UpdaterTest.cpp)
if(WIN32)
    target_sources(InputHopTests PRIVATE HookedInputTest.cpp WindowsDesktopTest.cpp WindowsKeysTest.cpp WindowsPromiseTest.cpp
        WindowsUpdatesTest.cpp)
elseif(APPLE)
    target_sources(InputHopTests PRIVATE MacClipboardTest.mm MacDesktopTest.mm)
else()
    target_sources(InputHopTests PRIVATE LinuxBarriersTest.cpp LinuxCopiedDataTest.cpp LinuxFileMountTest.cpp LinuxInputTest.cpp
        LinuxKeysTest.cpp LinuxRowTest.cpp LinuxUpdatesTest.cpp
        ../src/linux/ComputerRow.cpp ../src/linux/Installation.cpp ../src/linux/LinuxUpdates.cpp)
    # The desktop's end of the connection: the tests play the desktop themselves.
    pkg_check_modules(LIBEIS REQUIRED IMPORTED_TARGET libeis-1.0)
    target_link_libraries(InputHopTests PRIVATE PkgConfig::LIBEIS Qt6::Network Qt6::Widgets)
    # It installs itself, into a folder of the test.
    add_dependencies(InputHopTests InputHop)
    target_compile_definitions(InputHopTests PRIVATE INPUTHOP_PROGRAM="$<TARGET_FILE:InputHop>")
endif()
target_link_libraries(InputHopTests PRIVATE InputHopCore GTest::gmock_main)

if(INPUTHOP_ASAN AND WIN32)
    add_custom_command(TARGET InputHopTests POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${INPUTHOP_ASAN_DLL}" "$<TARGET_FILE_DIR:InputHopTests>" VERBATIM)
endif()

set(testProperties TIMEOUT 30)
if(INPUTHOP_COVERAGE)
    list(APPEND testProperties ENVIRONMENT "LLVM_PROFILE_FILE=${INPUTHOP_PROFILE_FILE}")
endif()

include(GoogleTest)
if(CMAKE_CROSSCOMPILING)
    # The program for Windows does not run here, so ask it for its tests only when they are run.
    set(CMAKE_GTEST_DISCOVER_TESTS_DISCOVERY_MODE PRE_TEST)
endif()
gtest_discover_tests(InputHopTests DISCOVERY_TIMEOUT 30 PROPERTIES ${testProperties})
