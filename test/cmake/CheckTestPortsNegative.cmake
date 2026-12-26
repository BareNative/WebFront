# SPDX-License-Identifier: Apache-2.0 OR CECILL-B
# Author: Ambroise Leclerc
# Created: 2026-12-26
#
# WebFront — tests/cmake
# Role: Proves that the test port guard accepts a port of the system's choice and rejects each way of naming a fixed one.
# Thread: worker-safe | Alloc: unrestricted
# LLM: CMake script of the TestPortsRejectsDrift CTest case; it writes scratch sources and runs CheckTestPorts.cmake on them
#
#   cmake -DROOT=<checkout> -DWORK_DIR=<scratch> -P test/cmake/CheckTestPortsNegative.cmake
cmake_minimum_required(VERSION 3.31)

if(NOT ROOT OR NOT WORK_DIR)
    message(FATAL_ERROR "ROOT and WORK_DIR are required")
endif()
file(REMOVE_RECURSE "${WORK_DIR}")

function(run_guard result_variable output_variable)
    execute_process(
        COMMAND "${CMAKE_COMMAND}" -DROOT=${WORK_DIR} -P "${CMAKE_CURRENT_LIST_DIR}/CheckTestPorts.cmake"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
    set(${result_variable} "${result}" PARENT_SCOPE)
    set(${output_variable} "${output}${error}" PARENT_SCOPE)
endfunction()

file(WRITE "${WORK_DIR}/test/web/Good.cpp" [=[
// A comment may name 127.0.0.1:9002.
Server server("127.0.0.1", "0", root); auto items = list[0];
auto url = "http://127.0.0.1:" + server.port() + "/";
]=])
# The exempted case keeps its fixed port.
file(WRITE "${WORK_DIR}/test/web/WebKitGTKDirectView.cpp" "auto url = \"http://127.0.0.1:9002/\";\n")
run_guard(clean_result clean_output)
if(NOT clean_result EQUAL 0)
    message(FATAL_ERROR "The guard rejects ports of the system's choice:\n${clean_output}")
endif()

# Each drift is written alone, checked, then removed.
function(expect_rejection name content)
    file(WRITE "${WORK_DIR}/test/web/${name}.cpp" "int first;\n${content}\n")
    run_guard(result output)
    if(result EQUAL 0 OR NOT output MATCHES "test/web/${name}\\.cpp:2:")
        message(FATAL_ERROR "The guard accepts ${name}:\n${output}")
    endif()
    file(REMOVE "${WORK_DIR}/test/web/${name}.cpp")
endfunction()

expect_rejection(DefaultPort [=[Frontend::open(view, "9002");]=])
expect_rejection(ServerPort [=[Server server("127.0.0.1", "8080", root);]=])
expect_rejection(PageAddress [=[auto url = "http://localhost:8080/index.html";]=])
expect_rejection(IPv6Address [=[auto url = "http://[::1]:8080/";]=])
expect_rejection(Configuration [=[app_t app({.port = "8080"});]=])
expect_rejection(Frontend [=[Frontend::open("8080", "index.html");]=])
