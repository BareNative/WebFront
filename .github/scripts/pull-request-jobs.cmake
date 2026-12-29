# Which jobs a pull request into develop runs beyond the desktop ones (BuildAndTest.yml, job `changes`; docs/TEST_TIERS.md):
#   cmake -DCHANGED_FILES=<file with one path per line> [-DROOT=<checkout>] -P .github/scripts/pull-request-jobs.cmake
# Prints `ios=true|false`, `android=true|false`, `units=true|false`, `cef=true|false` and `sanitizers=true|false`.
#
# `ios` and `android` are the jobs of one system. A path counts for a system when:
#   - it is an input of both: the build system of the mobile projects, the bridge script, the pages and the example they embed;
#   - its name is that system's (UIKit, Swift, the simulator; Android, Gradle, the emulator);
#   - it is a file of include/, cmake/ or examples/ with code that only that system compiles (WEBFRONT_TARGET_ANDROID,
#     WEBFRONT_TARGET_IOS and the like);
#   - a header that only that system compiles (frontend/Android*.hpp, frontend/UIKit*.hpp) includes it directly, or it is part
#     of the example's engine that the scene test of that system draws with;
#   - a file of test/mobile/ names it (a source of test/unit/ or test/web/ that the mobile project compiles, a CMake script
#     that a mobile script runs), or it is a header of the unit tests, which those sources share;
#   - it pins the dependencies that every target compiles, or it is the transport of the direct views and its contract.
#
# `units` is the unit scenarios on the Android emulator alone, the cheapest proof that the library still compiles and runs on a
# phone: any other header of the library, unless it is named for a desktop engine. The desktop macOS job compiles those headers
# with the compiler and the standard library of iOS.
#
# Only the direct includes of the mobile headers count for a system: followed at any depth they reach the whole library,
# and every pull request would run the macOS jobs this rule spares.
#
# `cef` is the browser integration under CEF with GCC and Clang (job `web-integration`), which AGENTS.md asks of a change of
# the bridge, of the browser lifecycle, of what the server serves to a page and of the network under it, of the Jasmine assets
# or of the CEF frontend; the workflow itself counts, since it holds that job.
#
# `sanitizers` is the address, undefined-behaviour and thread sanitizers (job `sanitizers`): the bridge, the server and the
# network under them, where lifetimes and threads meet, and what pins stdnet and stdexec. Not the Jasmine assets, the CEF
# frontend nor the script of the page, which no sanitizer instruments.
#
# A path that enters no compilation (docs/, Markdown) never counts. What only a phone would show in the rest appears on the
# push to develop, which runs every mobile job (#966).
cmake_minimum_required(VERSION 3.20)

if(NOT CHANGED_FILES)
    message(FATAL_ERROR "CHANGED_FILES is required")
