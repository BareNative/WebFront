# What a program that hosts native rendering surfaces needs (docs/NATIVE_RENDERING.md, ADR-031).
#   webfront_link_graphics(<target>)
# marks <target> as using webfront/components/graphics (compile definition WEBFRONT_NATIVE_RENDERING) and links the adapter
# of its platform when one was built. The contract itself is header-only and needs no SDK: a project that only includes
# the headers (a host of its own, a test host) does not call it, and nothing else of WebFront includes the component.
#
# Adapters are opt in, through the top-level option WEBFRONT_ENABLE_NATIVE_RENDERING (OFF by default): configuring the
# ordinary build never asks for a graphics SDK. Each adapter reports in the configure log why it was not built.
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
