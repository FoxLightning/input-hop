# Targets format, format-check and tidy. The tools come from the same folder as the compiler, so the versions always match.
if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    return()
endif()

cmake_path(GET CMAKE_CXX_COMPILER PARENT_PATH llvmBin)
find_program(CLANG_FORMAT clang-format HINTS "${llvmBin}" NO_DEFAULT_PATH REQUIRED)

file(GLOB formatted CONFIGURE_DEPENDS
    "${PROJECT_SOURCE_DIR}/src/*.cpp" "${PROJECT_SOURCE_DIR}/src/*.h"
    "${PROJECT_SOURCE_DIR}/tests/*.cpp" "${PROJECT_SOURCE_DIR}/tests/*.h")
add_custom_target(format COMMAND "${CLANG_FORMAT}" -i ${formatted} VERBATIM)
add_custom_target(format-check COMMAND "${CLANG_FORMAT}" --dry-run --Werror ${formatted} VERBATIM)

find_program(CLANG_TIDY clang-tidy HINTS "${llvmBin}" NO_DEFAULT_PATH REQUIRED)

# One command per file, so that Ninja checks them in parallel and only again after a change.
file(GLOB tidySources CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/*.cpp" "${PROJECT_SOURCE_DIR}/tests/*.cpp")
file(GLOB tidyHeaders CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/src/*.h" "${PROJECT_SOURCE_DIR}/tests/*.h")
set(tidyStamps)
foreach(source IN LISTS tidySources)
    cmake_path(GET source FILENAME name)
    set(stamp "${PROJECT_BINARY_DIR}/tidy/${name}.stamp")
    set(extraChecks)
    if(name STREQUAL "Hotspot.cpp")
        # False alarms inside the C++/WinRT headers: the analyzer does not see that they throw instead of returning null.
        set(extraChecks --checks=-clang-analyzer-core.CallAndMessage)
    endif()
    add_custom_command(OUTPUT "${stamp}"
        COMMAND "${CLANG_TIDY}" -p "${PROJECT_BINARY_DIR}" --quiet ${extraChecks} "${source}"
        COMMAND "${CMAKE_COMMAND}" -E touch "${stamp}"
        DEPENDS "${source}" ${tidyHeaders} "${PROJECT_SOURCE_DIR}/.clang-tidy"
        COMMENT "clang-tidy ${name}" VERBATIM)
    list(APPEND tidyStamps "${stamp}")
endforeach()
file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/tidy")
add_custom_target(tidy DEPENDS ${tidyStamps})
