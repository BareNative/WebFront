# The SDK is independent of the Evergreen runtime installed on the end user's machine.
# This standalone SDK module also guards the Windows ABI when used without the registry.
if(NOT WIN32)
    message(FATAL_ERROR "WEBFRONT_EMBED_WEBVIEW2 is supported only on Windows")
endif()
if(NOT MSVC)
    message(FATAL_ERROR "WEBFRONT_EMBED_WEBVIEW2 requires an MSVC-compatible compiler (MSVC or clang-cl); MinGW is not supported")
endif()

# The compiler target can differ from the host, particularly with Ninja on ARM64.
string(TOLOWER "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}" _webview2_target)
if(NOT _webview2_target)
    string(TOLOWER "${CMAKE_GENERATOR_PLATFORM}" _webview2_target)
    if(_webview2_target STREQUAL "win32")
        set(_webview2_target x86)
    endif()
endif()
if(NOT _webview2_target)
    # clang-cl may leave the architecture ID empty. Probe its target macros, never host CPU or pointer size.
    include(CheckCXXSourceCompiles)
    foreach(_arch ARM64EC ARM64 X64 IX86)
        check_cxx_source_compiles("#ifndef _M_${_arch}\n#error different target\n#endif\nint main() { return 0; }"
            _webview2_has_${_arch})
    endforeach()
    if(_webview2_has_ARM64EC)
        set(_webview2_target arm64ec)
    elseif(_webview2_has_ARM64)
        set(_webview2_target arm64)
    elseif(_webview2_has_X64)
        set(_webview2_target x64)
    elseif(_webview2_has_IX86)
        set(_webview2_target x86)
    endif()
endif()
if(_webview2_target STREQUAL "arm64")
    set(_webview2_arch arm64)
elseif(_webview2_target STREQUAL "x64")
    set(_webview2_arch x64)
elseif(_webview2_target STREQUAL "x86")
    set(_webview2_arch x86)
else()
    message(FATAL_ERROR "WebView2 SDK loader does not support compiler target '${_webview2_target}'")
endif()

# WEBFRONT_WEBVIEW2_SDK_DIR: an extracted Microsoft.Web.WebView2 NuGet package, instead of downloading the pinned one.
if(WEBFRONT_WEBVIEW2_SDK_DIR)
    set(WebView2SDK_SOURCE_DIR "${WEBFRONT_WEBVIEW2_SDK_DIR}")
else()
CPMAddPackage(
    NAME WebView2SDK
    VERSION 1.0.3537.50
    URL https://api.nuget.org/v3-flatcontainer/microsoft.web.webview2/1.0.3537.50/microsoft.web.webview2.1.0.3537.50.nupkg
    URL_HASH SHA256=5ea526bbd728adda0da4d31219267e96460494a427e4894c4e09d9f320f4b9aa
    DOWNLOAD_ONLY YES
)
endif()
if(NOT DEFINED WEBFRONT_USAGE_TARGET)
    set(WEBFRONT_USAGE_TARGET WebFront)
endif()

# Static loader: consumers need no WebView2Loader.dll deployment step.
target_include_directories(${WEBFRONT_USAGE_TARGET} SYSTEM INTERFACE "${WebView2SDK_SOURCE_DIR}/build/native/include")
target_compile_definitions(${WEBFRONT_USAGE_TARGET} INTERFACE WEBFRONT_EMBED_WEBVIEW2)
target_link_libraries(${WEBFRONT_USAGE_TARGET} INTERFACE
    "${WebView2SDK_SOURCE_DIR}/build/native/${_webview2_arch}/WebView2LoaderStatic.lib"
    ole32 oleaut32 user32 gdi32 shell32 shlwapi version)

