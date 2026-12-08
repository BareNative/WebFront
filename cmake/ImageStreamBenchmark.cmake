# Manual measurement of image streams (#769, docs/IMAGE_STREAMS.md): never built by default, never a CTest case.
#   cmake --build <build> --target image_stream_report
# builds image_stream_bench for the browser test frontend, runs it and writes <build>/image-streams.json. A display is
# needed (run it under xvfb-run without one).
function(webfront_add_image_stream_benchmark source)
    webfront_add_test_program(image_stream_bench ImageStreamBenchmark.cpp EXCLUDE_FROM_ALL)
    include(ImageStreamJpeg)
    webfront_link_image_stream_jpeg(image_stream_bench WEBFRONT_BENCH_JPEG)
    if(WEBFRONT_WEBTEST_FRONTEND STREQUAL "WebKitGTK")
        find_package(PkgConfig QUIET)
        if(PKG_CONFIG_FOUND)
            pkg_check_modules(WEBFRONT_WEB_EXTENSION QUIET IMPORTED_TARGET webkitgtk-web-process-extension-6.0)
        endif()
        if(WEBFRONT_WEB_EXTENSION_FOUND)
            set(directory "${CMAKE_CURRENT_BINARY_DIR}/image-stream-extension")
            add_library(image_stream_extension MODULE EXCLUDE_FROM_ALL "${source}/ImageStreamWebExtension.cpp")
            target_link_libraries(image_stream_extension PRIVATE PkgConfig::WEBFRONT_WEB_EXTENSION ${CMAKE_DL_LIBS} rt)
            set_target_properties(image_stream_extension PROPERTIES LIBRARY_OUTPUT_DIRECTORY "${directory}")
            add_dependencies(image_stream_bench image_stream_extension)
            target_compile_definitions(image_stream_bench PRIVATE WEBFRONT_BENCH_SHM
                "WEBFRONT_BENCH_EXTENSION_DIRECTORY=\"${directory}\"")
            target_link_libraries(image_stream_bench PRIVATE rt)
        else()
            message(STATUS "image_stream_bench: no WebKitGTK web process extension headers, no shared memory track")
        endif()
    endif()
    if(WEBFRONT_WEBTEST_FRONTEND STREQUAL "WKWebView")
        set_target_properties(image_stream_bench PROPERTIES MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_GUI_IDENTIFIER "org.webfront.tests.image-stream-bench"
            MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/test/cmake/WKWebViewTestInfo.plist.in")
    endif()
    add_custom_target(image_stream_report
        COMMAND image_stream_bench "${source}/image-stream" "${CMAKE_BINARY_DIR}/image-streams.json"
        USES_TERMINAL VERBATIM)
endfunction()
