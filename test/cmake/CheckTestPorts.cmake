# SPDX-License-Identifier: Apache-2.0 OR CECILL-B
# Author: Ambroise Leclerc
# Created: 2026-12-26
#
# WebFront — tests/cmake
# Role: Fails when a browser test depends on a fixed port, which another program of the machine may hold.
# Thread: worker-safe | Alloc: unrestricted
# LLM: CMake script of the TestPorts CTest case; a test listens on "0" or asks test/driver/TestPort.hpp, and only a case that is
#      about the default port belongs in the exemptions below
#
#   cmake -DROOT=<checkout> -P test/cmake/CheckTestPorts.cmake
cmake_minimum_required(VERSION 3.31)

if(NOT ROOT)
    message(FATAL_ERROR "ROOT is required")
endif()

# An application that chooses no port is not one of them: it takes 9002, and a free port when another program holds it (#617).
# The programs that open a server or a window. The unit tests run on mock networks and write addresses that nothing opens.
set(directories test/web test/driver test/mobile)
# The case that is about the port 9002: it accepts that another program holds it.
set(exempt test/web/WebKitGTKDirectView.cpp)

# Brackets are turned into parentheses below, so "(::1)" stands for "[::1]".
set(loopback "(127\\.0\\.0\\.[0-9]+|localhost|\\(::1\\))")
set(patterns
    "9002"
    "${loopback}:[1-9][0-9]*"
    "\"(127\\.0\\.0\\.[0-9]+|localhost|::1)\", *\"[1-9][0-9]*\""
    "\\.port *= *\"[1-9]"
    "open\\(\"[1-9][0-9]*\"")

set(offences "")
foreach(directory IN LISTS directories)
    file(GLOB_RECURSE sources RELATIVE "${ROOT}" "${ROOT}/${directory}/*.cpp" "${ROOT}/${directory}/*.hpp" "${ROOT}/${directory}/*.mm")
    foreach(source IN LISTS sources)
        if(source IN_LIST exempt)
            continue()
        endif()
        file(READ "${ROOT}/${source}" content)
        # One list item per line, whatever the line holds.
        string(REPLACE ";" "," content "${content}")
        string(REPLACE "[" "(" content "${content}")
        string(REPLACE "]" ")" content "${content}")
        string(REPLACE "\\\n" "\n" content "${content}")
        string(REPLACE "\n" ";" lines "${content}")
        set(number 0)
        foreach(line IN LISTS lines)
            math(EXPR number "${number} + 1")
            if(line MATCHES "^[ \t]*//")
                continue()
            endif()
            foreach(pattern IN LISTS patterns)
                if(line MATCHES "${pattern}")
                    string(STRIP "${line}" stripped)
                    string(APPEND offences "\n  ${source}:${number}: ${stripped}")
                    break()
                endif()
            endforeach()
        endforeach()
    endforeach()
endforeach()

if(offences)
    message(FATAL_ERROR "A browser test depends on a fixed port, which another program of the machine may hold. Listen on \"0\" and "
        "read Server::port(), or ask webfront::testdriver::freePort() (test/driver/TestPort.hpp):${offences}")
endif()
