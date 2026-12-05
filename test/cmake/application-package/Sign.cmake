# Stands for a signing tool: records the path it is given, and fails on request.
math(EXPR last "${CMAKE_ARGC} - 1")
set(path "${CMAKE_ARGV${last}}")
if(NOT EXISTS "${path}")
    message(FATAL_ERROR "Nothing to sign at ${path}")
endif()
file(WRITE "${RECORD}" "${path}")
