# The optional JPEG library of the image stream example and of its measurement and test (docs/IMAGE_STREAMS.md). Searched
# by default on Linux only: elsewhere a runner or a developer machine often holds a libjpeg of another toolchain (Strawberry
# Perl, Mono) that find_package would pick. Without it the host sends pixels, and the benchmark lets the page encode.
include_guard(GLOBAL)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(_webfront_image_jpeg_default ON)
else()
    set(_webfront_image_jpeg_default OFF)
endif()
option(WEBFRONT_IMAGE_STREAM_JPEG "Encode the images of the image stream example with libjpeg" ${_webfront_image_jpeg_default})

# webfront_link_image_stream_jpeg(<target> <definition>): links libjpeg and defines <definition> when it is found.
function(webfront_link_image_stream_jpeg target definition)
    if(NOT WEBFRONT_IMAGE_STREAM_JPEG)
        return()
    endif()
    find_package(JPEG QUIET)
    if(JPEG_FOUND)
        target_link_libraries(${target} PRIVATE JPEG::JPEG)
        target_compile_definitions(${target} PRIVATE ${definition})
    else()
        message(STATUS "${target}: no JPEG library found, built without JPEG encoding")
    endif()
endfunction()
