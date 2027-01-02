cmake_minimum_required(VERSION 3.20)

if(IS_ABSOLUTE "${CMAKE_CXX_COMPILER}" AND NOT EXISTS "${CMAKE_CXX_COMPILER}")
    message(FATAL_ERROR "No compiler at ${CMAKE_CXX_COMPILER}. Set LLVM_ROOT to the folder with LLVM 23 or newer.")
endif()

# For the Mac, ignored elsewhere. mac/Info.plist.in gets the same number.
set(CMAKE_OSX_DEPLOYMENT_TARGET 13.0 CACHE STRING "The oldest macOS that can run the app")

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

file(STRINGS src/core/Version.h version REGEX "INPUTHOP_VERSION \"")
string(REGEX MATCH "[0-9.]+" version "${version}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS src/core/Version.h)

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
if(NOT MSVC)
    # Making the key from the code is slow on purpose. Without this it takes seconds in a debug build.
    target_compile_options(monocypher PRIVATE $<$<CONFIG:Debug>:-O2>)
endif()

# Everything except the window, so that the tests can link it. src/core must not include system headers.
add_library(InputHopCore STATIC
    src/core/Bridge.cpp src/core/ClientList.cpp src/core/Copy.cpp src/core/CopyRouter.cpp src/core/Crypto.cpp
    src/core/FileList.cpp src/core/GuestInput.cpp src/core/HostInput.cpp src/core/HostServer.cpp src/core/Link.cpp
    src/core/Release.cpp src/core/Session.cpp src/core/Settings.cpp src/core/SharedClipboard.cpp src/core/Speed.cpp
    src/core/Texts.cpp src/core/Transfer.cpp src/core/Updater.cpp)
target_include_directories(InputHopCore PUBLIC src/core)
target_link_libraries(InputHopCore PUBLIC monocypher)
if(MSVC)
    target_compile_options(InputHopCore PUBLIC $<$<COMPILE_LANGUAGE:CXX>:/W4> $<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
else()
    target_compile_options(InputHopCore PUBLIC -Wall -Wextra)
endif()

if(WIN32)
    target_sources(InputHopCore PRIVATE
        src/win/HookedInput.cpp src/win/Net.cpp src/win/System.cpp src/win/WindowsCapture.cpp src/win/WindowsClipboard.cpp
        src/win/WindowsDesktop.cpp src/win/WindowsKeys.cpp src/win/WindowsPromise.cpp src/win/WindowsUpdates.cpp)
    target_include_directories(InputHopCore PUBLIC src/win)
    target_compile_definitions(InputHopCore PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
        _WIN32_WINNT=0x0A00 WINVER=0x0A00)
    target_link_libraries(InputHopCore PUBLIC ws2_32 qwave delayimp bcrypt winmm user32 advapi32 shell32 winhttp ole32 uuid)
    # Otherwise InputHop would not start at all on a Windows without it. Prioritize looks whether it is there.
    target_link_options(InputHopCore INTERFACE /DELAYLOAD:qwave.dll)

    add_executable(InputHop WIN32 src/win/main.cpp res/app.rc)
    target_link_libraries(InputHop PRIVATE InputHopCore iphlpapi comctl32 gdi32)
    if(MSVC)
        set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT InputHop)
        target_link_options(InputHop PRIVATE /MANIFEST:NO)
    endif()
    # CMake sees only the headers that app.rc includes. Without this the exe keeps the old manifest and the old icon.
    set_source_files_properties(res/app.rc PROPERTIES OBJECT_DEPENDS
        "${PROJECT_SOURCE_DIR}/res/app.manifest;${PROJECT_SOURCE_DIR}/res/app.ico")
else()
    find_package(Threads REQUIRED)
    target_sources(InputHopCore PRIVATE src/posix/Net.cpp src/posix/System.cpp)
    target_link_libraries(InputHopCore PUBLIC Threads::Threads)
    if(APPLE)
        target_sources(InputHopCore PRIVATE src/mac/MacClipboard.mm src/mac/MacDesktop.mm src/mac/MacKeys.cpp)
        target_include_directories(InputHopCore PUBLIC src/mac)
        target_compile_options(InputHopCore PUBLIC $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
        target_link_libraries(InputHopCore PUBLIC "-framework AppKit" "-framework ApplicationServices"
            "-framework Carbon" "-framework IOKit")

        # A debug build is another app for macOS, with its own settings and its own Accessibility permission.
        # Otherwise every build would take the permission away from the installed InputHop.
        if(CMAKE_BUILD_TYPE STREQUAL "Debug")
            set(MACOSX_BUNDLE_BUNDLE_NAME "InputHop Dev")
            set(MACOSX_BUNDLE_GUI_IDENTIFIER io.github.foxlightning.inputhop.dev)
        else()
            set(MACOSX_BUNDLE_BUNDLE_NAME InputHop)
            set(MACOSX_BUNDLE_GUI_IDENTIFIER io.github.foxlightning.inputhop)
        endif()
        set(MACOSX_BUNDLE_BUNDLE_VERSION "${version}")
        add_executable(InputHop MACOSX_BUNDLE src/mac/main.mm src/mac/MacProgress.mm src/mac/MacUpdates.mm)
        target_link_libraries(InputHop PRIVATE InputHopCore "-framework ServiceManagement"
            "-framework SystemConfiguration")
        set_target_properties(InputHop PROPERTIES
            MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/mac/Info.plist.in"
            # A new Info.plist needs a new signature.
            LINK_DEPENDS "${PROJECT_BINARY_DIR}/InputHop.app/Contents/Info.plist")
        add_custom_command(TARGET InputHop POST_BUILD
            COMMAND codesign --force --sign - "$<TARGET_BUNDLE_DIR:InputHop>" VERBATIM)
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(LIBEI REQUIRED IMPORTED_TARGET libei-1.0)
        pkg_check_modules(FUSE REQUIRED IMPORTED_TARGET fuse3>=3.17)
        # The clipboard for a program without the focus. The code for the protocol is made from its description.
        pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
        pkg_check_modules(WAYLAND_SCANNER REQUIRED wayland-scanner)
        # The first one with ext-data-control.
        pkg_check_modules(WAYLAND_PROTOCOLS REQUIRED wayland-protocols>=1.39)
        pkg_get_variable(waylandScanner wayland-scanner wayland_scanner)
        pkg_get_variable(waylandProtocols wayland-protocols pkgdatadir)
        set(protocol "${waylandProtocols}/staging/ext-data-control/ext-data-control-v1.xml")
        set(protocolCode "${PROJECT_BINARY_DIR}/protocol")
        file(MAKE_DIRECTORY "${protocolCode}")
        add_custom_command(OUTPUT "${protocolCode}/ext-data-control-v1.h"
            COMMAND ${waylandScanner} client-header "${protocol}" "${protocolCode}/ext-data-control-v1.h"
            DEPENDS "${protocol}" VERBATIM)
        add_custom_command(OUTPUT "${protocolCode}/ext-data-control-v1.c"
            COMMAND ${waylandScanner} private-code "${protocol}" "${protocolCode}/ext-data-control-v1.c"
            DEPENDS "${protocol}" VERBATIM)
        target_sources(InputHopCore PRIVATE
            src/linux/Barriers.cpp src/linux/CapturedInput.cpp src/linux/FileMount.cpp src/linux/LinuxClipboard.cpp
            src/linux/LinuxDesktop.cpp src/linux/LinuxKeys.cpp "${protocolCode}/ext-data-control-v1.c"
            "${protocolCode}/ext-data-control-v1.h")
        target_include_directories(InputHopCore PUBLIC src/linux PRIVATE "${protocolCode}")
        target_link_libraries(InputHopCore PUBLIC PkgConfig::LIBEI PkgConfig::FUSE PkgConfig::WAYLAND)

        find_package(Qt6 6.4 REQUIRED COMPONENTS DBus Network Widgets)
        add_executable(InputHop
            src/linux/Awake.cpp src/linux/ClientTable.cpp src/linux/ComputerRow.cpp src/linux/LinuxCapture.cpp src/linux/main.cpp
            src/linux/PortalSession.cpp src/linux/RemoteControl.cpp)
        set_target_properties(InputHop PROPERTIES AUTOMOC ON)
        target_link_libraries(InputHop PRIVATE InputHopCore Qt6::DBus Qt6::Network Qt6::Widgets)
        qt_add_resources(InputHop icon PREFIX "/" FILES linux/io.github.foxlightning.inputhop.png)
        include(GNUInstallDirs)
        # With the whole path: the portals do not accept the file if they cannot find the program.
        configure_file(linux/io.github.foxlightning.inputhop.desktop.in io.github.foxlightning.inputhop.desktop @ONLY)
        install(TARGETS InputHop)
        install(FILES "${PROJECT_BINARY_DIR}/io.github.foxlightning.inputhop.desktop"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
        install(FILES linux/io.github.foxlightning.inputhop.png
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps")

        # The package. CMAKE_INSTALL_PREFIX must be /usr, as in the preset: the .desktop file has the whole path.
        set(CPACK_GENERATOR DEB)
        set(CPACK_PACKAGE_NAME inputhop)
        set(CPACK_PACKAGE_VERSION "${version}")
        set(CPACK_PACKAGE_CONTACT "https://github.com/FoxLightning/input-hop")
        set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "One mouse and keyboard for several computers")
        set(CPACK_PACKAGING_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")
        set(CPACK_PACKAGE_FILE_NAME InputHop-linux)
        set(CPACK_STRIP_FILES ON)
        set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
        # fusermount3, for the files of the clipboard. Its library does not ask for it.
        set(CPACK_DEBIAN_PACKAGE_DEPENDS fuse3)
        set(CPACK_DEBIAN_PACKAGE_SECTION utils)
        include(CPack)
    endif()
endif()

# Only for ./build.sh publish and promote.
add_executable(channel EXCLUDE_FROM_ALL tools/channel.cpp)
target_link_libraries(channel PRIVATE InputHopCore)

if(INPUTHOP_TESTS)
    enable_testing()
    add_subdirectory(tests)
    if(INPUTHOP_COVERAGE)
        inputhop_add_coverage_targets()
    endif()
endif()

include(cmake/ClangTools.cmake)
