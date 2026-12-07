# What the optional hardware video encoders of webfront/components/video need (docs/VIDEO.md). A program that includes
# them calls webfront_link_video(<target>).
#
# NVENC: no NVIDIA SDK is installed. The build uses the MIT licensed interface headers of the FFmpeg project
# (nv-codec-headers), and the program loads the libraries of the NVIDIA driver when it runs.
#   WEBFRONT_VIDEO_NVENC          AUTO (default): when this machine has the driver's encode library; ON; OFF
#   WEBFRONT_NVCODEC_HEADERS_DIR  the `include` directory of an nv-codec-headers copy, instead of downloading the pinned one
#
# nvJPEG (Linux): the GPU library of the CUDA toolkit. Its headers are needed to build, its libraries and those of the CUDA
# runtime are loaded when the program runs.
#   WEBFRONT_VIDEO_NVJPEG         AUTO (default): when the headers of CUDA 11 or newer are installed; ON; OFF
#
# VA-API (Linux):
#   WEBFRONT_VIDEO_VAAPI          AUTO (default): when the headers of libva are installed; ON; OFF
include_guard(GLOBAL)

# _webfront_video_nvenc(<headers-variable>): the include directory of the headers, or empty when NVENC is left out.
function(_webfront_video_nvenc result)
    set(${result} "" PARENT_SCOPE)
    set(mode "${WEBFRONT_VIDEO_NVENC}")
    if(mode STREQUAL "")
        set(mode AUTO)
    endif()
    if(NOT mode MATCHES "^(AUTO|ON|OFF)$")
        message(FATAL_ERROR "WEBFRONT_VIDEO_NVENC must be AUTO, ON or OFF, not '${mode}'")
    endif()
    if(mode STREQUAL "OFF")
        return()
    endif()
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Windows" AND NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        if(mode STREQUAL "ON")
            message(FATAL_ERROR "WEBFRONT_VIDEO_NVENC needs Windows or Linux: ${CMAKE_SYSTEM_NAME} has no NVENC")
        endif()
        return()
    endif()
    if(mode STREQUAL "AUTO")
        if(CMAKE_CROSSCOMPILING)
            return()
        endif()
        find_file(WEBFRONT_NVENC_DRIVER_LIBRARY NAMES nvEncodeAPI64.dll libnvidia-encode.so.1
            PATHS "$ENV{SystemRoot}/System32" /usr/lib/wsl/lib /usr/lib/x86_64-linux-gnu /usr/lib/aarch64-linux-gnu
                  /usr/lib/aarch64-linux-gnu/nvidia /usr/lib64  # the nvidia directory is that of a Jetson
            NO_DEFAULT_PATH DOC "The NVIDIA encode library of this machine's driver")
        mark_as_advanced(WEBFRONT_NVENC_DRIVER_LIBRARY)
        if(NOT WEBFRONT_NVENC_DRIVER_LIBRARY)
            return()
        endif()
    endif()
    if(WEBFRONT_NVCODEC_HEADERS_DIR)
        set(headers "${WEBFRONT_NVCODEC_HEADERS_DIR}")
    elseif(COMMAND CPMAddPackage)
        # Interface of the Video Codec SDK 12.2: drivers 550.54 (Linux) and 551.76 (Windows) or newer run it.
        CPMAddPackage(NAME nv_codec_headers
            VERSION 12.2.72.0
            URL https://github.com/FFmpeg/nv-codec-headers/archive/refs/tags/n12.2.72.0.tar.gz
            URL_HASH SHA256=dbeaec433d93b850714760282f1d0992b1254fc3b5a6cb7d76fc1340a1e47563
            DOWNLOAD_ONLY YES)
        set(headers "${nv_codec_headers_SOURCE_DIR}/include")
    elseif(mode STREQUAL "ON")
        message(FATAL_ERROR "WEBFRONT_VIDEO_NVENC: set WEBFRONT_NVCODEC_HEADERS_DIR to the include directory of nv-codec-headers")
    else()
        return()
    endif()
    if(NOT EXISTS "${headers}/ffnvcodec/nvEncodeAPI.h")
        message(FATAL_ERROR "WEBFRONT_VIDEO_NVENC: no ffnvcodec/nvEncodeAPI.h in '${headers}'")
    endif()
    set(${result} "${headers}" PARENT_SCOPE)
endfunction()

