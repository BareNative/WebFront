# The optional NVIDIA video encoder (NVENC) of the image stream example and of its measurement and tests
# (docs/IMAGE_STREAMS.md). No NVIDIA SDK is installed: the build downloads the MIT licensed interface headers of the FFmpeg
# project (nv-codec-headers), and the programs load the libraries of the NVIDIA driver when they run. Off by default, so a
# default build downloads nothing more.
include_guard(GLOBAL)

option(WEBFRONT_IMAGE_STREAM_NVENC "Encode the images of the image stream example with NVENC (NVIDIA GPU)" OFF)

# webfront_link_image_stream_nvenc(<target> <definition>): adds the headers and defines <definition> when asked to.
function(webfront_link_image_stream_nvenc target definition)
    if(NOT WEBFRONT_IMAGE_STREAM_NVENC)
        return()
    endif()
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Windows" AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        message(FATAL_ERROR "WEBFRONT_IMAGE_STREAM_NVENC needs Windows or Linux: ${CMAKE_SYSTEM_NAME} has no NVENC")
    endif()
    include(CPM)
    # Interface of the Video Codec SDK 12.2: drivers 550.54 (Linux) and 551.76 (Windows) or newer run it.
    CPMAddPackage(NAME nv_codec_headers
        VERSION 12.2.72.0
        URL https://github.com/FFmpeg/nv-codec-headers/archive/refs/tags/n12.2.72.0.tar.gz
        URL_HASH SHA256=dbeaec433d93b850714760282f1d0992b1254fc3b5a6cb7d76fc1340a1e47563
        DOWNLOAD_ONLY YES)
    target_include_directories(${target} SYSTEM PRIVATE "${nv_codec_headers_SOURCE_DIR}/include")
    target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})
    target_compile_definitions(${target} PRIVATE ${definition})
endfunction()
