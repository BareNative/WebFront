# Whether a pull request needs the MSVC code analysis (BuildAndTest.yml, desktop-native; docs/BUILD_TIME_STUDY.md):
#   cmake -DCHANGED_FILES=<file with one path per line> -P .github/scripts/msvc-analysis.cmake
# Prints `true` or `false`. It does for Windows code: the PTY, the Windows frontends, their CMake modules, the warnings,
# the workflow, these scripts and any other file named for Windows. A path that enters no compilation (docs/, Markdown) does
# not count, whatever its name (#1273).
cmake_minimum_required(VERSION 3.31)
include("${CMAKE_CURRENT_LIST_DIR}/msvc-analysis-paths.cmake")

if(NOT CHANGED_FILES)
    message(FATAL_ERROR "CHANGED_FILES is required")
endif()

set(needed false)
file(STRINGS "${CHANGED_FILES}" paths)
foreach(path IN LISTS paths)
    webfront_is_windows_code("${path}" windows)
    if(windows)
        set(needed true)
    endif()
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo ${needed})
