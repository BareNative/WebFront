# The class of the callbacks is defined by six units, so that the compiler never needs the memory of the whole at a time.
add_executable(webtest JasmineTest.cpp JasmineCore.cpp JasmineCallbacks.cpp JasmineLists.cpp JasmineBitsets.cpp JasmineRoutes.cpp RestartableServer.cpp ../unit/BridgeLightPage.cpp)
target_compile_definitions(webtest PRIVATE WEBFRONT_TEST_MEDIA_FILE="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/media/seek.webm")
target_link_libraries(webtest PRIVATE WebFront_test_hardening WebFront WebFront_warnings WebFront_options)
# The host of the host-loop example, on the CPU renderer and, where a toolkit was found, on the CUDA one.
target_link_libraries(webtest PRIVATE WebFront_boing)
# The view that mcp-view-specs.mjs shows in a frame.
webfront_mcp_view(webtest NAME probe ENTRY fixtures/mcp-view/view.html)
if(MSVC)
    # The shared browser suite instantiates enough bridge callbacks to exceed standard COFF's section limit.
    target_compile_options(webtest PRIVATE /bigobj)
endif()

include(Frontends)
webfront_default_embedded_frontend(_webfront_test_frontend FALLBACK CEF)
webfront_select_frontend(WEBFRONT_WEBTEST_FRONTEND "${_webfront_test_frontend}" "Browser test frontend" EMBEDDED_ONLY REQUIRE_AVAILABLE)
target_compile_definitions(webtest PRIVATE WEBFRONT_TEST_FRONTEND=${WEBFRONT_WEBTEST_FRONTEND_TYPE})

webfront_setup_frontends_for_target(webtest)

# A Windows pull request compiles its tests without optimization (docs/BUILD_TIME_STUDY.md, #978). webtest stays optimized:
# at /Od its Jasmine suite exceeds the time limit of the driver.
option(WEBFRONT_WEBTEST_OPTIMIZE "Compile webtest with /O2 whatever the flags of the configuration (MSVC)" OFF)
if(WEBFRONT_WEBTEST_OPTIMIZE AND MSVC)
    target_compile_options(webtest PRIVATE /O2 /Ob2)
endif()

# webfront_add_test_program(<target> <source> [EXCLUDE_FROM_ALL] [DRIVER] [WITH_WEBTEST] [DEFINITIONS <definitions>...]):
# a hardened program on the browser test frontend, named WEBFRONT_TEST_FRONTEND (WEBFRONT_DRIVER_FRONTEND for DRIVER).
# WITH_WEBTEST builds it with webtest: the CEF job and the documented commands build only webtest and the driver.
function(webfront_add_test_program target source)
    cmake_parse_arguments(ARG "EXCLUDE_FROM_ALL;DRIVER;WITH_WEBTEST" "" "DEFINITIONS" ${ARGN})
    set(exclude)
    if(ARG_EXCLUDE_FROM_ALL)
        set(exclude EXCLUDE_FROM_ALL)
    endif()
    add_executable(${target} ${exclude} ${source})
    target_link_libraries(${target} PRIVATE WebFront_test_hardening WebFront WebFront_warnings WebFront_options)
    set(frontend WEBFRONT_TEST_FRONTEND)
    if(ARG_DRIVER)
        set(frontend WEBFRONT_DRIVER_FRONTEND)
        # Where the driver dumps itself when its window does not close (#888); CI retains build/diagnostics/.
        target_compile_definitions(${target} PRIVATE WEBFRONT_DRIVER_DUMP_DIRECTORY="${CMAKE_BINARY_DIR}/diagnostics")
    endif()
    # Where a stalled test dumps itself and its browser (BrowserStall.hpp, #1253).
    target_compile_definitions(${target} PRIVATE ${frontend}=${WEBFRONT_WEBTEST_FRONTEND_TYPE} ${ARG_DEFINITIONS}
        WEBFRONT_STALL_DUMP_DIRECTORY="${CMAKE_BINARY_DIR}/diagnostics")
    webfront_setup_frontends_for_target(${target})
    if(ARG_WITH_WEBTEST)
        add_dependencies(webtest ${target})
    endif()
endfunction()

# webfront_add_web_step(<name> COMMAND <command>... [REQUIRES <fixtures>...] [PROVIDES <fixture>] [LOCK <resource>]
#     [TIMEOUT <seconds>] [PROPERTIES <property> <value>...]): a step of the browser tests (default timeout 30 s).
function(webfront_add_web_step name)
    cmake_parse_arguments(ARG "" "PROVIDES;LOCK;TIMEOUT" "COMMAND;REQUIRES;PROPERTIES" ${ARGN})
    add_test(NAME ${name} COMMAND ${ARG_COMMAND})
    if(NOT ARG_TIMEOUT)
        set(ARG_TIMEOUT 30)
    endif()
    set_tests_properties(${name} PROPERTIES LABELS "web-integration" TIMEOUT ${ARG_TIMEOUT} ${ARG_PROPERTIES})
    foreach(property REQUIRES:FIXTURES_REQUIRED PROVIDES:FIXTURES_SETUP LOCK:RESOURCE_LOCK)
        string(REPLACE ":" ";" property "${property}")
        list(GET property 0 argument)
        list(GET property 1 property)
        if(ARG_${argument})
            set_tests_properties(${name} PROPERTIES ${property} "${ARG_${argument}}")
        endif()
    endforeach()
endfunction()

# Keep the diagnostic CEF-off build; lifecycle cases require a validated test platform.
if(${WEBFRONT_FRONTEND_${WEBFRONT_WEBTEST_FRONTEND}_OPTION}
   AND CMAKE_SYSTEM_NAME IN_LIST WEBFRONT_FRONTEND_${WEBFRONT_WEBTEST_FRONTEND}_TEST_PLATFORMS)
    webfront_add_test_program(frontend_lifecycle FrontendLifecycle.cpp WITH_WEBTEST)
    add_test(NAME FrontendLifecycleWatchdog COMMAND "${CMAKE_COMMAND}"
        "-DPROBE=$<TARGET_FILE:frontend_lifecycle>" -P "${PROJECT_SOURCE_DIR}/test/cmake/CheckLifecycleWatchdog.cmake")
    set_tests_properties(FrontendLifecycleWatchdog PROPERTIES TIMEOUT 10 LABELS fast)
endif()

# Manual measurement of image streams (#769): never built by default nor run by CTest.
if(${WEBFRONT_FRONTEND_${WEBFRONT_WEBTEST_FRONTEND}_OPTION})
    include(ImageStreamBenchmark)
    webfront_add_image_stream_benchmark("${CMAKE_CURRENT_SOURCE_DIR}")
endif()

# Manual measurement of what the optimization level of the unit that instantiates the application costs at run time (#1228,
# docs/BUILD_TIME_STUDY.md): the same unit at each level, never built by default nor run by CTest.
if(${WEBFRONT_FRONTEND_${WEBFRONT_WEBTEST_FRONTEND}_OPTION})
    set(_levels O3 O2 O1 Og)
    if(MSVC)
        set(_levels O2 O1 Od)
    endif()
    foreach(_level IN LISTS _levels)
        set(_target application_unit_benchmark_${_level})
        add_executable(${_target} EXCLUDE_FROM_ALL ApplicationUnitBenchmark.cpp)
        target_link_libraries(${_target} PRIVATE WebFront WebFront_warnings WebFront_options)
        target_compile_definitions(${_target} PRIVATE WEBFRONT_TEST_FRONTEND=${WEBFRONT_WEBTEST_FRONTEND_TYPE})
        target_compile_options(${_target} PRIVATE "$<IF:$<CXX_COMPILER_ID:MSVC>,/${_level},-${_level}>")
        webfront_setup_frontends_for_target(${_target})
    endforeach()
endif()

# Several applications with no configured port: all start, answer on the port they announce and stop (#617). The first one
# takes 9002 when it is free, hence the lock.
add_executable(multi_instance MultiInstance.cpp)
target_link_libraries(multi_instance PRIVATE WebFront WebFront_warnings WebFront_options)
webfront_setup_frontends_for_target(multi_instance)
add_dependencies(webtest multi_instance)
foreach(_count 2 48)
    add_test(NAME MultiInstance-${_count} COMMAND multi_instance ${_count})
    set_tests_properties(MultiInstance-${_count} PROPERTIES LABELS "web-integration" TIMEOUT 60 RESOURCE_LOCK webfront_port_9002)
endforeach()

# Keep the stage values in the HTML probes synchronized with the C++ enum, including in CEF-off builds.
add_test(NAME FrontendLifecycleStageValues COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
    -P "${PROJECT_SOURCE_DIR}/test/cmake/CheckLifecycleStageValues.cmake")
set_tests_properties(FrontendLifecycleStageValues PROPERTIES TIMEOUT 10 LABELS fast)
# Build the optional provider on every desktop. The independent OpenSSL peer runs on Linux.
add_executable(tls_interop TlsInterop.cpp)
target_link_libraries(tls_interop PRIVATE WebFront WebFront_test_hardening WebFront_warnings WebFront_options)
add_dependencies(webtest tls_interop)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Python3 QUIET COMPONENTS Interpreter)
    find_program(WEBFRONT_TEST_OPENSSL openssl)
    if(Python3_Interpreter_FOUND AND WEBFRONT_TEST_OPENSSL)
        add_test(NAME TLSOpenSSLInterop COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/TlsInterop.py"
            $<TARGET_FILE:tls_interop> "${WEBFRONT_TEST_OPENSSL}" "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/tls")
        set_tests_properties(TLSOpenSSLInterop PROPERTIES LABELS "web-integration" TIMEOUT 60)
    endif()
endif()

# The reproducibility proof compares every file it lists, and refuses a list split by its caller.
add_test(NAME CompareFilesWholeList COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
    "-DWORK=${CMAKE_CURRENT_BINARY_DIR}/compare-files-check" -P "${PROJECT_SOURCE_DIR}/test/cmake/CheckCompareFiles.cmake")
set_tests_properties(CompareFilesWholeList PROPERTIES TIMEOUT 10 LABELS fast)

# Manual validation of the interface-thread executor and the native window (#450) with a real browser, window and native
# dialog: never built or run by CTest/CI. See docs/validation/native-integration-450.md.
add_executable(native_integration_manual EXCLUDE_FROM_ALL NativeIntegrationManual.cpp)
target_link_libraries(native_integration_manual PRIVATE WebFront WebFront_warnings WebFront_options)
if(TARGET frontend_lifecycle)
    target_compile_definitions(native_integration_manual PRIVATE WEBFRONT_TEST_FRONTEND=${WEBFRONT_WEBTEST_FRONTEND_TYPE})
    webfront_setup_frontends_for_target(native_integration_manual)
endif()

