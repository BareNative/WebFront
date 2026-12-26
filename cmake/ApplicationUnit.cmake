# The unit that instantiates a WebFront application is slow to compile, and most of it is the optimization of code that only
# connects things: the server, the bridge, the registrations. Compiling that one unit at a lower level saves about a third
# of its time with GCC, for no difference a user can see (docs/BUILD_TIME_STUDY.md, with what was measured).

# webfront_application_unit(<target> <source>...)
#
# Compiles these sources of the target at -O1 where the configuration asks for more (Release, RelWithDebInfo); Debug and
# MinSizeRel keep their level, and so does everything else in the target. Keep in such a source the application and its
# registrations, and nothing that must be fast: a computation belongs in a unit of its own.
#
# With MSVC, and clang-cl, it changes nothing: /O1 saved 13 % there, and the compiler warns of each option it overrides (D9025).
#
# The option is a property of the source: every target of the same directory that compiles it gets the same level.
function(webfront_application_unit target)
    if(NOT TARGET ${target})
        message(FATAL_ERROR "webfront_application_unit: ${target} is not a target")
    endif()
    if(NOT ARGN)
        message(FATAL_ERROR "webfront_application_unit: which source of ${target} instantiates the application?")
    endif()
    foreach(_source IN LISTS ARGN)
        # Relative as for target_sources(): to the directory of the call.
        cmake_path(ABSOLUTE_PATH _source BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
        if(NOT EXISTS "${_source}")
            message(FATAL_ERROR "webfront_application_unit: no source ${_source}")
        endif()
        # A unity build would compile it with the sources it is grouped with, at their level.
        set_property(SOURCE "${_source}" TARGET_DIRECTORY ${target} PROPERTY SKIP_UNITY_BUILD_INCLUSION ON)
        if(NOT CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            set_property(SOURCE "${_source}" TARGET_DIRECTORY ${target} APPEND PROPERTY COMPILE_OPTIONS
                "$<$<CONFIG:Release,RelWithDebInfo>:-O1>")
        endif()
    endforeach()
endfunction()