# _webfront_video_vaapi(<result>): whether VA-API is built in. Only its headers are needed to build: libva is loaded when
# the program runs.
function(_webfront_video_vaapi result)
    set(${result} FALSE PARENT_SCOPE)
    set(mode "${WEBFRONT_VIDEO_VAAPI}")
    if(mode STREQUAL "")
        set(mode AUTO)
    endif()
    if(NOT mode MATCHES "^(AUTO|ON|OFF)$")
        message(FATAL_ERROR "WEBFRONT_VIDEO_VAAPI must be AUTO, ON or OFF, not '${mode}'")
    endif()
    if(mode STREQUAL "OFF")
        return()
    endif()
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        if(mode STREQUAL "ON")
            message(FATAL_ERROR "WEBFRONT_VIDEO_VAAPI needs Linux")
        endif()
        return()
    endif()
    find_path(WEBFRONT_VAAPI_INCLUDE_DIR va/va_enc_h264.h DOC "The headers of libva (libva-dev, libva-devel)")
    mark_as_advanced(WEBFRONT_VAAPI_INCLUDE_DIR)
    if(NOT WEBFRONT_VAAPI_INCLUDE_DIR)
        if(mode STREQUAL "ON")
            message(FATAL_ERROR "WEBFRONT_VIDEO_VAAPI: no va/va_enc_h264.h; install libva-dev (libva-devel)")
        endif()
        return()
    endif()
    set(${result} TRUE PARENT_SCOPE)
endfunction()

# _webfront_video_nvjpeg(<result>): whether nvJPEG is built in. Only its headers are needed to build.
function(_webfront_video_nvjpeg result)
    set(${result} FALSE PARENT_SCOPE)
    set(mode "${WEBFRONT_VIDEO_NVJPEG}")
    if(mode STREQUAL "")
        set(mode AUTO)
    endif()
    if(NOT mode MATCHES "^(AUTO|ON|OFF)$")
        message(FATAL_ERROR "WEBFRONT_VIDEO_NVJPEG must be AUTO, ON or OFF, not '${mode}'")
    endif()
    if(mode STREQUAL "OFF")
        return()
    endif()
    if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
        if(mode STREQUAL "ON")
            message(FATAL_ERROR "WEBFRONT_VIDEO_NVJPEG needs Linux")
        endif()
        return()
    endif()
    find_path(WEBFRONT_NVJPEG_INCLUDE_DIR nvjpeg.h HINTS "$ENV{CUDA_PATH}/include" /usr/local/cuda/include
        DOC "The headers of nvJPEG (CUDA toolkit)")
    mark_as_advanced(WEBFRONT_NVJPEG_INCLUDE_DIR)
    if(NOT WEBFRONT_NVJPEG_INCLUDE_DIR OR NOT EXISTS "${WEBFRONT_NVJPEG_INCLUDE_DIR}/cuda_runtime_api.h")
        if(mode STREQUAL "ON")
            message(FATAL_ERROR "WEBFRONT_VIDEO_NVJPEG: no nvjpeg.h and cuda_runtime_api.h; install the CUDA toolkit")
        endif()
        return()
    endif()
    # CUDA 11 or newer: an older runtime has other library names.
    file(STRINGS "${WEBFRONT_NVJPEG_INCLUDE_DIR}/cuda_runtime_api.h" version REGEX "^#define CUDART_VERSION +[0-9]+")
    string(REGEX MATCH "[0-9]+$" version "${version}")
    if(NOT version OR version LESS 11000)
        if(mode STREQUAL "ON")
            message(FATAL_ERROR "WEBFRONT_VIDEO_NVJPEG needs CUDA 11 or newer, not the headers of '${WEBFRONT_NVJPEG_INCLUDE_DIR}'")
        endif()
        return()
    endif()
    set(${result} TRUE PARENT_SCOPE)
endfunction()

# webfront_link_video(<target>): what the encoders of this machine's platform need, and the macros that build them in.
function(webfront_link_video target)
    _webfront_video_nvenc(headers)
    if(headers)
        target_include_directories(${target} SYSTEM PRIVATE "${headers}")
        target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})
        target_compile_definitions(${target} PRIVATE WEBFRONT_VIDEO_NVENC)
    endif()
    _webfront_video_vaapi(vaapi)
    if(vaapi)
        target_include_directories(${target} SYSTEM PRIVATE "${WEBFRONT_VAAPI_INCLUDE_DIR}")
        target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})
        target_compile_definitions(${target} PRIVATE WEBFRONT_VIDEO_VAAPI)
    endif()
    _webfront_video_nvjpeg(nvjpeg)
    if(nvjpeg)
        # A system directory the compiler already searches must not be named again: it would change the search order.
        if(NOT WEBFRONT_NVJPEG_INCLUDE_DIR IN_LIST CMAKE_CXX_IMPLICIT_INCLUDE_DIRECTORIES)
            target_include_directories(${target} SYSTEM PRIVATE "${WEBFRONT_NVJPEG_INCLUDE_DIR}")
        endif()
        target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})
        target_compile_definitions(${target} PRIVATE WEBFRONT_VIDEO_NVJPEG)
    endif()
    # VideoToolbox is part of macOS: nothing to download.
    if(APPLE)
        target_link_libraries(${target} PRIVATE "-framework VideoToolbox" "-framework CoreMedia" "-framework CoreVideo"
            "-framework CoreFoundation")
        target_compile_definitions(${target} PRIVATE WEBFRONT_VIDEO_VIDEOTOOLBOX)
    endif()
endfunction()