# The runner passes arguments literally and kills the whole process tree at its deadline (POSIX shell wrapper).
if(UNIX)
    add_test(NAME JasmineRunnerArgumentsAndDeadline COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DDIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/jasmine-runner-check" -P "${PROJECT_SOURCE_DIR}/test/cmake/CheckJasmineRunner.cmake")
    set_tests_properties(JasmineRunnerArgumentsAndDeadline PROPERTIES TIMEOUT 60)

    # The throwaway XDG roots of a test never hide the real ones from the programs its application starts (#664), with
    # ctest, the consumers' Jasmine runner, the wf driver and the start-up measurement (stand-in program, under a second).
    add_test(NAME RealXdgRootsReachTests COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
        "-DDIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/real-xdg-check" -P "${PROJECT_SOURCE_DIR}/test/cmake/CheckRealXdg.cmake")
    set_tests_properties(RealXdgRootsReachTests PROPERTIES TIMEOUT 20 LABELS fast)
endif()

# The start-up measurement reads its milestones on either stream: xvfb-run merges standard error into standard output.
add_test(NAME StartupTimeStreams COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
    "-DDIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/startup-streams-check" -P "${PROJECT_SOURCE_DIR}/test/cmake/CheckStartupTimeStreams.cmake")
set_tests_properties(StartupTimeStreams PROPERTIES TIMEOUT 20 LABELS fast)

# The publication script that archives the files in a release refuses a missing or invalid manifest (needs bash and jq).
find_program(WEBFRONT_BASH bash)
find_program(WEBFRONT_JQ jq)
if(WEBFRONT_BASH AND WEBFRONT_JQ AND NOT WIN32)
    add_test(NAME ArchiveReleaseRejectsInvalidManifest COMMAND ${CMAKE_COMMAND}
        -DSCRIPT=${PROJECT_SOURCE_DIR}/js/developer/tools/archive-release.sh -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/archive-release
        -DBASH=${WEBFRONT_BASH} -P ${PROJECT_SOURCE_DIR}/test/cmake/CheckArchiveRelease.cmake)
    set_tests_properties(ArchiveReleaseRejectsInvalidManifest PROPERTIES TIMEOUT 30)
endif()

# A browser reuses the modules it loaded, by URL, in its profile (WebKitGTK: XDG_DATA_HOME and XDG_CACHE_HOME). The first
# page that loads another version of the environment through the same profile fails with "Importing a module script
# failed", and the pinned bootstrap environment differs from the one built from the sources as soon as they are ahead of
# the pin. Each group of tests that does not go through RunWfDriver.cmake (which empties its own profile) has a profile of
# its own, emptied by the fixture WebProfileReset before the tests run.
include("${PROJECT_SOURCE_DIR}/test/cmake/WebKitGTKTestEnvironment.cmake")
function(webfront_use_own_profile name group)
    webfront_export_real_xdg()
    set(directory "${CMAKE_CURRENT_BINARY_DIR}/webkitgtk-profiles/${group}")
    set_property(TEST ${name} APPEND PROPERTY ENVIRONMENT "XDG_DATA_HOME=${directory}/data" "XDG_CACHE_HOME=${directory}/cache"
        "WEBFRONT_TEST_CEF_PROFILE=${directory}/cef")
    set_property(TEST ${name} APPEND PROPERTY FIXTURES_REQUIRED WebProfileReset)
endfunction()
webfront_add_web_step(WebProfileReset COMMAND ${CMAKE_COMMAND} -E remove_directory "${CMAKE_CURRENT_BINARY_DIR}/webkitgtk-profiles"
    PROVIDES WebProfileReset)

# The browser tests need no prepared fixtures and no Node.js. The real packages of the local npm registry are downloaded
# at configure time and verified (cmake/WebFrontRegistry.cmake); the pinned bootstrap environment then builds, with wf,
# the registry (test-registry), and the environment under test from the current sources (SelfBuild*). The fixtures of
# the tests that run that environment are assembled from their outputs by the fixture DeveloperFixtures.
include(WebFrontRegistry)
set(_browser_tests_available OFF)
if(${WEBFRONT_FRONTEND_${WEBFRONT_WEBTEST_FRONTEND}_OPTION}
   AND CMAKE_SYSTEM_NAME IN_LIST WEBFRONT_FRONTEND_${WEBFRONT_WEBTEST_FRONTEND}_TEST_PLATFORMS)
    set(_browser_tests_available ON)
    webfront_require_browser_test_display("${WEBFRONT_WEBTEST_FRONTEND}")
    webfront_provision_registry(_registry_archives "${CMAKE_CURRENT_SOURCE_DIR}/registry-packages.json"
        "${CMAKE_BINARY_DIR}/registry-archives")
    # The reference host of the MCP Apps SDK, built by McpReferenceHost*: sources published on no registry.
    webfront_provision_registry(_reference_host_sources "${CMAKE_CURRENT_SOURCE_DIR}/reference-host-sources.json"
        "${CMAKE_BINARY_DIR}/reference-host-sources")
endif()
# The pages of the image stream and vision examples (docs/IMAGE_STREAMS.md) draw images in the engine, JPEG and typed array.
if(_browser_tests_available)
    webfront_add_test_program(image_stream_example ImageStreamExampleTest.cpp WITH_WEBTEST)
    include(ImageStreamJpeg)
    webfront_link_image_stream_jpeg(image_stream_example WEBFRONT_EXAMPLE_JPEG)
    webfront_add_test_program(vision_example VisionExampleTest.cpp WITH_WEBTEST)
    webfront_link_image_stream_jpeg(vision_example WEBFRONT_EXAMPLE_JPEG)
    # Without a display, WebKitGTK and CEF run under the display runner the other browser tests use.
    webfront_optional_window_test_runner(_image_stream_runner _image_stream_windows)
    if(_image_stream_windows)
        foreach(_mode jpeg raw)
            set(_arguments)
            if(_mode STREQUAL "raw")
                set(_arguments --raw)
            endif()
            add_test(NAME ImageStreamExample-${_mode}
                COMMAND ${_image_stream_runner} $<TARGET_FILE:image_stream_example> ${_arguments})
            webfront_set_browser_test_properties(ImageStreamExample-${_mode} "${CMAKE_CURRENT_SOURCE_DIR}" 90)
            webfront_use_own_profile(ImageStreamExample-${_mode} image-stream)
            add_test(NAME VisionExample-${_mode} COMMAND ${_image_stream_runner} $<TARGET_FILE:vision_example> ${_arguments})
            webfront_set_browser_test_properties(VisionExample-${_mode} "${CMAKE_CURRENT_SOURCE_DIR}" 90)
            webfront_use_own_profile(VisionExample-${_mode} vision)
            # Without a JPEG library in the build, the two jpeg cases are skipped.
            set_tests_properties(ImageStreamExample-${_mode} VisionExample-${_mode} PROPERTIES SKIP_RETURN_CODE 77)
        endforeach()
    endif()
endif()

# The Boing Ball page with a video encoder (docs/VIDEO.md): a recorded H.264 stream, a damaged one, and the encoder of the
# machine. WebView2 and WKWebView must draw H.264; the other engines may fall back to pixels.
if(_browser_tests_available)
    webfront_add_test_program(host_loop_video HostLoopVideoTest.cpp WITH_WEBTEST)
    target_link_libraries(host_loop_video PRIVATE WebFront_boing)
    webfront_link_video(host_loop_video)
    webfront_optional_window_test_runner(_host_loop_video_runner _host_loop_video_windows)
    if(_host_loop_video_windows)
        set(_expected any)
        if(WEBFRONT_WEBTEST_FRONTEND MATCHES "^(WebView2|WKWebView)$")
            set(_expected h264)
        endif()
        set(_recording "${PROJECT_SOURCE_DIR}/test/fixtures/video/red-corner.h264")
        set(_replay replay "${_recording}" ${_expected})
        set(_broken broken "${_recording}")
        set(_hardware hardware ${_expected})
        set(_jpeg jpeg "${PROJECT_SOURCE_DIR}/test/fixtures/video/red-corner.jpg")
        set(_broken-jpeg broken-jpeg "${PROJECT_SOURCE_DIR}/test/fixtures/video/red-corner.jpg")
        foreach(_mode replay broken hardware jpeg broken-jpeg)
            add_test(NAME HostLoopVideo-${_mode}
                COMMAND ${_host_loop_video_runner} $<TARGET_FILE:host_loop_video> ${_${_mode}})
            webfront_set_browser_test_properties(HostLoopVideo-${_mode} "${CMAKE_CURRENT_SOURCE_DIR}" 90)
            webfront_use_own_profile(HostLoopVideo-${_mode} host-loop-video)
        endforeach()
        set_tests_properties(HostLoopVideo-hardware PROPERTIES SKIP_RETURN_CODE 77)
        # The images read from memory shared with the window, which only the WebKitGTK window offers.
        if(WEBFRONT_WEBTEST_FRONTEND STREQUAL "WebKitGTK")
            webfront_add_shared_images(host_loop_video)
            add_test(NAME HostLoopVideo-shared COMMAND ${_host_loop_video_runner} $<TARGET_FILE:host_loop_video> shared)
            webfront_set_browser_test_properties(HostLoopVideo-shared "${CMAKE_CURRENT_SOURCE_DIR}" 90)
            webfront_use_own_profile(HostLoopVideo-shared host-loop-video)
            set_tests_properties(HostLoopVideo-shared PROPERTIES SKIP_RETURN_CODE 77)
        endif()
        # A virtual Mac may have no hardware encoder: what VideoToolbox gives on the processor must decode too.
        if(APPLE)
            add_test(NAME HostLoopVideo-videotoolbox
                COMMAND ${_host_loop_video_runner} $<TARGET_FILE:host_loop_video> hardware ${_expected} "VideoToolbox software")
            webfront_set_browser_test_properties(HostLoopVideo-videotoolbox "${CMAKE_CURRENT_SOURCE_DIR}" 90)
            webfront_use_own_profile(HostLoopVideo-videotoolbox host-loop-video)
        endif()
        # NVENC comes first where there is an NVIDIA GPU: the encoder of Windows has its own case.
        if(MSVC)
            add_test(NAME HostLoopVideo-media-foundation
                COMMAND ${_host_loop_video_runner} $<TARGET_FILE:host_loop_video> hardware ${_expected} "Media Foundation")
            webfront_set_browser_test_properties(HostLoopVideo-media-foundation "${CMAKE_CURRENT_SOURCE_DIR}" 90)
            webfront_use_own_profile(HostLoopVideo-media-foundation host-loop-video)
            set_tests_properties(HostLoopVideo-media-foundation PROPERTIES SKIP_RETURN_CODE 77)
        endif()
    endif()
endif()

# The scripts of an agent in the Worker of a sandboxed frame of a real view (ADR-032, #948): what they reach through the page
# and the bridge-free relay, what the policy of the document refuses with its witnesses, an endless loop and the next script.
# Then the tasks of docs/CODE_MODE_BASELINE.md, replayed with the executor and with direct calls on the example's fixture
# (#952). The two cases instantiate the same application: one program compiled as one unit, one process per case (#976).
if(_browser_tests_available)
    webfront_add_test_program(code_engine_tests CodeEngineTests.cpp WITH_WEBTEST)
    target_sources(code_engine_tests PRIVATE CodeSandboxTest.cpp CodeModeReplay.cpp WebProcessLossTest.cpp)
    set_target_properties(code_engine_tests PROPERTIES UNITY_BUILD ON UNITY_BUILD_BATCH_SIZE 0)
    webfront_optional_window_test_runner(_code_engine_runner _code_engine_windows)
    if(_code_engine_windows)
        add_test(NAME CodeSandbox COMMAND ${_code_engine_runner} $<TARGET_FILE:code_engine_tests> sandbox)
        webfront_set_browser_test_properties(CodeSandbox "${CMAKE_CURRENT_SOURCE_DIR}" 180)
        webfront_use_own_profile(CodeSandbox code-sandbox)
        set_property(TEST CodeSandbox APPEND PROPERTY ENVIRONMENT "WEBFRONT_STARTUP_TRACE=1")  # the step a stalled start stops at (#1115)
        # The same cases in a window that is never shown, on the frontends that have such a mode.
        if(WEBFRONT_WEBTEST_FRONTEND MATCHES "^(WebView2|WKWebView)$")
            target_compile_definitions(code_engine_tests PRIVATE WEBFRONT_TEST_HIDDEN_VIEW)
            add_test(NAME CodeSandbox-hidden COMMAND ${_code_engine_runner} $<TARGET_FILE:code_engine_tests> sandbox --hidden)
            webfront_set_browser_test_properties(CodeSandbox-hidden "${CMAKE_CURRENT_SOURCE_DIR}" 180)
            webfront_use_own_profile(CodeSandbox-hidden code-sandbox)
            set_property(TEST CodeSandbox-hidden APPEND PROPERTY ENVIRONMENT "WEBFRONT_STARTUP_TRACE=1")
            set_tests_properties(CodeSandbox-hidden PROPERTIES SKIP_RETURN_CODE 77)
        endif()
        # The loss of the web process while a script runs (#994), provoked in each engine.
        if(WEBFRONT_WEBTEST_FRONTEND MATCHES "^(WKWebView|WebKitGTK|WebView2|CEF)$")
            add_test(NAME CodeViewProcessLoss COMMAND ${_code_engine_runner} $<TARGET_FILE:code_engine_tests> process-loss)
            webfront_set_browser_test_properties(CodeViewProcessLoss "${CMAKE_CURRENT_SOURCE_DIR}" 180)
            webfront_use_own_profile(CodeViewProcessLoss code-process-loss)
        endif()
        add_test(NAME CodeModeReplay COMMAND ${_code_engine_runner} $<TARGET_FILE:code_engine_tests> replay)
        webfront_set_browser_test_properties(CodeModeReplay "${CMAKE_CURRENT_SOURCE_DIR}" 120)
        webfront_use_own_profile(CodeModeReplay code-mode-replay)
    endif()
endif()

# A copy of the sources that the scripts of the repository run on (#315); the registry and the environment are built in it.
set(_self_project "${CMAKE_CURRENT_BINARY_DIR}/self-build-project")
set(_registry "${_self_project}/build-registry")
set(_fixtures "${CMAKE_CURRENT_BINARY_DIR}/developer-fixtures")
if(_browser_tests_available)
    webfront_optional_window_test_runner(_window_test_prefix _automation_windows_available)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        # The cleanup of a browser profile that a helper still writes into after the application exited (#642).
        add_test(NAME AutomationProfileCleanup COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/test/tools/ProfileCleanupTest.py")
        set_tests_properties(AutomationProfileCleanup PROPERTIES LABELS fast TIMEOUT 30)
        add_test(NAME AutomationClientRetry COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/test/tools/AutomationClientTest.py")
        set_tests_properties(AutomationClientRetry PROPERTIES LABELS fast TIMEOUT 30)
    endif()
    if(Python3_Interpreter_FOUND AND _automation_windows_available)
        # An application that enabled automation, which serves MCP itself (ADR-025): the program every scenario drives
        # through its URL. A test program, not a shipped executable.
        webfront_add_test_program(automation_host AutomationHost.cpp DRIVER WITH_WEBTEST)
        # webfront_add_automation_test(<name> <profile> <timeout> <client script> <arguments>...): the client launches the
        # application and the driver, both native, on the display supplied to the whole test.
        function(webfront_add_automation_test name profile timeout client)
            webfront_add_web_step(${name} TIMEOUT ${timeout} REQUIRES DeveloperFixtures
                COMMAND ${_window_test_prefix} "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/test/tools/${client}" ${ARGN}
                    --host "$<TARGET_FILE:automation_host>" --driver "$<TARGET_FILE:webfront-wf>"
                    --environment "${_fixtures}/environment.tgz" --provision "${_fixtures}/provision.json" --registry "${_registry}")
            webfront_use_own_profile(${name} ${profile})
        endfunction()
        set(_automation_project "${PROJECT_SOURCE_DIR}/test/fixtures/automation-project")
        foreach(_pair "session|AutomationMcpWindow" "mcp-watchdog|AutomationMcpWatchdog")
            string(REPLACE "|" ";" _entry "${_pair}")
            list(GET _entry 0 _scenario)
            list(GET _entry 1 _case)
            webfront_add_automation_test(${_case} "automation-${_scenario}" 240 AutomationClient.py --scenario "${_scenario}"
                --fixture "${_automation_project}" --work "${CMAKE_CURRENT_BINARY_DIR}/automation-${_scenario}")
        endforeach()
        webfront_add_automation_test(AutomationStableMcp automation-stable 240 AutomationClient.py --scenario stable
            --fixture "${_automation_project}" --work "${CMAKE_CURRENT_BINARY_DIR}/automation-stable")
        # Two applications side by side, each driven through its own URL, with the application's own callback (#501, #632).
        webfront_add_automation_test(AutomationConsumerWindow automation-consumer 240 AutomationClient.py --scenario consumer
            --fixture "${PROJECT_SOURCE_DIR}/test/fixtures/consumer-project" --work "${CMAKE_CURRENT_BINARY_DIR}/automation-consumer")
        execute_process(COMMAND "${Python3_EXECUTABLE}" -c
            "import importlib.metadata; assert importlib.metadata.version('mcp') == '2.3.0'"
            RESULT_VARIABLE _sdk_available OUTPUT_QUIET ERROR_QUIET)
        if(_sdk_available EQUAL 0)
            webfront_add_automation_test(AutomationSdkWindow automation-sdk 120 AutomationSdkClient.py
                --fixture "${_automation_project}" --work "${CMAKE_CURRENT_BINARY_DIR}/automation-sdk")
        endif()
    endif()
endif()
# The Jasmine suite is a WebFront project (suite/) that webtest runs with `wf test` in the pinned bootstrap environment;
# its dependencies come from the local registry.
set(_webtest_runs OFF)
if(_browser_tests_available)
    set(_webtest_runs ON)
    webfront_add_test_program(jasmine_consumer JasmineConsumer.cpp DRIVER WITH_WEBTEST)
    # Exercise the public helper without a configure-time public network dependency beyond the pinned registry.
    set(WEBFRONT_JASMINE_ARCHIVE_DIR "${_registry_archives}")
    # Each expected failure must fail for its own reason, which the runner names: WILL_FAIL would accept any failure.
    set(_reason_failed "Jasmine did not pass \\(status: failed\\)")
    set(_reason_pending "${_reason_failed}")
    set(_reason_unicode "${_reason_failed}")
    set(_reason_report-bounds "${_reason_failed}")
    set(_reason_broken "Jasmine did not pass \\(status: error\\)")
    set(_reason_close "exited without reporting a result")
    set(_reason_hang "timed out after 5 seconds")
    # A plain failure is one of the unicode specs, and an empty suite fails by the rule of pending ones (nothing executed).
    foreach(mode pass pending broken close hang unicode report-bounds)
        set(limit 30)
        if(mode STREQUAL "hang")
            set(limit 5)
        endif()
        webfront_add_jasmine_test(NAME ConsumerJasmine-${mode} TARGET jasmine_consumer
            FRONTEND "${WEBFRONT_WEBTEST_FRONTEND}" TIMEOUT ${limit}
            SPECS "${CMAKE_CURRENT_SOURCE_DIR}/jasmine-consumer/${mode}.spec.js"
            ARGS "${CMAKE_CURRENT_SOURCE_DIR}/jasmine-consumer")
        if(NOT mode STREQUAL "pass")
            set_tests_properties(ConsumerJasmine-${mode} PROPERTIES PASS_REGULAR_EXPRESSION "${_reason_${mode}}")
        endif()
        # A window that closes late fails the case like one that never does; the trace says when the engine asked for it (#1295).
        if(mode STREQUAL "close")
            set_tests_properties(ConsumerJasmine-close PROPERTIES FAIL_REGULAR_EXPRESSION "the page still runs at")
            set_property(TEST ConsumerJasmine-close APPEND PROPERTY ENVIRONMENT "WEBFRONT_STARTUP_TRACE=1")
        endif()
        # The shape of a report is the runner's own, the same on every system: these three have a check of their own (#966).
        if(mode MATCHES "^(pending|broken|report-bounds)$")
            set_tests_properties(ConsumerJasmine-${mode} PROPERTIES FIXTURES_SETUP ConsumerJasmineShapes)
        else()
            set_tests_properties(ConsumerJasmine-${mode} PROPERTIES FIXTURES_SETUP ConsumerJasmineRuns)
        endif()
    endforeach()
    # Native programs and temporary spaces of the specs (issue #445): the probe is the only program the owner authorizes,
    # next to a file that is not executable.
    add_dependencies(jasmine_consumer host_probe)
    set(_not_executable "${CMAKE_CURRENT_SOURCE_DIR}/jasmine-consumer/index.html")
    set(_reason_host-unauthorized "${_reason_failed}")
    set(_reason_host-timeout "${_reason_failed}")
    set(_reason_host-launch "${_reason_failed}")
    foreach(mode host host-denied host-unauthorized host-timeout host-launch)
        set(programs PROGRAMS "$<TARGET_FILE:host_probe>" "${_not_executable}")
        if(mode STREQUAL "host-denied")
            set(programs)
        elseif(mode STREQUAL "host-launch")
            set(programs PROGRAMS "${_not_executable}")
        endif()
        webfront_add_jasmine_test(NAME ConsumerJasmine-${mode} TARGET jasmine_consumer
            FRONTEND "${WEBFRONT_WEBTEST_FRONTEND}" TIMEOUT 60
            SPECS "${CMAKE_CURRENT_SOURCE_DIR}/jasmine-consumer/${mode}.spec.js"
            ARGS "${CMAKE_CURRENT_SOURCE_DIR}/jasmine-consumer"
            ${programs})
        if(mode STREQUAL "host-denied")
            # A grant in the inherited environment must not reach a test that has none.
            set_tests_properties(ConsumerJasmine-host-denied PROPERTIES ENVIRONMENT
                "WEBFRONT_JASMINE_HOST=${CMAKE_CURRENT_BINARY_DIR}/webfront-jasmine/ConsumerJasmine-host/host-$<CONFIG>.json")
        endif()
        if(DEFINED _reason_${mode})
            set_tests_properties(ConsumerJasmine-${mode} PROPERTIES PASS_REGULAR_EXPRESSION "${_reason_${mode}}")
        endif()
    endforeach()
    # Exercise the short timeout/error paths without a real stalled native operation (#504).
    set(_async_diagnostics "${CMAKE_CURRENT_SOURCE_DIR}/suite/specs/async-diagnostics.js")
    webfront_add_jasmine_test(NAME ConsumerJasmine-async-diagnostics TARGET jasmine_consumer
        FRONTEND "${WEBFRONT_WEBTEST_FRONTEND}" TIMEOUT 30
        SPECS "${_async_diagnostics}" "${CMAKE_CURRENT_SOURCE_DIR}/jasmine-consumer/async-diagnostics.spec.js"
        ARGS "${CMAKE_CURRENT_SOURCE_DIR}/jasmine-consumer")
    # Window capture (issue #468) is implemented by every embedded frontend.
    set(WEBFRONT_CAPTURE_FRONTENDS WebKitGTK WKWebView WebView2 CEF)
    if(WEBFRONT_WEBTEST_FRONTEND IN_LIST WEBFRONT_CAPTURE_FRONTENDS)
        webfront_add_jasmine_test(NAME ConsumerJasmine-capture TARGET jasmine_consumer
            FRONTEND "${WEBFRONT_WEBTEST_FRONTEND}" TIMEOUT 30
            SPECS "${CMAKE_CURRENT_SOURCE_DIR}/jasmine-consumer/capture.spec.js"
            ARGS "${CMAKE_CURRENT_SOURCE_DIR}/jasmine-consumer")
        # With visible windows, another test can occlude this view and throttle its timed image sequence on WebKit.
        set_tests_properties(ConsumerJasmine-capture PROPERTIES PROCESSORS 4)
        # File services of the engine (issue #451), shared by every embedded frontend.
        webfront_add_jasmine_test(NAME ConsumerJasmine-file-services TARGET jasmine_consumer
            FRONTEND "${WEBFRONT_WEBTEST_FRONTEND}" TIMEOUT 60
            SPECS "${_async_diagnostics}" "${CMAKE_CURRENT_SOURCE_DIR}/jasmine-consumer/file-services.spec.js"
            ARGS "${CMAKE_CURRENT_SOURCE_DIR}/jasmine-consumer")
        set_tests_properties(ConsumerJasmine-capture PROPERTIES FIXTURES_SETUP ConsumerCaptureRun)
        webfront_add_web_step(ConsumerJasmineCaptures TIMEOUT 15 REQUIRES ConsumerCaptureRun COMMAND "${CMAKE_COMMAND}"
            "-DDIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/webfront-jasmine/ConsumerJasmine-capture/captures"
            -P "${PROJECT_SOURCE_DIR}/test/cmake/CheckConsumerCaptures.cmake")
    endif()
    webfront_add_web_step(ConsumerJasmineReports TIMEOUT 15 REQUIRES ConsumerJasmineRuns COMMAND "${CMAKE_COMMAND}"
        "-DDIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/webfront-jasmine" "-DMODES=pass|unicode|close|hang"
        -P "${PROJECT_SOURCE_DIR}/test/cmake/CheckConsumerJasmineReports.cmake")
    webfront_add_web_step(ConsumerJasmineReportShapes TIMEOUT 15 REQUIRES ConsumerJasmineShapes COMMAND "${CMAKE_COMMAND}"
        "-DDIRECTORY=${CMAKE_CURRENT_BINARY_DIR}/webfront-jasmine" "-DMODES=pending|broken|report-bounds"
        -P "${PROJECT_SOURCE_DIR}/test/cmake/CheckConsumerJasmineReports.cmake")
    set(_suite_project "${CMAKE_CURRENT_BINARY_DIR}/web-suite-project")
    math(EXPR _suite_timeout "${WEBFRONT_FRONTEND_${WEBFRONT_WEBTEST_FRONTEND}_TEST_TIMEOUT} - 10")
    webfront_add_browser_tests(webtest "${WEBFRONT_WEBTEST_FRONTEND}" "${CMAKE_CURRENT_SOURCE_DIR}" frontend_lifecycle
        ARGUMENTS --project "${_suite_project}" --registry-dir "${_registry}" --timeout ${_suite_timeout}
                  -- test --timeout ${_suite_timeout})
    webfront_use_own_profile(${WEBFRONT_FRONTEND_${WEBFRONT_WEBTEST_FRONTEND}_TEST_NAME} jasmine)
    # The window cases again as a Wayland client, where a window has no position (#764): with a headless weston of their
    # own, only where weston is installed (the Linux CI image).
    if(WEBFRONT_WEBTEST_FRONTEND STREQUAL "WebKitGTK" AND TEST WebKitGTKLifecycle-window-services)
        find_program(WEBFRONT_WESTON_EXECUTABLE weston)
        if(WEBFRONT_WESTON_EXECUTABLE)
            foreach(_mode window-services window-persistence)
                add_test(NAME WebKitGTKWayland-${_mode} COMMAND "${PROJECT_SOURCE_DIR}/test/tools/WithWeston.sh"
                    "${WEBFRONT_WESTON_EXECUTABLE}" "$<TARGET_FILE:frontend_lifecycle>" ${_mode})
                webfront_set_browser_test_properties(WebKitGTKWayland-${_mode} "${CMAKE_CURRENT_SOURCE_DIR}"
                    "${WEBFRONT_FRONTEND_WebKitGTK_TEST_TIMEOUT}")
                webfront_configure_webkitgtk_test(WebKitGTKWayland-${_mode})
                set_property(TEST WebKitGTKWayland-${_mode} APPEND PROPERTY ENVIRONMENT WEBFRONT_TEST_WAYLAND=1)
            endforeach()
        endif()
    endif()
    # The specs that depend on the transport (suite/specs/tls-specs.mjs), over HTTPS in a program of its own with few
    # callbacks: compiling the sources of webtest a second time would instantiate every one of them again (#977).
    if(WEBFRONT_WEBTEST_FRONTEND STREQUAL "CEF" AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        webfront_find_xvfb(_tls_xvfb)
        set(_tls_fixture "${CMAKE_CURRENT_SOURCE_DIR}/fixtures/tls")
        file(STRINGS "${_tls_fixture}/spki.txt" _tls_spki LIMIT_COUNT 1)
        webfront_add_test_program(webtest_tls TlsBrowserTest.cpp WITH_WEBTEST DEFINITIONS WEBFRONT_TEST_TLS_FIXTURE="${_tls_fixture}")
    endif()
else()
    webfront_add_browser_tests(webtest "${WEBFRONT_WEBTEST_FRONTEND}" "${CMAKE_CURRENT_SOURCE_DIR}" frontend_lifecycle SKIP_JASMINE)
endif()

# The pinned bootstrap environment is downloaded and verified at configure time (or taken from WEBFRONT_BOOTSTRAP_DIR on a
# machine without network access); webfront-wf runs wf commands without interaction from it, or from an environment passed
# explicitly (the one built from the current sources).
include(WebFrontBootstrap)
if(${WEBFRONT_FRONTEND_${WEBFRONT_WEBTEST_FRONTEND}_OPTION}
   AND CMAKE_SYSTEM_NAME IN_LIST WEBFRONT_FRONTEND_${WEBFRONT_WEBTEST_FRONTEND}_TEST_PLATFORMS)
    webfront_provision_bootstrap(WEBFRONT_BOOTSTRAP_ARCHIVE URL "${WEBFRONT_BOOTSTRAP_URL}"
        INTEGRITY "${WEBFRONT_BOOTSTRAP_INTEGRITY}" DESTINATION "${CMAKE_BINARY_DIR}/bootstrap" LOCAL_DIR "${WEBFRONT_BOOTSTRAP_DIR}")
    # `--environment sources` is what the SelfBuild test wrote: the environment, and the packages it provides, of these sources.
    webfront_add_test_program(webfront-wf ../driver/WebFrontWf.cpp DRIVER DEFINITIONS WEBFRONT_SOURCES_ENVIRONMENT="${_self_project}/build-distribution"
        WEBFRONT_BOOTSTRAP_ARCHIVE="${WEBFRONT_BOOTSTRAP_ARCHIVE}" WEBFRONT_BOOTSTRAP_INTEGRITY="${WEBFRONT_BOOTSTRAP_INTEGRITY}")
    # webtest runs its suite in the same bootstrap environment.
    target_compile_definitions(webtest PRIVATE
        WEBFRONT_BOOTSTRAP_ARCHIVE="${WEBFRONT_BOOTSTRAP_ARCHIVE}" WEBFRONT_BOOTSTRAP_INTEGRITY="${WEBFRONT_BOOTSTRAP_INTEGRITY}")
endif()

# Exercise actual CEF command IDs, context-menu filtering and DevTools creation in the vendored runtime.
if(WEBFRONT_EMBED_CEF AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    webfront_add_test_program(cef_content_policy CEFContentPolicy.cpp WITH_WEBTEST)
    webfront_find_xvfb(_policy_xvfb)
    if(_policy_xvfb)
        add_test(NAME CEFContentPolicy COMMAND "${_policy_xvfb}" -a $<TARGET_FILE:cef_content_policy>)
        webfront_set_browser_test_properties(CEFContentPolicy "${CMAKE_CURRENT_SOURCE_DIR}" 45)
    endif()
    # The messages between the processes of CEF, against the HTML bridge (ADR-017): the contracts in CTest, the measure by hand.
    webfront_add_test_program(cef_transport_contracts CEFTransportBenchmark.cpp WITH_WEBTEST DEFINITIONS WEBFRONT_TRANSPORT_CONTRACTS_ONLY)
    webfront_add_test_program(cef_transport_benchmark CEFTransportBenchmark.cpp EXCLUDE_FROM_ALL)
    if(_policy_xvfb)
        add_test(NAME CEFTransportContracts COMMAND "${_policy_xvfb}" -a $<TARGET_FILE:cef_transport_contracts>)
        webfront_set_browser_test_properties(CEFTransportContracts "${CMAKE_CURRENT_SOURCE_DIR}" 60)
    endif()
    # File chooser and downloads (issue #451).
    webfront_add_test_program(cef_offscreen CEFOffscreenTest.cpp WITH_WEBTEST)
    if(_policy_xvfb)
        add_test(NAME CEFOffscreen COMMAND "${_policy_xvfb}" -a $<TARGET_FILE:cef_offscreen>)
        webfront_set_browser_test_properties(CEFOffscreen "${CMAKE_CURRENT_SOURCE_DIR}" 120)
        add_test(NAME CEFOffscreen-x11 COMMAND "${_policy_xvfb}" -a $<TARGET_FILE:cef_offscreen> x11)
        webfront_set_browser_test_properties(CEFOffscreen-x11 "${CMAKE_CURRENT_SOURCE_DIR}" 60)
    endif()
    webfront_add_test_program(cef_offscreen_rendering CEFOffscreenRendering.cpp WITH_WEBTEST)
    if(_policy_xvfb)
        add_test(NAME CEFOffscreenRendering COMMAND "${_policy_xvfb}" -a $<TARGET_FILE:cef_offscreen_rendering>)
        webfront_set_browser_test_properties(CEFOffscreenRendering "${CMAKE_CURRENT_SOURCE_DIR}" 180)
        set_tests_properties(CEFOffscreenRendering PROPERTIES SKIP_RETURN_CODE 77)  # the loss of the GPU process needs one to stop
    endif()
    # The example that composes a windowless view with a Vulkan scene, run on a virtual display: the uploaded path, and the
    # refusal of shared images where there is no accelerated painting (docs/NATIVE_RENDERING_EXAMPLE.md).
    if(WEBFRONT_ENABLE_NATIVE_RENDERING AND UNIX AND NOT APPLE AND _policy_xvfb)
        find_package(Vulkan QUIET)
        find_package(X11 QUIET)
        if(Vulkan_FOUND AND X11_FOUND)
            webfront_add_test_program(native_interface "${PROJECT_SOURCE_DIR}/examples/native-rendering/InterfaceComposition.cpp" WITH_WEBTEST)
            target_link_libraries(native_interface PRIVATE Vulkan::Vulkan X11::X11)
            webfront_link_graphics(native_interface)
            target_compile_options(native_interface PRIVATE $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wno-missing-field-initializers>)
            add_test(NAME NativeRenderingInterfaceUpload COMMAND "${_policy_xvfb}" -a $<TARGET_FILE:native_interface> --cpu --block --popup --resize --seconds 2)
            add_test(NAME NativeRenderingInterfaceRecord COMMAND "${_policy_xvfb}" -a $<TARGET_FILE:native_interface> --cpu --inputs --size 800x450 --seconds 1
                                                                 --measure "${CMAKE_CURRENT_BINARY_DIR}/interface-record")
            # The device is lost by injection: a real reset of the GPU would take the desktop with it.
            add_test(NAME NativeRenderingInterfaceDeviceLoss COMMAND "${_policy_xvfb}" -a $<TARGET_FILE:native_interface> --cpu --lose-device --popup --seconds 1)
            add_test(NAME NativeRenderingInterfaceFallback
                COMMAND ${CMAKE_COMMAND} -E env --unset=WAYLAND_DISPLAY "${_policy_xvfb}" -a $<TARGET_FILE:native_interface> --fallback --seconds 2)
            foreach(mode Upload Record DeviceLoss Fallback)
                webfront_set_browser_test_properties(NativeRenderingInterface${mode} "${CMAKE_CURRENT_SOURCE_DIR}" 120)
                set_tests_properties(NativeRenderingInterface${mode} PROPERTIES SKIP_RETURN_CODE 77)
            endforeach()
            # The GPU of the machine, if it has one: the browser's shared images under a private GNOME Shell, their proof, and the
            # fallback once a device that cannot read them refused the proof, for that cause only. Skipped without a GPU;
            # on a supported one, shared images that do not work are a failure (#1075).
            add_test(NAME NativeRenderingInterfaceShared COMMAND "${PROJECT_SOURCE_DIR}/test/tools/WithGnomeShell.sh" --xwayland
                $<TARGET_FILE:native_interface> --supported RADV --popup --resize --seconds 2)
            add_test(NAME NativeRenderingInterfaceSharedRefused COMMAND "${PROJECT_SOURCE_DIR}/test/tools/WithGnomeShell.sh" --xwayland
                $<TARGET_FILE:native_interface> --device llvmpipe --fallback --expect-refusal "the browser paints on another GPU" --seconds 1)
            foreach(mode Shared SharedRefused)
                webfront_set_browser_test_properties(NativeRenderingInterface${mode} "${CMAKE_CURRENT_SOURCE_DIR}" 120)
                set_tests_properties(NativeRenderingInterface${mode} PROPERTIES SKIP_RETURN_CODE 77)
            endforeach()
            # Real keys through a real input method, IBus, on an X server and a session bus of their own: a table with candidates, and
            # the dead keys of a layout. Skipped where IBus or its table is not installed (#1077).
            foreach(case "table|table:cangjie5|1" "table-scaled|table:cangjie5|2" "compose|xkb:us:intl:eng|1")
                string(REPLACE "|" ";" case "${case}")
                list(GET case 0 mode)
                list(GET case 1 engine)
                list(GET case 2 scale)
                string(REGEX REPLACE "-.*" "" check "${mode}")
                add_test(NAME NativeRenderingInterfaceIbus-${mode} COMMAND "${PROJECT_SOURCE_DIR}/test/tools/WithIbus.sh" "${engine}"
                    $<TARGET_FILE:native_interface> --cpu --seconds 1 --ime-check ${check} --scale ${scale})
                webfront_set_browser_test_properties(NativeRenderingInterfaceIbus-${mode} "${CMAKE_CURRENT_SOURCE_DIR}" 120)
                set_tests_properties(NativeRenderingInterfaceIbus-${mode} PROPERTIES SKIP_RETURN_CODE 77)
            endforeach()
        else()
            message(STATUS "Native rendering: no Vulkan loader or Xlib found, the composition of a windowless view is not tested")
        endif()
    endif()
    webfront_add_test_program(cef_offscreen_input CEFOffscreenInput.cpp WITH_WEBTEST)
    if(_policy_xvfb)
        foreach(mode page regions)
            add_test(NAME CEFOffscreenInput-${mode} COMMAND "${_policy_xvfb}" -a $<TARGET_FILE:cef_offscreen_input> ${mode})
            webfront_set_browser_test_properties(CEFOffscreenInput-${mode} "${CMAKE_CURRENT_SOURCE_DIR}" 180)
        endforeach()
    endif()
    webfront_add_test_program(cef_file_services CEFFileServices.cpp WITH_WEBTEST)
    if(_policy_xvfb)
        foreach(mode download choose cancel dialogs hold)
            add_test(NAME CEFFileServices-${mode} COMMAND "${_policy_xvfb}" -a $<TARGET_FILE:cef_file_services> ${mode})
            webfront_set_browser_test_properties(CEFFileServices-${mode} "${CMAKE_CURRENT_SOURCE_DIR}" 60)
        endforeach()
    endif()
endif()

# The windowless view on macOS, in application bundles as CEF asks: pixels in memory, then the IOSurface that Metal reads (#1074).
# On the machine's own GPU and session; CEF is not built on macOS by CI.
if(WEBFRONT_EMBED_CEF AND APPLE)
    foreach(case "cef_offscreen|CEFOffscreenTest|upload|shared" "cef_offscreen_rendering|CEFOffscreenRendering|upload|shared"
            "cef_offscreen_input|CEFOffscreenInput|page|regions")
        string(REPLACE "|" ";" case "${case}")
        list(POP_FRONT case target source)
        string(REGEX REPLACE "Test$" "" name "${source}")
        webfront_add_test_program(${target} ${source}.cpp)
        string(REPLACE "_" "-" identifier "${target}")
        set_target_properties(${target} PROPERTIES MACOSX_BUNDLE TRUE MACOSX_BUNDLE_GUI_IDENTIFIER "org.webfront.tests.${identifier}")
        target_link_libraries(${target} PRIVATE "-framework AppKit" "-framework Metal" "-framework IOSurface")
        foreach(mode IN LISTS case)
            add_test(NAME ${name}-${mode} COMMAND ${target} ${mode})
            webfront_set_browser_test_properties(${name}-${mode} "${CMAKE_CURRENT_SOURCE_DIR}" 180)
        endforeach()
    endforeach()
    set_tests_properties(CEFOffscreenRendering-upload PROPERTIES SKIP_RETURN_CODE 77)  # the loss of the GPU process needs one to stop
    # The example that composes that view with a Metal scene, in a window on screen (docs/NATIVE_RENDERING_EXAMPLE.md).
    if(WEBFRONT_ENABLE_NATIVE_RENDERING AND WEBFRONT_BUILD_EXAMPLES)  # built after this directory
        add_test(NAME NativeRenderingInterfaceUpload COMMAND WebFrontNativeInterface --cpu --block --popup --resize --seconds 2)
        add_test(NAME NativeRenderingInterfaceShared COMMAND WebFrontNativeInterface --block --popup --resize --seconds 2)
        add_test(NAME NativeRenderingInterfaceGpuLoss COMMAND WebFrontNativeInterface --kill-gpu-process --seconds 1)
        add_test(NAME NativeRenderingInterfaceFallback COMMAND WebFrontNativeInterface --no-acceleration --fallback --seconds 1)
        foreach(mode Upload Shared GpuLoss Fallback)
            webfront_set_browser_test_properties(NativeRenderingInterface${mode} "${CMAKE_CURRENT_SOURCE_DIR}" 120)
            # One at a time: a window that another covers is given no image to draw into.
            set_tests_properties(NativeRenderingInterface${mode} PROPERTIES SKIP_RETURN_CODE 77 RUN_SERIAL TRUE)
        endforeach()
    endif()
endif()

# The windowless view on Windows: pixels in memory, then the D3D11 texture that Vulkan reads (#1073). On the machine's own GPU; CEF is
# not built on Windows by CI.
if(WEBFRONT_EMBED_CEF AND WIN32)
    find_package(Vulkan REQUIRED)
    foreach(case "cef_offscreen|CEFOffscreenTest|upload|shared|elsewhere" "cef_offscreen_rendering|CEFOffscreenRendering|upload|shared"
            "cef_offscreen_input|CEFOffscreenInput|page|regions")
        string(REPLACE "|" ";" case "${case}")
        list(POP_FRONT case target source)
        string(REGEX REPLACE "Test$" "" name "${source}")
        webfront_add_test_program(${target} ${source}.cpp)
        target_link_libraries(${target} PRIVATE Vulkan::Vulkan d3d11 dxgi)
        foreach(mode IN LISTS case)
            add_test(NAME ${name}-${mode} COMMAND ${target} ${mode})
            webfront_set_browser_test_properties(${name}-${mode} "${CMAKE_CURRENT_SOURCE_DIR}" 180)
        endforeach()
    endforeach()
    # Its characters outside ASCII, whatever the code page of the machine.
    target_compile_options(cef_offscreen_input PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
    set_tests_properties(CEFOffscreenRendering-upload PROPERTIES SKIP_RETURN_CODE 77)  # the loss of the GPU process needs one to stop
    # The example that composes that view with a Vulkan scene, in a window on screen (docs/NATIVE_RENDERING_EXAMPLE.md).
    if(WEBFRONT_ENABLE_NATIVE_RENDERING AND WEBFRONT_BUILD_EXAMPLES)  # built after this directory
        add_test(NAME NativeRenderingInterfaceUpload COMMAND WebFrontNativeInterface --cpu --block --popup --resize --seconds 2)
        add_test(NAME NativeRenderingInterfaceShared COMMAND WebFrontNativeInterface --block --popup --resize --seconds 2)
        add_test(NAME NativeRenderingInterfaceDeviceLoss COMMAND WebFrontNativeInterface --lose-device --popup --seconds 1)
        add_test(NAME NativeRenderingInterfaceGpuLoss COMMAND WebFrontNativeInterface --kill-gpu-process --seconds 1)
        add_test(NAME NativeRenderingInterfaceFallback COMMAND WebFrontNativeInterface --no-acceleration --fallback --seconds 1)
        foreach(mode Upload Shared DeviceLoss GpuLoss Fallback)
            webfront_set_browser_test_properties(NativeRenderingInterface${mode} "${CMAKE_CURRENT_SOURCE_DIR}" 120)
            set_tests_properties(NativeRenderingInterface${mode} PROPERTIES SKIP_RETURN_CODE 77)
        endforeach()
    endif()
endif()

if(_browser_tests_available)
    webfront_add_test_program(developer_integration DeveloperTest.cpp)
    # The programs that open a window run under Xvfb on Linux for the frontends that need it.
    set(_developer_xvfb_prefix "")
    if(WEBFRONT_FRONTEND_${WEBFRONT_WEBTEST_FRONTEND}_XVFB_LINUX AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
        webfront_find_xvfb(_developer_xvfb)
        if(NOT _developer_xvfb)
            message(FATAL_ERROR "Developer browser integration requires xvfb-run on this frontend")
        endif()
        set(_developer_xvfb_prefix "${_developer_xvfb}" -a)
    endif()
    # Each part is a process with its own project, origin and visible window; CTest runs them side by side.
    foreach(_part app scripts typescript jasmine terminal workspace hot)
        set(_name DeveloperBrowserIntegration)
        if(NOT _part STREQUAL "app")
            set(_name DeveloperBrowserIntegration-${_part})
        endif()
        webfront_add_web_step(${_name} TIMEOUT 180 REQUIRES DeveloperFixtures PROPERTIES WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            COMMAND ${_developer_xvfb_prefix} $<TARGET_FILE:developer_integration>
                "${_fixtures}" "${CMAKE_CURRENT_BINARY_DIR}/developer-generated" --part=${_part})
        webfront_use_own_profile(${_name} developer-${_part})
        if(WEBFRONT_WEBTEST_FRONTEND STREQUAL "CEF")
            set_tests_properties(${_name} PROPERTIES RESOURCE_LOCK webfront_port_9002)
        endif()
    endforeach()
    # The driver on the environment built from the current sources: statuses, output and reports reach CTest.
    if(TARGET webfront-wf)
        set(_wf_project "${CMAKE_CURRENT_BINARY_DIR}/wf-driver-project")
        set(_wf_run "${CMAKE_COMMAND}" -DROOT=${PROJECT_SOURCE_DIR} -DDRIVER=$<TARGET_FILE:webfront-wf>
            -DPROJECT=${_wf_project} -DWORK=${CMAKE_CURRENT_BINARY_DIR}/wf-driver-work
            -DENVIRONMENT=${_fixtures}/environment.tgz -DPROVISION=${_fixtures}/provision.json
            -DREGISTRY=${_registry})
        set(_wf_run ${_developer_xvfb_prefix} ${_wf_run})
        webfront_add_web_step(WfDriverProject PROVIDES WfDriverProject COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${PROJECT_SOURCE_DIR}/test/fixtures/wf-project -DPROJECT=${_wf_project} -P ${PROJECT_SOURCE_DIR}/test/cmake/PrepareWfProject.cmake)

        # webfront_add_driver_test(<name> <expected status> <wf command words separated by |, commands of one session by |--then|>
        #     [OUTPUT <regex>] [REPORT <regex>] [EXPECT_FILE <relative path>] [COMMAND_TIMEOUT <seconds>] [FORGE <protocol>:<api>]
        #     [MANIFEST_DIR <dir>] [EXPECT_PRESENT <paths>] [EXPECT_ABSENT <paths>] [ENVIRONMENT <archive> INTEGRITY <sri>]
        #     [FRESH_PROJECT <dir>] [PROJECT_DIR <dir>] [RENAME_ENTRY <module>] [PINNED] [NO_REGISTRY] [SLEEP_ENVIRONMENT]
        #     [TIMEOUT <seconds>] [DRIVER_TIMEOUT <seconds>] [LOCK <resource>] [OWN_FIXTURES] [REQUIRES <fixtures>...] [PROVIDES <fixture>]):
        # every wf command of the tests. The environment is the one built from the sources unless PINNED (the bootstrap
        # environment provisioned at configure time); NO_REGISTRY drops the local registry. The test requires the driver's
        # project and the developer fixtures unless OWN_FIXTURES, and locks its project unless LOCK names another resource.
        # The driver's own limit leaves CTest's TIMEOUT (120 s by default) twenty seconds to see it report.
        function(webfront_add_driver_test name status command)
            cmake_parse_arguments(ARG "PINNED;NO_REGISTRY;SLEEP_ENVIRONMENT;OWN_FIXTURES"
                "OUTPUT;REPORT;EXPECT_FILE;TIMEOUT;DRIVER_TIMEOUT;COMMAND_TIMEOUT;FORGE;ENVIRONMENT;INTEGRITY;FRESH_PROJECT;PROJECT_DIR;MANIFEST_DIR;EXPECT_PRESENT;EXPECT_ABSENT;RENAME_ENTRY;LOCK;PROVIDES"
                "REQUIRES" ${ARGN})
            set(options -DWORK=${CMAKE_CURRENT_BINARY_DIR}/wf-driver-work/${name} -DEXPECT_STATUS=${status} "-DCOMMAND=${command}" -DPROFILE=${CMAKE_CURRENT_BINARY_DIR}/wf-profiles/${name})
            foreach(option OUTPUT REPORT)
                if(ARG_${option})
                    list(APPEND options "-DEXPECT_${option}=${ARG_${option}}")
                endif()
            endforeach()
            foreach(option COMMAND_TIMEOUT FORGE ENVIRONMENT INTEGRITY FRESH_PROJECT RENAME_ENTRY EXPECT_FILE MANIFEST_DIR EXPECT_PRESENT EXPECT_ABSENT)
                if(ARG_${option})
                    list(APPEND options "-D${option}=${ARG_${option}}")
                endif()
            endforeach()
            if(ARG_PROJECT_DIR)
                # Appended after the default project of _wf_run, which it replaces.
                list(APPEND options "-DPROJECT=${ARG_PROJECT_DIR}")
            endif()
            if(ARG_SLEEP_ENVIRONMENT)
                list(APPEND options -DSLEEP_ENVIRONMENT=ON)
            endif()
            if(ARG_PINNED)
                list(APPEND options -DENVIRONMENT= -DINTEGRITY=)
            endif()
            if(ARG_NO_REGISTRY)
                list(APPEND options -DREGISTRY=)
            endif()
            if(NOT ARG_TIMEOUT)
                set(ARG_TIMEOUT 120)
            endif()
            if(NOT ARG_DRIVER_TIMEOUT)
                math(EXPR ARG_DRIVER_TIMEOUT "${ARG_TIMEOUT} - 20")
            endif()
            list(APPEND options -DTIMEOUT=${ARG_DRIVER_TIMEOUT})
            add_test(NAME ${name} COMMAND ${_wf_run} ${options} -P ${PROJECT_SOURCE_DIR}/test/cmake/RunWfDriver.cmake)
            webfront_set_browser_test_properties(${name} "${CMAKE_CURRENT_SOURCE_DIR}" ${ARG_TIMEOUT})
            if(NOT ARG_LOCK)
                set(ARG_LOCK "${_wf_project}")
                if(ARG_PROJECT_DIR)
                    set(ARG_LOCK "${ARG_PROJECT_DIR}")
                elseif(ARG_FRESH_PROJECT)
                    set(ARG_LOCK "${ARG_FRESH_PROJECT}")
                endif()
            endif()
            if(NOT ARG_OWN_FIXTURES)
                list(PREPEND ARG_REQUIRES WfDriverProject DeveloperFixtures)
            endif()
            set_tests_properties(${name} PROPERTIES FIXTURES_REQUIRED "${ARG_REQUIRES}" RESOURCE_LOCK "${ARG_LOCK}")
            if(ARG_PROVIDES)
                set_tests_properties(${name} PROPERTIES FIXTURES_SETUP ${ARG_PROVIDES})
            endif()
        endfunction()

        # The fixture manifest has no jasmine-core: wf test asks for it, and wf install resolves it from the local registry.
        webfront_add_driver_test(WfDriverInstall 0 "install|jasmine-core" OUTPUT "Installed 1 packages" PROVIDES WfDriverInstalled)
        # A failing command: its status, its output and the structured report reach CTest.
        webfront_add_driver_test(WfDriverTestFails 1 "test|fails" OUTPUT "FAILED: 1 spec, 1 failure" REPORT "\"failed\":1" REQUIRES WfDriverInstalled)
        # A run that the driver's limit ends, before wf test reports its own stage, still names the spec in progress (#730).
        webfront_add_driver_test(WfDriverTestStage 71 "test|hangs"
            OUTPUT "time limit of the driver elapsed \\(wf test stage: specs running, 0 specs done, in arithmetic hangs on purpose\\)"
            COMMAND_TIMEOUT 30 REQUIRES WfDriverInstalled)
        # The entry module is the one environment.json declares, not a fixed name.
        webfront_add_driver_test(WfDriverRenamedEntry 0 "list" RENAME_ENTRY runner.mjs)
        # The application may keep the manifest and the lock in a directory of the project: wf init, then wf install, write there
        # and leave the project root alone. An unsafe directory is a usage error, which
        # the unit scenario of the driver's limits checks (test/unit/WfDriverTests.cpp).
        webfront_add_driver_test(WfDriverManifestDirectory 0 "init" MANIFEST_DIR config/wf OUTPUT "Created config/wf/webfront.project.json"
            FRESH_PROJECT "${CMAKE_CURRENT_BINARY_DIR}/wf-driver-manifest-dir" EXPECT_PRESENT "config/wf/webfront.project.json"
            EXPECT_ABSENT "webfront.project.json" PROVIDES WfDriverManifestDirectoryInitialized)
        webfront_add_driver_test(WfDriverManifestDirectoryInstall 0 "install|jasmine-core" MANIFEST_DIR config/wf OUTPUT "Installed 1 packages"
            PROJECT_DIR "${CMAKE_CURRENT_BINARY_DIR}/wf-driver-manifest-dir" REQUIRES WfDriverManifestDirectoryInitialized
            EXPECT_PRESENT "config/wf/webfront-packages.lock.json" EXPECT_ABSENT "webfront-packages.lock.json|webfront.project.json")
        webfront_add_driver_test(WfDriverUnknownCommand 1 "nosuchcommand" OUTPUT "nosuchcommand")
        # What a script writes to its console before it ends reaches the result of the command.
        webfront_add_driver_test(WfDriverScriptOutput 0 "run|echo|one|two" OUTPUT "echo says one two")
        # Bound browser/bootstrap startup separately from the four-second command watchdog.
        # The fixture deliberately mounts slowly and records that the command actually began.
        webfront_add_driver_test(WfDriverTimeout 71 "run|sleep" OUTPUT "time limit of the driver" DRIVER_TIMEOUT 100 COMMAND_TIMEOUT 4 EXPECT_FILE sleep.started SLEEP_ENVIRONMENT)
        # A page that blocks its script cannot close itself: the driver closes the window natively and still reports.
        webfront_add_driver_test(WfDriverBlockedPage 71 "run|block" OUTPUT "time limit of the driver" DRIVER_TIMEOUT 100 COMMAND_TIMEOUT 4 EXPECT_FILE block.started SLEEP_ENVIRONMENT)
        webfront_add_driver_test(WfDriverWrongIntegrity 70 "list" OUTPUT "Integrity check failed"
            INTEGRITY "sha512-AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA==")
        webfront_add_driver_test(WfDriverMissingArchive 70 "list" OUTPUT "archive not found"
            ENVIRONMENT "${CMAKE_CURRENT_BINARY_DIR}/wf-driver-work/absent.tgz")
        # The versions an environment declares are checked against those of the application; the message for the protocol is that
        # of the same function (test/developer/specs/environment-specs.mjs).
        webfront_add_driver_test(WfDriverIncompatibleApi 70 "list" OUTPUT "api version 2, this application supports 1" FORGE "1:2")
        # Usage errors are reported before an engine starts (#628): this case runs without Xvfb, so that it does not
        # depend on a display server starting. The unit scenarios of the driver check each refused option.
        webfront_add_web_step(WfDriverUsage PROPERTIES PASS_REGULAR_EXPRESSION "A wf command is required"
            COMMAND $<TARGET_FILE:webfront-wf> --project "${_wf_project}")

        # The developer journey (#316), from the environment built from the sources and the local registry, on one project in an
        # empty directory: wf create, init, install, check, test, build, embed; the embedded application is then compiled
        # and run from an empty directory. wf preview and wf dev need the page of the terminal: DeveloperBrowserIntegration
        # runs them, on the same engine. The commands that nothing separates share one session, up to the first that fails
        # (#966): each start of the browser and of the environment costs more than most commands.
        # Short: on Windows the cache of jasmine-core holds a path of 262 characters under test/web/journey-project, beyond MAX_PATH.
        set(_journey "${CMAKE_BINARY_DIR}/jp")
        function(webfront_add_journey_step name status command)
            webfront_add_driver_test(${name} ${status} "${command}" PROJECT_DIR "${_journey}" ${ARGN})
        endfunction()
        # The packages of the starter: the application, its types, the type checker and the specs' runner. @types archives are
        # rooted at the package name, not at package/.
        webfront_add_driver_test(JourneyStart 0
            "create|life|--then|init|--then|install|react@19.3.1|react-dom@19.3.1|typescript@5.9.3|@types/react@19.3.0|@types/react-dom@19.3.0|jasmine-core@7.0.2"
            OUTPUT "Created ui\\..*Created webfront.project.json.*Installed 8 packages" FRESH_PROJECT "${_journey}" PROVIDES JourneyInstalled)
        # The files the starter lacks.
        webfront_add_web_step(JourneyFiles REQUIRES JourneyInstalled PROVIDES JourneyConfigured COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${PROJECT_SOURCE_DIR}/test/fixtures/journey -DPROJECT=${_journey} -P ${PROJECT_SOURCE_DIR}/test/cmake/PrepareJourney.cmake)
        # The TypeScript declaration that C++ generates from a type description (#383), which ui/settings.ts imports:
        # wf check verifies the starter's module, that one and the declaration.
        # Built with webtest: the CEF job and the documented commands build only webtest and the driver.
        add_dependencies(webtest forms_declaration mcp_declarations)
        webfront_add_web_step(JourneyDeclaration REQUIRES JourneyConfigured PROVIDES JourneyDeclared
            COMMAND $<TARGET_FILE:forms_declaration> "${_journey}/ui/generated/settings.d.ts")
        # The declarations of the tools of an application's MCP for a script (ADR-032, #945), with the script that uses them.
        webfront_add_web_step(JourneyMcpDeclarations REQUIRES JourneyDeclared PROVIDES JourneyMcpDeclared
            COMMAND $<TARGET_FILE:mcp_declarations> "${_journey}/ui/generated/mcp-tools.d.ts")
        # The last command writes the declarations of the C++ functions (#755), here the driver's own: used by the next wf check,
        # and refused once they no longer match the application.
        webfront_add_journey_step(JourneyBuild 0 "check|--then|test|--then|build|--then|embed|LifeUI|--then|bindings"
            OUTPUT "No type errors in 5 project files \\(TypeScript 5\\.9\\.3\\).*PASSED: 2 specs.*Build ready.*Generated generated/LifeUI.hpp.*Generated ui/webfront-bindings\\.d\\.ts"
            TIMEOUT 240 REQUIRES JourneyMcpDeclared PROVIDES JourneyEmbedded)
        webfront_add_web_step(JourneyBindingsUsage REQUIRES JourneyEmbedded PROVIDES JourneyBindingsUsed LOCK "${_journey}"
            COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_SOURCE_DIR}/test/fixtures/journey-bindings "${_journey}")
        webfront_add_journey_step(JourneyBindingsCheck 0 "check" OUTPUT "No type errors" REQUIRES JourneyBindingsUsed PROVIDES JourneyBindingsChecked)
        webfront_add_web_step(JourneyBindingsAge REQUIRES JourneyBindingsChecked PROVIDES JourneyBindingsAged LOCK "${_journey}"
            COMMAND ${CMAKE_COMMAND} -DFILE=${_journey}/ui/webfront-bindings.d.ts -P ${PROJECT_SOURCE_DIR}/test/cmake/AgeBindings.cmake)
        webfront_add_journey_step(JourneyBindingsStale 1 "check" OUTPUT "ui/webfront-bindings\\.d\\.ts is stale" REQUIRES JourneyBindingsAged PROVIDES JourneyBindingsDone)

        # Errors of the same project: a script outside its permissions, a cache that is not there, a lock that is out of date.
        webfront_add_journey_step(JourneyPermissionDenied 1 "run|denied" OUTPUT "Permission denied: writing ui/main\\.tsx" REQUIRES JourneyEmbedded)
        # After the bindings steps, which type-check with the packages of that cache.
        webfront_add_web_step(JourneyEmptyCache REQUIRES JourneyEmbedded JourneyBindingsDone PROVIDES JourneyCacheEmptied
            COMMAND ${CMAKE_COMMAND} -E remove_directory "${_journey}/.webfront/developer/packages")
        webfront_add_journey_step(JourneyOfflineMissing 1 "restore|--offline" OUTPUT "react@19\\.3\\.1 \\(missing\\)" REQUIRES JourneyCacheEmptied PROVIDES JourneyCacheChecked)
        webfront_add_journey_step(JourneyRestore 0 "restore|--then|restore|--offline"
            OUTPUT "Restored 8 of 8 packages.*Cache verified offline: 8 packages" REQUIRES JourneyCacheChecked)

        # The store starter (#767), without a UI library or any dependency of its own: created, type-checked, tested and
        # embedded as `wf create store` wrote it.
        set(_store_starter "${CMAKE_BINARY_DIR}/jps")
        webfront_add_driver_test(StoreStarterStart 0
            "create|store|--then|init|--then|install|typescript@5.9.3|jasmine-core@7.0.2|axe-core@4.10.3"
            OUTPUT "Created ui\\..*Created webfront.project.json.*Installed 3 packages" FRESH_PROJECT "${_store_starter}"
            PROVIDES StoreStarterInstalled)
        webfront_add_web_step(StoreStarterFiles REQUIRES StoreStarterInstalled PROVIDES StoreStarterConfigured LOCK "${_store_starter}"
            COMMAND ${CMAKE_COMMAND} -DSOURCE=${PROJECT_SOURCE_DIR}/test/fixtures/journey-store -DPROJECT=${_store_starter}
                -P ${PROJECT_SOURCE_DIR}/test/cmake/PrepareStoreStarter.cmake)
        webfront_add_driver_test(StoreStarterBuild 0 "check|--then|test|--then|embed|AppUI|--then|embed|AppUI|--check"
            OUTPUT "No type errors.*PASSED: 3 specs.*Generated generated/AppUI.hpp.*generated/AppUI.hpp is up to date" PROJECT_DIR "${_store_starter}"
            REQUIRES StoreStarterConfigured)

        # The application of the journey, from the header its wf embed generated.
        # The maintained Life application compiled with that header, then run from an empty directory, without a project root,
        # a bootstrap or a network. The build serializes nested builds and the browser programs of the shared build tree,
        # while independent unit tests may run.
        webfront_add_test_program(life_journey LifeEmbeddedTest.cpp EXCLUDE_FROM_ALL DEFINITIONS
            WEBFRONT_LIFE_ASSETS_HEADER="${_journey}/generated/LifeUI.hpp")
        # Without the compiler cache it takes about 105 s on Windows, and 1.9 times more on a slow runner: the limit of the consumers.
        webfront_add_web_step(JourneyEmbeddedBuild TIMEOUT 600 REQUIRES JourneyEmbedded PROVIDES JourneyEmbeddedBuild LOCK webfront_build_tree
            PROPERTIES PROCESSORS 2 COMMAND ${CMAKE_COMMAND} --build "${CMAKE_BINARY_DIR}" --config $<CONFIG> --target life_journey --parallel 2)
        add_test(NAME JourneyEmbeddedRun COMMAND ${_developer_xvfb_prefix} $<TARGET_FILE:life_journey>)
        webfront_set_browser_test_properties(JourneyEmbeddedRun "${CMAKE_CURRENT_SOURCE_DIR}" 60)
        set_tests_properties(JourneyEmbeddedRun PROPERTIES FIXTURES_REQUIRED JourneyEmbeddedBuild)
        set(_journey_targets life_journey)

        # The Jasmine suite of webtest: a fresh copy of the project, its dependencies installed from the local registry,
        # then `wf test` (the WebFront*Integration case) in the pinned bootstrap environment.
        if(_webtest_runs)
            webfront_add_web_step(WebSuiteProject PROVIDES WebSuiteProject COMMAND ${CMAKE_COMMAND} -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/suite
                -DPROJECT=${_suite_project} -DLIFE_REACT=${PROJECT_SOURCE_DIR}/examples/life/react/main.tsx
                -P ${PROJECT_SOURCE_DIR}/test/cmake/PrepareWfProject.cmake)
            webfront_add_driver_test(WebSuiteInstall 0 "install" OUTPUT "Installed [0-9]+ packages" PROJECT_DIR "${_suite_project}" PINNED
                OWN_FIXTURES REQUIRES WebSuiteProject TestRegistry PROVIDES WebSuiteInstalled)
            webfront_add_driver_test(ReactAdapterCheck 0 "check" PROJECT_DIR "${_suite_project}" PINNED OWN_FIXTURES REQUIRES WebSuiteInstalled)
            webfront_add_driver_test(ReactAdapterBuild 0 "build" PROJECT_DIR "${_suite_project}" PINNED OWN_FIXTURES REQUIRES WebSuiteInstalled
                PROVIDES ReactAdapterBuilt)
            webfront_add_web_step(ReactAdapterPages REQUIRES ReactAdapterBuilt PROVIDES ReactAdapterPages LOCK "${_suite_project}"
                COMMAND ${CMAKE_COMMAND} -DBUILD=${_suite_project}/.webfront/developer/build -DOUTPUT=${_suite_project}/pages/react-example
                -P ${PROJECT_SOURCE_DIR}/test/cmake/PrepareReactExample.cmake)
            set_property(TEST ${WEBFRONT_FRONTEND_${WEBFRONT_WEBTEST_FRONTEND}_TEST_NAME} APPEND PROPERTY FIXTURES_REQUIRED WebSuiteInstalled ReactAdapterPages)
            # webtest is built for one engine: with several enabled, this one must be the engine it drives.
            if(TARGET webkitgtk_direct_view AND WEBFRONT_WEBTEST_FRONTEND STREQUAL "WebKitGTK")
                # The same specs and callbacks in the main document of a direct view, with no socket (ADR-017, #1105): the page is
                # suite/direct, whose skipped.mjs says what does not run there and why.
                webfront_find_xvfb(_direct_display)
                webfront_add_driver_test(DirectSuiteBuild 0 "build|specs/webfront-specs.mjs" PROJECT_DIR "${_suite_project}" PINNED OWN_FIXTURES
                    REQUIRES WebSuiteInstalled ReactAdapterPages PROVIDES DirectSuiteBuilt)
                webfront_add_web_step(DirectSuitePages REQUIRES DirectSuiteBuilt PROVIDES DirectSuitePages LOCK "${_suite_project}"
                    COMMAND ${CMAKE_COMMAND} -DPROJECT=${_suite_project} -P ${PROJECT_SOURCE_DIR}/test/cmake/PrepareDirectSuite.cmake)
                add_test(NAME WebKitGTKDirectView-jasmine COMMAND "${_direct_display}" -a $<TARGET_FILE:webtest>
                    --direct "${_suite_project}" ${_suite_timeout})
                webfront_set_browser_test_properties(WebKitGTKDirectView-jasmine "${CMAKE_CURRENT_SOURCE_DIR}"
                    "${WEBFRONT_FRONTEND_WebKitGTK_TEST_TIMEOUT}")
                webfront_configure_webkitgtk_test(WebKitGTKDirectView-jasmine)
                webfront_use_own_profile(WebKitGTKDirectView-jasmine jasmine-direct)
                set_property(TEST WebKitGTKDirectView-jasmine APPEND PROPERTY FIXTURES_REQUIRED WebSuiteInstalled DirectSuitePages)
                # Both runs and the build work in the same copy of the project.
                foreach(_run WebKitGTKDirectView-jasmine ${WEBFRONT_FRONTEND_WebKitGTK_TEST_NAME})
                    set_property(TEST ${_run} APPEND PROPERTY RESOURCE_LOCK "${_suite_project}")
                endforeach()
            endif()
            if(TARGET webtest_tls)
                # A manifest of its own in the same project (suite/tls), whose only spec file is tls-specs.mjs.
                webfront_add_driver_test(WebSuiteTlsInstall 0 "install" OUTPUT "Installed [0-9]+ packages" PROJECT_DIR "${_suite_project}"
                    MANIFEST_DIR tls PINNED OWN_FIXTURES REQUIRES WebSuiteProject TestRegistry PROVIDES WebSuiteTlsInstalled)
                # Use synthetic begin frames so the canvas specs advance under Xvfb.
                add_test(NAME WebFrontCEFHTTPSIntegration COMMAND "${_tls_xvfb}" -a $<TARGET_FILE:webtest_tls>
                    --disable-frame-rate-limit
                    "--user-data-dir=${CMAKE_CURRENT_BINARY_DIR}/webkitgtk-profiles/jasmine-tls/cef"
                    "--ignore-certificate-errors-spki-list=${_tls_spki}"
                    --environment "${WEBFRONT_BOOTSTRAP_ARCHIVE}" --integrity "${WEBFRONT_BOOTSTRAP_INTEGRITY}"
                    --project "${_suite_project}" --manifest-dir tls --registry-dir "${_registry}" --timeout ${_suite_timeout}
                    -- test --timeout ${_suite_timeout})
                webfront_set_browser_test_properties(WebFrontCEFHTTPSIntegration "${CMAKE_CURRENT_SOURCE_DIR}" "${WEBFRONT_FRONTEND_CEF_TEST_TIMEOUT}")
                webfront_use_own_profile(WebFrontCEFHTTPSIntegration jasmine-tls)
                set_property(TEST WebFrontCEFHTTPSIntegration APPEND PROPERTY FIXTURES_REQUIRED WebSuiteTlsInstalled)
            endif()
        endif()

        # The recipe of the measure example on the reference host of the MCP Apps SDK (ADR-030): wf installs its packages
        # from the local registry and builds it, then the test program serves it, relays its calls to the application's MCP
        # with the token, and drives it in the browser. The project is prepared from the downloaded sources.
        set(_host_project "${CMAKE_BINARY_DIR}/reference-host")
        webfront_add_web_step(McpReferenceHostProject PROVIDES McpReferenceHostProject COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${CMAKE_CURRENT_SOURCE_DIR}/reference-host -DUPSTREAM=${_reference_host_sources} -DPROJECT=${_host_project}
            -P ${PROJECT_SOURCE_DIR}/test/cmake/PrepareReferenceHost.cmake)
        webfront_add_driver_test(McpReferenceHostInstall 0 "install" OUTPUT "Installed [0-9]+ packages" PROJECT_DIR "${_host_project}" PINNED
            OWN_FIXTURES REQUIRES McpReferenceHostProject TestRegistry PROVIDES McpReferenceHostInstalled)
        webfront_add_driver_test(McpReferenceHostBuild 0 "build" OUTPUT "Build ready" PROJECT_DIR "${_host_project}" PINNED
            OWN_FIXTURES REQUIRES McpReferenceHostInstalled PROVIDES McpReferenceHostBuilt)
        webfront_add_test_program(reference_host ReferenceHostTest.cpp WITH_WEBTEST)
        webfront_embed_directory(reference_host ../../examples/mcp-measure/ui CLASS MeasureUI NAMESPACE measure_example)
        webfront_mcp_view(reference_host NAME measure ENTRY ../../examples/mcp-measure/ui/index.html)
        add_test(NAME McpReferenceHost COMMAND ${_developer_xvfb_prefix} $<TARGET_FILE:reference_host>
            "${_host_project}" "${CMAKE_CURRENT_SOURCE_DIR}/reference-host")
        webfront_set_browser_test_properties(McpReferenceHost "${CMAKE_CURRENT_SOURCE_DIR}" 120)
        webfront_use_own_profile(McpReferenceHost reference-host)
        set_property(TEST McpReferenceHost APPEND PROPERTY FIXTURES_REQUIRED McpReferenceHostBuilt)

        # The environment builds itself (#315): the pinned bootstrap environment runs js/developer/scripts on a copy of the
        # sources, with the build dependencies installed from the local registry that the first of them builds. The outputs
        # stay inside that copy.
        file(READ "${PROJECT_SOURCE_DIR}/js/developer/tools/distribution.json" _distribution)
        string(JSON _self_version GET "${_distribution}" version)
        # webfront_add_self_build_test(<name> <expected status> <wf command words separated by |> <driver test options>...):
        # the project is the copy, whose manifest is in js/developer, the environment the pinned bootstrap one.
        function(webfront_add_self_build_test name status command)
            webfront_add_driver_test(${name} ${status} "${command}" PROJECT_DIR "${_self_project}" MANIFEST_DIR js/developer PINNED
                OWN_FIXTURES LOCK self-build-project ${ARGN})
        endfunction()
        # webfront_add_self_build_check(<name> <script> <requires> [<arguments>...]): a CMake script on the copy.
        function(webfront_add_self_build_check name script requires)
            webfront_add_web_step(${name} TIMEOUT 120 REQUIRES ${requires} LOCK self-build-project
                COMMAND ${CMAKE_COMMAND} ${ARGN} -P ${PROJECT_SOURCE_DIR}/test/cmake/${script})
        endfunction()

        webfront_add_web_step(SelfBuildProject TIMEOUT 60 PROVIDES SelfBuildProject LOCK self-build-project COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${PROJECT_SOURCE_DIR} -DPROJECT=${_self_project} -DARCHIVES=${_registry_archives} -P ${PROJECT_SOURCE_DIR}/test/cmake/PrepareSelfBuildProject.cmake)
        # The local npm registry: the verified archives of the real packages, kept byte for byte, and the synthetic ones.
        webfront_add_self_build_test(TestRegistry 0 "run|test-registry" OUTPUT "Script test-registry completed" NO_REGISTRY
            REQUIRES SelfBuildProject PROVIDES TestRegistry)
        webfront_add_self_build_test(SelfBuildInstall 0 "install" OUTPUT "Installed [0-9]+ packages"
            REQUIRES SelfBuildProject TestRegistry PROVIDES SelfBuildInstalled)
        webfront_add_self_build_test(SelfBuild 0 "run|build|build-distribution" OUTPUT "Script build completed"
            REQUIRES SelfBuildInstalled PROVIDES SelfBuilt)
        # The registry serves the same bytes as each optional package script.
        foreach(_package "ReactAdapter|react|React|React adapter:" "Store|store|Store|Store package:" "Services|services|Services|Services package:" "Pty|pty|PTY|PTY package:")
            string(REPLACE "|" ";" _package "${_package}")
            list(GET _package 0 _name)
            list(GET _package 1 _directory)
            list(GET _package 2 _label)
            list(GET _package 3 _output)
            webfront_add_self_build_test(${_name}Package 0 "run|${_directory}-package" OUTPUT "${_output}" REQUIRES SelfBuildInstalled
                PROVIDES ${_name}Packaged)
            webfront_add_web_step(${_name}PackageContents REQUIRES ${_name}Packaged COMMAND ${CMAKE_COMMAND} -DROOT=${PROJECT_SOURCE_DIR}
                -DPROJECT=${_self_project} -DWORK=${CMAKE_CURRENT_BINARY_DIR}/${_directory}-package-check -DDIRECTORY=${_directory}
                -DLABEL=${_label} -P ${PROJECT_SOURCE_DIR}/test/cmake/CheckPackage.cmake)
        endforeach()
        # Developer specs migrated by #344 remain in the browser under the repository's locked Jasmine.
        webfront_add_self_build_test(DeveloperSpecs 0 "test|--timeout|240" OUTPUT "PASSED: [0-9]+ specs" TIMEOUT 300
            REQUIRES SelfBuildInstalled)
        # The reproducibility proofs build the environment again, the second time from a refreshed bootstrap: about 45 s on a
        # hosted runner. A pull request that changes none of their inputs may leave them to the master tier (#435), and a
        # local build leaves them out unless it asks for them.
        if(WEBFRONT_TEST_REPRODUCIBILITY)
            webfront_add_self_build_test(SelfBuildRepeat 0 "run|build|build-distribution-repeat" OUTPUT "Script build completed"
                REQUIRES SelfBuilt PROVIDES SelfBuiltTwice)
        endif()
        # The packaged environment must enforce the actual project's publication permissions.
        webfront_add_self_build_test(SelfBuildOutsidePermissions 1 "run|build|elsewhere" OUTPUT "Permission denied: writing elsewhere"
            REQUIRES SelfBuilt)
        if(WEBFRONT_TEST_REPRODUCIBILITY)
            # Reproducible: two builds give the very same bytes.
            set(_self_outputs environment.tgz environment.json provision.json DeveloperReleaseData.hpp runtime.mjs compiler.mjs
                script-worker.mjs typecheck-worker.mjs refresh.mjs hot-preamble.js esbuild.wasm xterm.css LICENSES.txt package.json app-starter.tgz life-starter.tgz
                store-starter.tgz)
            # A list argument passed through a function would split into separate arguments, and CMake would read only the first
            # file: $<SEMICOLON> keeps it whole until the test runs.
            string(REPLACE ";" "$<SEMICOLON>" _self_outputs "${_self_outputs}")
            webfront_add_self_build_check(SelfBuildReproducible CompareFiles.cmake SelfBuiltTwice
                -DLEFT=${_self_project}/build-distribution -DRIGHT=${_self_project}/build-distribution-repeat "-DFILES=${_self_outputs}")
            set_tests_properties(SelfBuildReproducible PROPERTIES FIXTURES_SETUP SelfReproducible)
        endif()
        # Assemble fixtures from the self-built environment, retaining #344's dependency chain.
        webfront_add_web_step(DeveloperFixtures TIMEOUT 60 REQUIRES SelfBuilt PROVIDES DeveloperFixtures LOCK self-build-project
            COMMAND ${CMAKE_COMMAND} -DSOURCE=${PROJECT_SOURCE_DIR} -DPROJECT=${_self_project} -DOUTPUT=${_fixtures}
            -P ${PROJECT_SOURCE_DIR}/test/cmake/AssembleDeveloperFixtures.cmake)
        if(WEBFRONT_TEST_REPRODUCIBILITY)
            # Refresh is validated separately from the two identical reproducibility builds.
            webfront_add_self_build_test(SelfBuildRefresh 0 "run|build|build-distribution|--refresh-bootstrap" OUTPUT "Script build completed"
                REQUIRES SelfReproducible PROVIDES SelfRefreshed)
            webfront_add_self_build_check(SelfBuildRefreshMatchesSources CheckSelfBuildRefresh.cmake SelfRefreshed
                -DSOURCE=${PROJECT_SOURCE_DIR} -DPROJECT=${_self_project} -DOUTPUT=build-distribution)
        endif()
        # A project that imports every package of js/ by name, with none in its manifest or its sources (#1222), in the environment
        # the driver finds by itself: type-checked and embedded.
        set(_provided_project "${CMAKE_CURRENT_BINARY_DIR}/provided-packages")
        webfront_add_web_step(ProvidedPackagesProject PROVIDES ProvidedPackagesProject COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${PROJECT_SOURCE_DIR}/test/fixtures/provided-packages -DPROJECT=${_provided_project} -P ${PROJECT_SOURCE_DIR}/test/cmake/PrepareWfProject.cmake)
        webfront_add_driver_test(ProvidedPackages 0 "install|--then|check|--then|embed|ProvidedUI" ENVIRONMENT sources
            OUTPUT "Installed [0-9]+ packages.*No type errors.*Generated generated/ProvidedUI.hpp" PROJECT_DIR "${_provided_project}"
            OWN_FIXTURES REQUIRES ProvidedPackagesProject SelfBuilt TestRegistry)
        # The same project in the pinned environment, the one a consuming project gets without asking for another (#1222).
        set(_provided_pinned "${CMAKE_CURRENT_BINARY_DIR}/provided-packages-pinned")
        webfront_add_web_step(ProvidedPackagesPinnedProject PROVIDES ProvidedPackagesPinnedProject COMMAND ${CMAKE_COMMAND}
            -DSOURCE=${PROJECT_SOURCE_DIR}/test/fixtures/provided-packages -DPROJECT=${_provided_pinned} -P ${PROJECT_SOURCE_DIR}/test/cmake/PrepareWfProject.cmake)
        webfront_add_driver_test(ProvidedPackagesPinned 0 "install|--then|check|--then|embed|ProvidedUI|--then|embed|ProvidedUI|--check" PINNED
            OUTPUT "Installed [0-9]+ packages.*No type errors.*Generated generated/ProvidedUI.hpp" PROJECT_DIR "${_provided_pinned}"
            OWN_FIXTURES REQUIRES ProvidedPackagesPinnedProject TestRegistry)
        # The Pages site keeps every version and refuses to change a published one.
        webfront_add_self_build_test(SelfBuildSite 0 "run|site|build-distribution|build-site" OUTPUT "Script site completed"
            REQUIRES SelfBuilt PROVIDES SelfStaged)
        webfront_add_self_build_test(SelfBuildSiteRepeat 0 "run|site|build-distribution|build-site" OUTPUT "Script site completed"
            REQUIRES SelfStaged PROVIDES SelfStagedTwice)
        webfront_add_self_build_check(SelfBuildSiteTamper TamperFile.cmake SelfStagedTwice
            -DFILE=${_self_project}/build-site/developer/${_self_version}/provision.json)
        set_tests_properties(SelfBuildSiteTamper PROPERTIES FIXTURES_SETUP SelfTampered)
        webfront_add_self_build_test(SelfBuildSiteRefusesChange 1 "run|site|build-distribution|build-site" OUTPUT "differs; increment the distribution version"
            REQUIRES SelfTampered)
    endif()
    if(WEBFRONT_WEBTEST_FRONTEND STREQUAL "WKWebView")
        get_filename_component(_developer_wk_plist "${PROJECT_SOURCE_DIR}/test/cmake/WKWebViewTestInfo.plist.in" ABSOLUTE)
        foreach(target developer_integration ${_journey_targets})
            string(REPLACE "_" "-" identifier "${target}")
            set_target_properties(${target} PROPERTIES
                MACOSX_BUNDLE TRUE
                MACOSX_BUNDLE_GUI_IDENTIFIER "org.webfront.tests.${identifier}"
                MACOSX_BUNDLE_INFO_PLIST "${_developer_wk_plist}")
        endforeach()
    endif()
endif()

# One system is enough for a pull request (#966): what these cases check is the developer environment, its packages and its
# starters, the same scripts on every system. Windows and macOS keep the first part of the developer journey, its
# terminal, and the driver cases that end a window; CTest still runs the steps that their fixtures need. See docs/TEST_TIERS.md.
get_property(_web_cases DIRECTORY PROPERTY TESTS)
foreach(_case IN LISTS _web_cases)
    if(_case MATCHES "^(Journey|StoreStarter|McpReferenceHost|SelfBuildSite|DeveloperBrowserIntegration-(scripts|typescript|jasmine|workspace|hot)$)"
        OR _case MATCHES "^(React|Store|Services|Pty)[A-Za-z]*Package(Contents)?$"
        OR _case MATCHES "^(ReactAdapterCheck|ProvidedPackages[A-Za-z]*|DeveloperSpecs|SelfBuildOutsidePermissions)$"
        OR _case MATCHES "^WfDriver(Install|TestFails|TestStage|RenamedEntry|ManifestDirectory.*|UnknownCommand|ScriptOutput|WrongIntegrity|MissingArchive|Incompatible.*)$"
        OR _case MATCHES "^ConsumerJasmine(-(pending|broken|report-bounds|async-diagnostics|host-denied|host-unauthorized|host-timeout|host-launch)|ReportShapes)$"
        # The session an agent holds with the application is the same protocol and the same scripts everywhere; the watchdog, which
        # ends a window of the system, stays on the three.
        OR _case MATCHES "^Automation(McpWindow|StableMcp|ConsumerWindow|SdkWindow)$")
        set_property(TEST ${_case} APPEND PROPERTY LABELS one-system)
    endif()
endforeach()

# The cases of this directory, which a Windows pull request builds and runs in a job of their own (#966): it builds test/web/all,
# so the programs that these cases start from another directory are part of it.
if(_web_cases)
    set_property(TEST ${_web_cases} APPEND PROPERTY LABELS web-programs)
endif()
add_custom_target(web_cases_other_programs ALL)
foreach(_program forms_declaration mcp_declarations)
    if(TARGET ${_program})
        add_dependencies(web_cases_other_programs ${_program})
    endif()
endforeach()
