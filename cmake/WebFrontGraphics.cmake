# What a program that hosts native rendering surfaces needs (docs/NATIVE_RENDERING.md, ADR-031).
#   webfront_link_graphics(<target>)
# marks <target> as using webfront/components/graphics (compile definition WEBFRONT_NATIVE_RENDERING) and links the adapter
# of its platform when one was built. The contract itself is header-only and needs no SDK: a project that only includes
# the headers (a host of its own, a test host) does not call it, and nothing else of WebFront includes the component.
#
# Adapters are opt in, through the top-level option WEBFRONT_ENABLE_NATIVE_RENDERING (OFF by default): configuring the
# ordinary build never asks for a graphics SDK. Each adapter reports in the configure log why it was not built.
#
#   webfront_use_native_rendering(<target> [OPTIONAL])
# gives <target> what an application with a scene of its own needs (docs/NATIVE_RENDERING.md, ADR-034): the native window of the
# system as webfront_use_native_window() sets it up, never CEF, the two lines above and, on Windows and Linux, the headers of
# Vulkan for graphics::VulkanPresenter. It defines WEBFRONT_NATIVE_SCENE. When something is missing the configuration stops and
# says what to install; with OPTIONAL it goes on, the target is left as it was, and the application tests that definition.
#   WEBFRONT_VULKAN_INCLUDE_DIR   the directory of vulkan/vulkan.h, instead of the one that is found (or downloaded by CPM)
include_guard(GLOBAL)

function(webfront_link_graphics target)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "webfront_link_graphics: ${target} is not a target")
    endif()
    target_compile_definitions(${target} PRIVATE WEBFRONT_NATIVE_RENDERING)
    foreach(adapter IN LISTS WEBFRONT_GRAPHICS_ADAPTERS)
        if(COMMAND webfront_link_graphics_${adapter})
            cmake_language(CALL webfront_link_graphics_${adapter} ${target})
        endif()
    endforeach()
endfunction()

function(webfront_use_native_rendering target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "OPTIONAL" "" "")
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "webfront_use_native_rendering requires an existing target (got '${target}')")
    endif()
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "webfront_use_native_rendering: unknown argument '${ARG_UNPARSED_ARGUMENTS}'")
    endif()
    _webfront_load_frontends()  # the engines and their options, from whatever directory they were declared in
    webfront_native_frontend_option(option)
    set(missing "")
    set(headers "")
    if(NOT option OR NOT "${${option}}")
        webfront_native_window_advice(missing)
    elseif(CMAKE_SYSTEM_NAME MATCHES "^(Windows|Linux)$")
        include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WebFrontVulkanHeaders.cmake")
        webfront_vulkan_headers(headers)
        if(NOT headers)
            set(missing "The headers of Vulkan are missing: install libvulkan-dev (Ubuntu, Debian), vulkan-headers (Fedora) or the Vulkan SDK (Windows), or set WEBFRONT_VULKAN_INCLUDE_DIR to the directory of vulkan/vulkan.h, then run cmake again.")
        endif()
    endif()
    if(missing AND ARG_OPTIONAL)
        message(STATUS "Native rendering: ${target} is built without it. ${missing}")
        return()
    elseif(missing)
        message(FATAL_ERROR "webfront_use_native_rendering(${target}): ${missing}")
    endif()
    webfront_use_native_window(${target})
    webfront_link_graphics(${target})
    if(headers)
        target_include_directories(${target} SYSTEM PRIVATE "${headers}")
    endif()
    target_link_libraries(${target} PRIVATE ${CMAKE_DL_LIBS})  # the loader of Vulkan and the toolkit are found when the program runs
    target_compile_definitions(${target} PRIVATE WEBFRONT_NATIVE_SCENE)
endfunction()
