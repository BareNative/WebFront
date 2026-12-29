# The pull requests that .github/scripts/mobile-jobs.cmake sends to the iOS and Android jobs: those that change what a
# mobile target alone compiles or runs, never those that only change documents or desktop code; and those it sends to the
# unit scenarios of the Android emulator alone, for the rest of the library (#966).
#   cmake -DROOT=<checkout> -DWORK_DIR=<scratch directory> -P test/cmake/CheckMobileJobsDecision.cmake
cmake_minimum_required(VERSION 3.31)

if(NOT ROOT OR NOT WORK_DIR)
    message(FATAL_ERROR "ROOT and WORK_DIR are required")
endif()
file(MAKE_DIRECTORY "${WORK_DIR}")

function(expect_jobs ios android units)
    list(JOIN ARGN "\n" content)
    file(WRITE "${WORK_DIR}/changed.txt" "${content}\n")
    execute_process(COMMAND "${CMAKE_COMMAND}" -DCHANGED_FILES=${WORK_DIR}/changed.txt -DROOT=${ROOT} -P "${ROOT}/.github/scripts/mobile-jobs.cmake"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors OUTPUT_STRIP_TRAILING_WHITESPACE)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "${ARGN}: the script failed (${status})\n${errors}")
    endif()
    string(REGEX REPLACE "\r?\n" " " output "${output}")
    if(NOT output STREQUAL "ios=${ios} android=${android} units=${units}")
        message(FATAL_ERROR "${ARGN}: expected ios=${ios} android=${android} units=${units}, got ${output}")
    endif()
endfunction()

# Documents, desktop engines, tests and tools of the desktops: no mobile job.
expect_jobs(false false false docs/IOS.md docs/ANDROID.md README.md examples/ios/README.md)
expect_jobs(false false false include/webfront/frontend/WebView2Surface.hpp test/web/WebView2Surface.cpp test/web/CMakeLists.txt)
expect_jobs(false false false include/webfront/frontend/CEFOffscreen.hpp examples/native-rendering/InterfaceComposition.cpp)
expect_jobs(false false false test/unit/WebFrontTests.cpp test/unit/CMakeLists.txt cmake/WebView2Support.cmake)
# The rest of the library: the unit scenarios of the Android emulator alone.
expect_jobs(false false true include/webfront/WebFront.hpp)
expect_jobs(false false true include/webfront/http/Server.hpp docs/CHANGELOG.md test/unit/StdnetShutdownTests.cpp)
# Named for one system.
expect_jobs(true false false test/mobile/RunIosSwiftUI.sh)
expect_jobs(true false false test/mobile/BootSimulator.sh)
expect_jobs(true false false examples/ios/life/LifeIos.cpp)
expect_jobs(true false true include/webfront/frontend/UIKitSurface.hpp)
expect_jobs(false true true include/webfront/frontend/AndroidSession.hpp)
expect_jobs(false true true platform/android/build.gradle)
expect_jobs(false true true test/mobile/BootEmulator.sh)
expect_jobs(false true true .github/actions/gradle-android/action.yml)
expect_jobs(true true true examples/ios/life/LifeIos.cpp docs/IOS.md test/unit/AndroidSceneTests.cpp)
# Code that one system alone compiles, in a file named for neither.
expect_jobs(true false true include/webfront/components/graphics/MetalPresenter.hpp)
expect_jobs(true false true include/webfront/networking/TCPNetworkingStdnet.hpp)
expect_jobs(false true true cmake/WebFrontAndroid.cmake)
# Included directly by the headers of one system, and the example's engine of its scene test.
expect_jobs(true true true include/webfront/frontend/EmbeddedFrontend.hpp)
expect_jobs(true true true include/webfront/frontend/DirectBridge.hpp)
expect_jobs(true false false examples/native-rendering/MetalScene.hpp)
expect_jobs(false true true examples/native-rendering/BoingShaderSpirv.hpp)
expect_jobs(true true true examples/native-rendering/SceneControls.hpp)
# Inputs of both, and the sources of the mobile test project.
expect_jobs(true true true CMakeLists.txt)
expect_jobs(true true true js/core/WebFront.js)
expect_jobs(true true true test/web/suite/specs/webfront-specs.mjs)
expect_jobs(true true true examples/life/ui/index.html)
expect_jobs(true true true test/mobile/CMakeLists.txt)
expect_jobs(true true true test/mobile/RunUnitScenarios.sh)
expect_jobs(true true true test/unit/MessagesTests.cpp)
expect_jobs(true true true test/web/JasmineCallbacks.cpp)
expect_jobs(true true true test/unit/Mocks.hpp)
expect_jobs(true true true .github/workflows/BuildAndTest.yml)
expect_jobs(true true true .github/scripts/mobile-jobs.cmake)
# A file that the pull request deleted is judged by its name.
expect_jobs(false false true include/webfront/frontend/Removed.hpp)
expect_jobs(true false true include/webfront/frontend/UIKitRemoved.hpp)
# What pins the dependencies of every target, the transport of the direct views, and the CMake scripts that the mobile
# scripts and projects name.
expect_jobs(true true true cmake/WebFrontDependencies.cmake)
expect_jobs(true true true cmake/CPM.cmake)
expect_jobs(true true true include/webfront/weblink/ChannelTransport.hpp)
expect_jobs(true true true include/webfront/weblink/Transport.hpp)
expect_jobs(true true true test/cmake/PrepareDirectSuite.cmake)
expect_jobs(true true true cmake/WebFrontMcpView.cmake)
expect_jobs(false false false test/cmake/CheckChangelogFormat.cmake cmake/WebFrontBdd.cmake)