# Register lifecycle coverage once, alongside the shared Jasmine runner; paths are module-relative.
function(webfront_add_webview2_tests)
    get_filename_component(webtest_source_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../test/web" ABSOLUTE)
    add_executable(webview2_lifecycle
        "${webtest_source_dir}/WebView2Lifecycle.cpp"
        "${webtest_source_dir}/WebView2HeaderConsumer.cpp")
    target_link_libraries(webview2_lifecycle PRIVATE WebFront WebFront_warnings WebFront_options)
    foreach(mode repeated-show native-early-close navigation-diagnostic mta missing-runtime
                 closed-startup-timeout failed-startup-timeout late-navigation-failure runtime-ready
                 file-choose file-cancel file-download file-dialog-open file-dialog-save file-dialog-folder script-dialogs first-frame present-timeout refused-focus
                 refused-opacity
                 refused-view refused-view-for-good
                 secondary-startup-timeout)
        add_test(NAME WebView2Lifecycle-${mode} COMMAND webview2_lifecycle ${mode})
        webfront_set_browser_test_properties("WebView2Lifecycle-${mode}" "${webtest_source_dir}" 120)  # beyond the 90 s of a start
    endforeach()
    # The surface of the native rendering contract (ADR-031): a real Win32 window with a scene HWND and a WebView2 lends a window
    # surface to an engine. The modes that present need Vulkan headers (and a device at run time: exit 77 without one).
    if(WEBFRONT_ENABLE_NATIVE_RENDERING)
        get_property(_cases_before_scenes DIRECTORY PROPERTY TESTS)
        include(WebFrontVulkanHeaders)
        webfront_vulkan_headers(_webview2_vulkan_include)
        add_executable(webview2_surface "${webtest_source_dir}/WebView2Surface.cpp")
        target_link_libraries(webview2_surface PRIVATE WebFront_test_hardening WebFront WebFront_warnings WebFront_options)
        target_compile_definitions(webview2_surface PRIVATE WEBFRONT_STALL_DUMP_DIRECTORY="${CMAKE_BINARY_DIR}/diagnostics")
        set(_webview2_surface_modes conformance frozen-browser scene window-controls resize zero-size hide scale page controller-failure replaced-session absent
                                    overlay-qualify overlay-refused overlay-control overlay-remembered overlay-input
                                    input-regression input-regression-overlay
                                    input-regression-regions)
        if(_webview2_vulkan_include)
            target_include_directories(webview2_surface SYSTEM PRIVATE "${_webview2_vulkan_include}")
            target_compile_definitions(webview2_surface PRIVATE WEBFRONT_VULKAN_ENGINE)
            list(APPEND _webview2_surface_modes present present-cpu gpu-frame display-times measured-modes swapchain minimized-frame close-in-flight target-lost command static-hud animated-hud)
        endif()
        add_dependencies(webtest webview2_surface)
        foreach(mode IN LISTS _webview2_surface_modes)
            add_test(NAME WebView2Surface-${mode} COMMAND webview2_surface ${mode})
            webfront_set_browser_test_properties("WebView2Surface-${mode}" "${webtest_source_dir}" 90)
            set_property(TEST "WebView2Surface-${mode}" APPEND PROPERTY SKIP_RETURN_CODE 77)  # no WebView2 runtime or no Vulkan device
        endforeach()
        # These modes inject the input of the system, which goes to the foreground window: a window another test opens beside them
        # takes it, whatever resource lock that test holds.
        set_tests_properties(WebView2Surface-overlay-input WebView2Surface-input-regression WebView2Surface-input-regression-overlay
            WebView2Surface-input-regression-regions PROPERTIES RUN_SERIAL TRUE)
        if(TEST WebView2Surface-command)
            set_tests_properties(WebView2Surface-command PROPERTIES RUN_SERIAL TRUE)
        endif()
        # Without a GPU the processors draw the frames that this mode times: a scene drawn beside them makes one last more than a second
        # (#1295), and its window can cover this one.
        if(TEST WebView2Surface-display-times)
            set_tests_properties(WebView2Surface-display-times PROPERTIES RUN_SERIAL TRUE)
        endif()
        # The window common to the three systems (ADR-034), over this adapter.
        add_executable(scene_window "${webtest_source_dir}/SceneWindow.cpp")
        target_link_libraries(scene_window PRIVATE WebFront_test_hardening WebFront WebFront_warnings WebFront_options)
        webfront_embed_directory(scene_window "${webtest_source_dir}/embedded-packages" CLASS EmbeddedPackagesUI NAMESPACE scene_test
            PACKAGES regions services store)
        add_dependencies(webtest scene_window)
        if(_webview2_vulkan_include)
            # The presenter of the library, given the images of an engine that knows nothing of windows (ADR-034).
            add_executable(vulkan_presenter "${webtest_source_dir}/VulkanPresenter.cpp")
            target_include_directories(vulkan_presenter SYSTEM PRIVATE "${_webview2_vulkan_include}")
            target_link_libraries(vulkan_presenter PRIVATE WebFront_test_hardening WebFront WebFront_warnings WebFront_options)
            add_dependencies(webtest vulkan_presenter)
            add_test(NAME VulkanPresenter-window COMMAND vulkan_presenter window)
            webfront_set_browser_test_properties(VulkanPresenter-window "${webtest_source_dir}" 90)
            set_tests_properties(VulkanPresenter-window PROPERTIES SKIP_RETURN_CODE 77)
            # The stage of the native rendering example, whose window is the common one: the same source on the three systems.
            add_executable(native_scene_stage "${webtest_source_dir}/NativeSceneStage.cpp")
            target_include_directories(native_scene_stage SYSTEM PRIVATE "${_webview2_vulkan_include}")
            target_link_libraries(native_scene_stage PRIVATE WebFront_test_hardening WebFront WebFront_warnings WebFront_options)
            webfront_embed_directory(native_scene_stage "${PROJECT_SOURCE_DIR}/examples/native-rendering/ui" CLASS StageUI
                NAMESPACE nativerender PACKAGES regions)
            add_dependencies(webtest native_scene_stage)
            foreach(mode frame scene hud glass command fullscreen satellite loss close)
                add_test(NAME NativeSceneStage-${mode} COMMAND native_scene_stage ${mode})
                webfront_set_browser_test_properties("NativeSceneStage-${mode}" "${webtest_source_dir}" 90)
                set_property(TEST "NativeSceneStage-${mode}" APPEND PROPERTY SKIP_RETURN_CODE 77)
            endforeach()
        endif()
        foreach(mode panel overlay services satellites packages refused conformance)
            add_test(NAME SceneWindow-${mode} COMMAND scene_window ${mode})
            webfront_set_browser_test_properties("SceneWindow-${mode}" "${webtest_source_dir}" 90)
            set_property(TEST "SceneWindow-${mode}" APPEND PROPERTY SKIP_RETURN_CODE 77)
        endforeach()
        # A Windows pull request builds and runs the cases of this block in a job of their own (#966, docs/TEST_TIERS.md), and
        # configures the job of the other cases of test/web without WEBFRONT_ENABLE_NATIVE_RENDERING. They need no fixture.
        get_property(_scene_cases DIRECTORY PROPERTY TESTS)
        list(REMOVE_ITEM _scene_cases ${_cases_before_scenes})
        set_property(TEST ${_scene_cases} APPEND PROPERTY LABELS scene-programs)
        add_custom_target(scene_programs)
        foreach(_program webview2_surface scene_window vulkan_presenter native_scene_stage)
            if(TARGET ${_program})
                add_dependencies(scene_programs ${_program})
            endif()
        endforeach()
    endif()
    # Short direct-channel correctness checks; no measurement batches or reports.
    add_executable(webview2_transport_contracts "${webtest_source_dir}/WebView2TransportBenchmark.cpp")
    target_compile_definitions(webview2_transport_contracts PRIVATE WEBFRONT_TRANSPORT_CONTRACTS_ONLY)
    target_link_libraries(webview2_transport_contracts PRIVATE WebFront WebFront_warnings WebFront_options)
    add_dependencies(webtest webview2_transport_contracts)
    add_test(NAME WebView2TransportContracts COMMAND webview2_transport_contracts)
    webfront_set_browser_test_properties(WebView2TransportContracts "${webtest_source_dir}" 60)
    # Manual measurement only: never built or run by CTest/CI.
    add_executable(webview2_transport_benchmark EXCLUDE_FROM_ALL "${webtest_source_dir}/WebView2TransportBenchmark.cpp")
    target_link_libraries(webview2_transport_benchmark PRIVATE WebFront WebFront_warnings WebFront_options)
endfunction()
