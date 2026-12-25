if(NOT APPLE)
    message(FATAL_ERROR "WEBFRONT_EMBED_WKWEBVIEW is supported only on macOS")
endif()
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "WEBFRONT_EMBED_WKWEBVIEW requires Clang with Apple Blocks support")
endif()
if(CMAKE_OSX_DEPLOYMENT_TARGET AND CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS "13.3")
    message(FATAL_ERROR "WEBFRONT_EMBED_WKWEBVIEW requires CMAKE_OSX_DEPLOYMENT_TARGET >= 13.3")
endif()
if(NOT DEFINED WEBFRONT_USAGE_TARGET)
    set(WEBFRONT_USAGE_TARGET WebFront)
endif()
find_library(WEBFRONT_COCOA_FRAMEWORK Cocoa REQUIRED)
find_library(WEBFRONT_WEBKIT_FRAMEWORK WebKit REQUIRED)
target_compile_definitions(${WEBFRONT_USAGE_TARGET} INTERFACE WEBFRONT_EMBED_WKWEBVIEW)
target_compile_options(${WEBFRONT_USAGE_TARGET} INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:-fblocks>")
target_link_libraries(${WEBFRONT_USAGE_TARGET} INTERFACE "${WEBFRONT_COCOA_FRAMEWORK}" "${WEBFRONT_WEBKIT_FRAMEWORK}")

function(webfront_add_wkwebview_tests)
    get_filename_component(webtest_source_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../test/web" ABSOLUTE)
    add_executable(wkwebview_lifecycle "${webtest_source_dir}/WKWebViewLifecycle.cpp"
        "${webtest_source_dir}/WKWebViewHeaderConsumer.cpp")
    target_link_libraries(wkwebview_lifecycle PRIVATE WebFront WebFront_warnings WebFront_options)
    foreach(mode repeated-show main-thread native-close quit navigation-diagnostic startup-timeout settings translucent-background hidden-scheduling hidden-secondary secondary-scheduling satellite-window discreet-window redirect-policy missing-response committed-navigation content-process-termination agent-application download choose-file cancel-choose replaced-download choose-in-blank choose-in-srcdoc close-with-open-panel close-with-save-panel close-with-open-file-dialog close-with-save-file-dialog close-with-folder-dialog script-dialogs close-with-script-dialog sandboxed-script-dialog load-reveal present-timeout)
        add_test(NAME WKWebViewLifecycle-${mode} COMMAND wkwebview_lifecycle ${mode})
        webfront_set_browser_test_properties("WKWebViewLifecycle-${mode}" "${webtest_source_dir}" 90)
    endforeach()
    # The surface of the native rendering contract (ADR-031): a real AppKit window with a Metal layer lends it to an engine.
    if(WEBFRONT_ENABLE_NATIVE_RENDERING)
        add_executable(wkwebview_surface "${webtest_source_dir}/WKWebViewSurface.cpp")
        target_link_libraries(wkwebview_surface PRIVATE WebFront_test_hardening WebFront WebFront_warnings WebFront_options)
        add_dependencies(webtest wkwebview_surface)
        foreach(mode conformance window-controls conformance-overlay overlay-refused overlay-control overlay-declined overlay-static-hud overlay-animated-hud present present-cpu gpu-frame resize zero-size close-in-flight target-lost replaced-session page scale command input-regression input-regression-overlay input-regression-regions absent)
            add_test(NAME WKWebViewSurface-${mode} COMMAND wkwebview_surface ${mode})
            webfront_set_browser_test_properties("WKWebViewSurface-${mode}" "${webtest_source_dir}" 90)
            set_property(TEST "WKWebViewSurface-${mode}" APPEND PROPERTY SKIP_RETURN_CODE 77)  # no Metal device (a virtualized runner)
        endforeach()
        # These modes send events to their window, which needs it to stay the active one: a window another test opens beside them takes
        # that place, whatever resource lock that test holds.
        foreach(mode page command overlay-refused overlay-control overlay-declined overlay-static-hud overlay-animated-hud input-regression
                input-regression-overlay input-regression-regions)
            set_tests_properties("WKWebViewSurface-${mode}" PROPERTIES RUN_SERIAL TRUE)
        endforeach()
    endif()
    # Measurement is manual; the short contract checks remain ordinary browser tests.
    add_executable(wkwebview_transport_benchmark EXCLUDE_FROM_ALL "${webtest_source_dir}/WKWebViewTransportBenchmark.cpp")
    add_executable(wkwebview_transport_contracts "${webtest_source_dir}/WKWebViewTransportBenchmark.cpp")
    target_compile_definitions(wkwebview_transport_contracts PRIVATE WEBFRONT_TRANSPORT_CONTRACTS_ONLY)
    foreach(target wkwebview_transport_benchmark wkwebview_transport_contracts)
        target_link_libraries(${target} PRIVATE WebFront_test_hardening WebFront WebFront_warnings WebFront_options)
    endforeach()
    add_dependencies(webtest wkwebview_transport_contracts)
    add_test(NAME WKWebViewTransportContracts COMMAND wkwebview_transport_contracts)
    webfront_set_browser_test_properties(WKWebViewTransportContracts "${webtest_source_dir}" 60)

    add_library(wkwebview_class_module SHARED "${webtest_source_dir}/WKWebViewClassModule.cpp")
    add_executable(wkwebview_class_images "${webtest_source_dir}/WKWebViewClassImages.cpp")
    foreach(target wkwebview_class_module wkwebview_class_images)
        target_link_libraries(${target} PRIVATE WebFront WebFront_warnings WebFront_options)
        # Force distinct inline caches in both Mach-O images, rather than linker coalescing.
        set_target_properties(${target} PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN YES)
    endforeach()
    add_dependencies(wkwebview_class_images wkwebview_class_module)
    add_dependencies(webtest wkwebview_class_images)
    foreach(order executable-first module-first)
        add_test(NAME WKWebViewClassImages-${order}
            COMMAND wkwebview_class_images $<TARGET_FILE:wkwebview_class_module> ${order})
        webfront_set_browser_test_properties("WKWebViewClassImages-${order}" "${webtest_source_dir}" 90)
    endforeach()
    # Stable agent bundles avoid one anonymous executable tile per test process in the Dock.
    # The path is normalized: a second spelling of the template would be a duplicate Ninja output.
    get_filename_component(_wk_plist "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../test/cmake/WKWebViewTestInfo.plist.in" ABSOLUTE)
    set(_wk_bundles webtest frontend_lifecycle wkwebview_lifecycle wkwebview_class_images wkwebview_transport_benchmark wkwebview_transport_contracts)
    if(TARGET wkwebview_surface)  # only with WEBFRONT_ENABLE_NATIVE_RENDERING
        list(APPEND _wk_bundles wkwebview_surface)
    endif()
    foreach(target IN LISTS _wk_bundles)
        string(REPLACE "_" "-" identifier "${target}")
        set_target_properties(${target} PROPERTIES
            MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_GUI_IDENTIFIER "org.webfront.tests.${identifier}"
            MACOSX_BUNDLE_INFO_PLIST "${_wk_plist}")
    endforeach()
endfunction()
