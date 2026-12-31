cmake_minimum_required(VERSION 3.20)

if(IS_ABSOLUTE "${CMAKE_CXX_COMPILER}" AND NOT EXISTS "${CMAKE_CXX_COMPILER}")
    message(FATAL_ERROR "No compiler at ${CMAKE_CXX_COMPILER}. Set LLVM_ROOT to the folder with LLVM 23 or newer.")
endif()

project(InputHop LANGUAGES C CXX)
if(WIN32)
    enable_language(RC)
elseif(APPLE)
    enable_language(OBJCXX)
endif()

# The clang that comes with Visual Studio is older and is easy to pick up by accident.
if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 23)
    message(FATAL_ERROR "Clang 23 or newer is needed, this is ${CMAKE_CXX_COMPILER_VERSION}: ${CMAKE_CXX_COMPILER}")
endif()

option(INPUTHOP_ASAN "Build with AddressSanitizer (clang only)" OFF)
option(INPUTHOP_COVERAGE "Measure test coverage (clang only)" OFF)
option(INPUTHOP_TESTS "Build the tests. Downloads GoogleTest" OFF)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(INPUTHOP_ASAN)
    include(cmake/Asan.cmake)
endif()
if(INPUTHOP_COVERAGE)
    include(cmake/Coverage.cmake)
endif()

add_library(monocypher STATIC third_party/monocypher/monocypher.c)
target_include_directories(monocypher SYSTEM PUBLIC third_party/monocypher)

# Everything except the window, so that the tests can link it. src/core must not include system headers.
add_library(InputHopCore STATIC
    src/core/Bridge.cpp src/core/ClientList.cpp src/core/Crypto.cpp src/core/GuestInput.cpp src/core/HostInput.cpp
    src/core/HostServer.cpp src/core/Link.cpp src/core/Settings.cpp src/core/Texts.cpp)
target_include_directories(InputHopCore PUBLIC src/core)
target_link_libraries(InputHopCore PUBLIC monocypher)
if(MSVC)
    target_compile_options(InputHopCore PUBLIC $<$<COMPILE_LANGUAGE:CXX>:/W4> $<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
else()
    target_compile_options(InputHopCore PUBLIC -Wall -Wextra)
endif()

if(WIN32)
    target_sources(InputHopCore PRIVATE
        src/win/Net.cpp src/win/System.cpp src/win/WindowsCapture.cpp src/win/WindowsDesktop.cpp src/win/WindowsKeys.cpp)
    target_include_directories(InputHopCore PUBLIC src/win)
    target_compile_definitions(InputHopCore PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    target_link_libraries(InputHopCore PUBLIC ws2_32 bcrypt winmm user32 advapi32)

    add_executable(InputHop WIN32 src/win/main.cpp res/app.rc)
    target_link_libraries(InputHop PRIVATE InputHopCore iphlpapi comctl32 shell32 ole32 gdi32 uuid)
    if(MSVC)
        set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT InputHop)
        target_link_options(InputHop PRIVATE /MANIFEST:NO)
    else()
        target_link_options(InputHop PRIVATE -static -municode -s)
    endif()
else()
    find_package(Threads REQUIRED)
    target_sources(InputHopCore PRIVATE src/posix/Net.cpp src/posix/System.cpp)
    target_link_libraries(InputHopCore PUBLIC Threads::Threads)
    if(APPLE)
        # Only for the tests. The app itself is made by mac/build.sh.
        target_sources(InputHopCore PRIVATE src/mac/MacDesktop.mm src/mac/MacKeys.cpp)
        target_include_directories(InputHopCore PUBLIC src/mac)
        target_compile_options(InputHopCore PUBLIC $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
        target_link_libraries(InputHopCore PUBLIC "-framework AppKit" "-framework ApplicationServices"
            "-framework Carbon" "-framework IOKit")
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(LIBEI REQUIRED IMPORTED_TARGET libei-1.0)
        target_sources(InputHopCore PRIVATE
            src/linux/Barriers.cpp src/linux/CapturedInput.cpp src/linux/LinuxDesktop.cpp src/linux/LinuxKeys.cpp)
        target_include_directories(InputHopCore PUBLIC src/linux)
        target_link_libraries(InputHopCore PUBLIC PkgConfig::LIBEI)

        find_package(Qt6 6.4 REQUIRED COMPONENTS DBus Widgets)
        add_executable(InputHop
            src/linux/ClientTable.cpp src/linux/LinuxCapture.cpp src/linux/main.cpp src/linux/PortalSession.cpp
            src/linux/RemoteControl.cpp)
        set_target_properties(InputHop PROPERTIES AUTOMOC ON)
        target_link_libraries(InputHop PRIVATE InputHopCore Qt6::DBus Qt6::Widgets)
        qt_add_resources(InputHop icon PREFIX "/" FILES linux/io.github.eamirus.inputhop.png)
        include(GNUInstallDirs)
        # With the whole path: the portals do not accept the file if they cannot find the program.
        configure_file(linux/io.github.eamirus.inputhop.desktop.in io.github.eamirus.inputhop.desktop @ONLY)
        install(TARGETS InputHop)
        install(FILES "${PROJECT_BINARY_DIR}/io.github.eamirus.inputhop.desktop"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
        install(FILES linux/io.github.eamirus.inputhop.png
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps")
    endif()
endif()

if(INPUTHOP_TESTS)
    enable_testing()
    add_subdirectory(tests)
    if(INPUTHOP_COVERAGE)
        inputhop_add_coverage_targets()
    endif()
endif()

include(cmake/ClangTools.cmake)
