# The pull requests that .github/scripts/msvc-analysis.cmake sends to the MSVC code analysis: those that change Windows code,
# never those that only change documents, whatever their names (#1273).
#   cmake -DROOT=<checkout> -DWORK_DIR=<scratch directory> -P test/cmake/CheckMsvcAnalysisDecision.cmake
cmake_minimum_required(VERSION 3.31)

if(NOT ROOT OR NOT WORK_DIR)
    message(FATAL_ERROR "ROOT and WORK_DIR are required")
endif()
file(MAKE_DIRECTORY "${WORK_DIR}")

function(expect_analysis expected)
    list(JOIN ARGN "\n" content)
    file(WRITE "${WORK_DIR}/changed.txt" "${content}\n")
    execute_process(COMMAND "${CMAKE_COMMAND}" -DCHANGED_FILES=${WORK_DIR}/changed.txt -P "${ROOT}/.github/scripts/msvc-analysis.cmake"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "${ARGN}: the script failed (${status})\n${errors}")
    endif()
    if(NOT output STREQUAL expected)
        message(FATAL_ERROR "${ARGN}: expected ${expected}, got ${output}")
    endif()
endfunction()

expect_analysis(false docs/NATIVE_RENDERING_WINDOWS.md docs/benchmarks/windows-native-rendering-screen.json docs/CHANGELOG.md)
expect_analysis(false include/webfront/frontend/WebView2.md README.md)
expect_analysis(false include/webfront/WebFront.hpp test/unit/BridgeTests.cpp)
expect_analysis(true include/webfront/frontend/WebView2Surface.hpp)
expect_analysis(true include/webfront/components/pty/Unix.hpp)
expect_analysis(true cmake/WebView2Support.cmake)
expect_analysis(true cmake/CompilerWarnings.cmake)
expect_analysis(true .github/workflows/BuildAndTest.yml)
expect_analysis(true .github/scripts/msvc-analysis.cmake)
expect_analysis(true test/web/PresenterWindows.cpp)
expect_analysis(true include/webfront/components/graphics/Win32Scene.hpp)
expect_analysis(true docs/NATIVE_RENDERING_WINDOWS.md include/webfront/frontend/WebView2.hpp)