endif()
if(NOT ROOT)
    get_filename_component(ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
endif()

set(DOCUMENTS "^docs/|\\.md$")
set(BOTH "^(CMakeLists\\.txt|cmake/Frontends\\.cmake|cmake/toolchains/|js/core/|js/regions/|examples/life/|test/web/suite/|test/unit/[^/]*\\.hpp|include/webfront/Platform\\.hpp|\\.github/workflows/BuildAndTest\\.yml|\\.github/scripts/pull-request-jobs\\.cmake|\\.github/actions/(remove-node|setup-cmake)/)")
set(IOS_NAME "(^|/)ios/|Ios|UIKit|uikit|[Ss]wift|Simulator")
set(ANDROID_NAME "[Aa]ndroid|[Gg]radle|Emulator")
set(IOS_CODE "WEBFRONT_TARGET_(IOS|MOBILE)|TARGET_OS_(IOS|IPHONE)|UIKit|SYSTEM_NAME STREQUAL \"iOS\"")
set(ANDROID_CODE "WEBFRONT_TARGET_(ANDROID|MOBILE)|__ANDROID__|ANDROID")
set(DESKTOP_ENGINE "^include/webfront/frontend/(WebView2|WKWebView|WebKitGTK|CEF)")
set(CEF "^(js/core/|include/webfront/(weblink|http|system|networking)/|include/webfront/(Bridge|BridgeHost|BridgeState|BridgeError|JsFunction|JsFunctionSender|DeferredCalls|Stream|WebFront)\\.hpp|include/webfront/frontend/(CEF|Frontend\\.hpp|EmbeddedFrontend\\.hpp)|include/webfront/testing/Jasmine|cmake/(CEF|WebFrontDependencies\\.cmake|CPM\\.cmake)|test/web/suite/|test/web/Jasmine|test/web/FrontendLifecycle\\.cpp|\\.github/workflows/BuildAndTest\\.yml|\\.github/scripts/pull-request-jobs\\.cmake)")
set(SANITIZERS "^(include/webfront/(weblink|http|networking)/|include/webfront/(Bridge|BridgeHost|BridgeState|BridgeError|JsFunction|JsFunctionSender|DeferredCalls|Stream|WebFront)\\.hpp|cmake/(WebFrontDependencies|CPM)\\.cmake|\\.github/scripts/pull-request-jobs\\.cmake)")

# The files that these files include with quotes, as paths of the repository.
function(quoted_includes result)
    set(found "")
    foreach(file IN LISTS ARGN)
        get_filename_component(directory "${file}" DIRECTORY)
        file(STRINGS "${file}" lines REGEX "^ *#include \"")
        foreach(line IN LISTS lines)
            string(REGEX REPLACE "^ *#include \"([^\"]+)\".*" "\\1" included "${line}")
            get_filename_component(included "${directory}/${included}" ABSOLUTE)
            file(RELATIVE_PATH included "${ROOT}" "${included}")
            list(APPEND found "${included}")
        endforeach()
    endforeach()
    set(${result} "${found}" PARENT_SCOPE)
endfunction()

# The engine of the example that a scene test draws with: this header and what it includes from its own directory, at any depth.
function(example_engine header result)
    set(engine "examples/native-rendering/${header}")
    set(pending "${ROOT}/${engine}")
    while(pending)
        quoted_includes(included ${pending})
        set(pending "")
        foreach(path IN LISTS included)
            if(path MATCHES "^examples/native-rendering/" AND NOT path IN_LIST engine AND EXISTS "${ROOT}/${path}")
                list(APPEND engine "${path}")
                list(APPEND pending "${ROOT}/${path}")
            endif()
        endforeach()
    endwhile()
    set(${result} "${engine}" PARENT_SCOPE)
endfunction()

file(GLOB ios_headers "${ROOT}/include/webfront/frontend/UIKit*.hpp")
file(GLOB android_headers "${ROOT}/include/webfront/frontend/Android*.hpp")
quoted_includes(ios_includes ${ios_headers})
quoted_includes(android_includes ${android_headers})
example_engine(MetalSceneEngine.hpp ios_engine)
example_engine(VulkanSceneEngine.hpp android_engine)
# What the files of test/mobile/ name: their text, searched for the name of a changed file.
file(GLOB_RECURSE mobile_files "${ROOT}/test/mobile/CMakeLists.txt" "${ROOT}/test/mobile/*.sh" "${ROOT}/test/mobile/*.cmake" "${ROOT}/test/mobile/*.gradle")
set(mobile_project "")
foreach(file IN LISTS mobile_files)
    file(READ "${file}" text)
    string(APPEND mobile_project "${text}\n")
endforeach()
set(SHARED "^(cmake/(WebFrontDependencies|CPM)\\.cmake|include/webfront/weblink/(ChannelTransport|Transport)\\.hpp)$")

set(ios false)
set(android false)
set(units false)
set(cef false)
set(sanitizers false)
file(STRINGS "${CHANGED_FILES}" paths)
foreach(path IN LISTS paths)
    if(path MATCHES "${DOCUMENTS}")
        continue()
    endif()
    if(path MATCHES "${CEF}")
        set(cef true)
    endif()
    if(path MATCHES "${SANITIZERS}")
        set(sanitizers true)
    endif()
    get_filename_component(name "${path}" NAME)
    string(FIND "${mobile_project}" "${name}" compiled)
    if(path MATCHES "${BOTH}" OR path MATCHES "${SHARED}"
       OR (path MATCHES "^(test/(unit|web)/[^/]*\\.cpp|(cmake|test/cmake)/[^/]*\\.cmake)$" AND NOT compiled EQUAL -1))
        set(ios true)
        set(android true)
        continue()
    endif()
    set(for_ios false)
    set(for_android false)
    if(path MATCHES "${IOS_NAME}" OR path IN_LIST ios_includes OR path IN_LIST ios_engine)
        set(for_ios true)
    endif()
    if(path MATCHES "${ANDROID_NAME}" OR path IN_LIST android_includes OR path IN_LIST android_engine)
        set(for_android true)
    endif()
    if(path MATCHES "^(include|cmake|examples)/.*\\.(hpp|h|cpp|mm|cmake|txt|in)$" AND EXISTS "${ROOT}/${path}")
        file(STRINGS "${ROOT}/${path}" code REGEX "${IOS_CODE}" LIMIT_COUNT 1)
        if(code)
            set(for_ios true)
        endif()
        file(STRINGS "${ROOT}/${path}" code REGEX "${ANDROID_CODE}" LIMIT_COUNT 1)
        if(code)
            set(for_android true)
        endif()
    endif()
    # A file of the mobile test project that names neither system serves both.
    if(path MATCHES "^test/mobile/" AND NOT for_ios AND NOT for_android)
        set(for_ios true)
        set(for_android true)
    endif()
    if(for_ios)
        set(ios true)
    endif()
    if(for_android)
        set(android true)
    endif()
    if(path MATCHES "^include/webfront/" AND NOT path MATCHES "${DESKTOP_ENGINE}")
        set(units true)
    endif()
endforeach()
if(android)
    set(units true)
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "ios=${ios}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "android=${android}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "units=${units}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "cef=${cef}")
execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "sanitizers=${sanitizers}")
