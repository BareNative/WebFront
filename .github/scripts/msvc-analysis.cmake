# Whether a pull request needs the MSVC code analysis (BuildAndTest.yml, desktop-native; docs/BUILD_TIME_STUDY.md):
#   cmake -DCHANGED_FILES=<file with one path per line> -P .github/scripts/msvc-analysis.cmake
# Prints `true` or `false`. It does for Windows code: the PTY, the Windows frontends, their CMake modules, the warnings,
# the workflow, this script and any other file named for Windows. A path that enters no compilation (docs/, Markdown) does
# not count, whatever its name (#1273).
cmake_minimum_required(VERSION 3.31)

if(NOT CHANGED_FILES)
    message(FATAL_ERROR "CHANGED_FILES is required")
endif()

set(needed false)
file(STRINGS "${CHANGED_FILES}" paths)
foreach(path IN LISTS paths)
    string(TOLOWER "${path}" lower)
    if(lower MATCHES "^docs/|\\.md$")
        continue()
    endif()
    if(lower MATCHES "^(include/webfront/components/pty/|include/webfront/frontend/webview2|cmake/webview2|cmake/compilerwarnings|\\.github/workflows/buildandtest\\.yml|\\.github/scripts/msvc-analysis)"
            OR lower MATCHES "windows|win32")
        set(needed true)
    endif()
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo ${needed})
