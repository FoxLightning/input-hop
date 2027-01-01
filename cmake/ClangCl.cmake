# Builds for Windows on a Mac with clang-cl and the libraries of Microsoft. Needs llvm, lld and xwin.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR AMD64)

# Homebrew does not put llvm into the PATH: the Mac has its own clang.
set(llvm $ENV{LLVM_ROOT}/bin /opt/homebrew/opt/llvm/bin /usr/local/opt/llvm/bin)
find_program(CMAKE_C_COMPILER clang-cl HINTS ${llvm} REQUIRED)
find_program(CMAKE_CXX_COMPILER clang-cl HINTS ${llvm} REQUIRED)
find_program(CMAKE_RC_COMPILER llvm-rc HINTS ${llvm} REQUIRED)
find_program(CMAKE_MT llvm-mt HINTS ${llvm} REQUIRED)
find_program(CMAKE_LINKER lld-link HINTS ${llvm} REQUIRED)
set(CMAKE_C_COMPILER_TARGET x86_64-pc-windows-msvc)
set(CMAKE_CXX_COMPILER_TARGET x86_64-pc-windows-msvc)
# CMake tries the compiler with a debug build, and xwin does not download the libraries for it.
set(CMAKE_TRY_COMPILE_CONFIGURATION Release)

# Made by: xwin splat --output "$HOME/.xwin"
set(xwin "$ENV{XWIN_ROOT}")
if(NOT xwin)
    set(xwin "$ENV{HOME}/.xwin")
endif()
if(NOT EXISTS "${xwin}/crt/include")
    message(FATAL_ERROR "No Windows libraries in ${xwin}. Run: xwin splat --output \"${xwin}\"")
endif()
foreach(folder crt/include sdk/include/ucrt sdk/include/um sdk/include/shared)
    string(APPEND CMAKE_C_FLAGS_INIT " /imsvc \"${xwin}/${folder}\"")
    string(APPEND CMAKE_RC_FLAGS_INIT " -I \"${xwin}/${folder}\"")
endforeach()
set(CMAKE_CXX_FLAGS_INIT "${CMAKE_C_FLAGS_INIT}")
# The manifest is in res/app.rc.
set(CMAKE_EXE_LINKER_FLAGS_INIT "/MANIFEST:NO")
foreach(folder crt/lib sdk/lib/ucrt sdk/lib/um)
    string(APPEND CMAKE_EXE_LINKER_FLAGS_INIT " /libpath:\"${xwin}/${folder}/x86_64\"")
endforeach()
