# webfront_embed_project() from a parent project (#1224): the build compiles the driver of the developer environment, runs
# `wf embed` on the project of the interface and compiles its header; an unchanged interface is not compiled again, a changed
# module is, a module that does not compile fails the build with the error of wf, and nothing is generated in the project.
#   cmake -DROOT=<checkout> -DWORK_DIR=<scratch> -DNATIVE_OPTION=<WEBFRONT_EMBED_...> -DBOOTSTRAP_DIR=<dir of environment.tgz>
#         [-DCPM_MODULE=...] [-DDEPENDENCY_ARGS=...] [-DTEST_GENERATOR=...] [-DTEST_CXX_COMPILER=...]
#         [-DTEST_CXX_COMPILER_LAUNCHER=...] [-DTEST_BUILD_TYPE=...] -P CheckEmbedProject.cmake
cmake_minimum_required(VERSION 3.31)
if(NOT ROOT OR NOT WORK_DIR OR NOT NATIVE_OPTION OR NOT BOOTSTRAP_DIR)
    message(FATAL_ERROR "ROOT, WORK_DIR, NATIVE_OPTION and BOOTSTRAP_DIR are required")
endif()
if(NOT TEST_BUILD_TYPE)
    set(TEST_BUILD_TYPE Release)
endif()

# A space in the path: the build tool must take the inputs as they are.
set(project "${WORK_DIR}/the interface")
set(build "${WORK_DIR}/build")
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${project}/ui")
file(WRITE "${project}/webfront.project.json" [[{
  "format": 1,
  "name": "greeting",
  "version": "0.1.0",
  "entries": {"main": "ui/main.ts"},
  "providers": {"GreetingUI": {"entry": "main", "output": "generated/GreetingUI.hpp"}}
}
]])
file(WRITE "${project}/ui/main.ts" "import {greeting} from './greeting';\ndocument.getElementById('root')!.textContent = greeting;\n")
file(WRITE "${project}/ui/greeting.ts" "export const greeting: string = 'first greeting';\n")

set(configure_args "")
if(TEST_GENERATOR)
    list(APPEND configure_args -G "${TEST_GENERATOR}")
endif()
if(TEST_CXX_COMPILER)
    list(APPEND configure_args "-DCMAKE_CXX_COMPILER=${TEST_CXX_COMPILER}")
endif()
if(TEST_CXX_COMPILER_LAUNCHER)
    list(APPEND configure_args "-DCMAKE_CXX_COMPILER_LAUNCHER:STRING=${TEST_CXX_COMPILER_LAUNCHER}")
endif()
function(configure out_result out_output)
    execute_process(COMMAND "${CMAKE_COMMAND}" ${configure_args} -S "${ROOT}/test/cmake/embed-project" -B "${build}"
        "-DWEBFRONT_SOURCE_DIR=${ROOT}" "-DUI_PROJECT=${project}" "-DCPM_MODULE=${CPM_MODULE}" ${DEPENDENCY_ARGS}
        "-D${NATIVE_OPTION}=ON" "-DWEBFRONT_BOOTSTRAP_DIR=${BOOTSTRAP_DIR}" -DENABLE_CACHE=OFF "-DCMAKE_BUILD_TYPE=${TEST_BUILD_TYPE}"
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    set(${out_result} "${result}" PARENT_SCOPE)
    set(${out_output} "${output}" PARENT_SCOPE)
endfunction()
message(STATUS "Configuring the consumer")
configure(result output)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Consumer configure failed:\n${output}")
endif()

function(build_consumer step out_result out_output)
    message(STATUS "Building the consumer: ${step}")
    execute_process(COMMAND "${CMAKE_COMMAND}" --build "${build}" --config "${TEST_BUILD_TYPE}" --target embed_project --parallel 2
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    set(${out_result} "${result}" PARENT_SCOPE)
    set(${out_output} "${output}" PARENT_SCOPE)
endfunction()
# Builds the application and requires `expected` in the script of the interface it embeds.
function(require_served step expected)
    build_consumer("${step}" result output)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "Consumer build failed (${step}):\n${output}")
    endif()
    file(GLOB_RECURSE programs "${build}/embed_project" "${build}/embed_project.exe")
    list(FILTER programs EXCLUDE REGEX "/CMakeFiles/")
    list(GET programs 0 program)
    execute_process(COMMAND "${program}" RESULT_VARIABLE status OUTPUT_VARIABLE script)
    string(FIND "${script}" "${expected}" position)
    if(NOT status EQUAL 0 OR position EQUAL -1)
        message(FATAL_ERROR "The application does not embed '${expected}' (${step}, status ${status}):\n${script}")
    endif()
endfunction()

require_served("the first time" "first greeting")
file(GLOB_RECURSE header "${build}/GreetingUI.hpp")
list(LENGTH header count)
if(NOT count EQUAL 1)
    message(FATAL_ERROR "The build tree holds ${count} headers of the interface: ${header}")
endif()
file(TIMESTAMP "${header}" embedded "%s" UTC)
execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1.1)
require_served("again, without a change" "first greeting")
file(TIMESTAMP "${header}" again "%s" UTC)
if(NOT again STREQUAL embedded)
    message(FATAL_ERROR "An unchanged interface was compiled again")
endif()

# A module that the entry only reaches through an import.
file(WRITE "${project}/ui/greeting.ts" "export const greeting: string = 'second greeting';\n")
require_served("after a change of an imported module" "second greeting")

file(WRITE "${project}/ui/greeting.ts" "export const greeting: string = ;\n")
build_consumer("with a module that does not compile" result output)
if(result EQUAL 0 OR NOT output MATCHES "wf embed GreetingUI failed" OR NOT output MATCHES "ui/greeting.ts")
    message(FATAL_ERROR "A module that does not compile must fail the build and be named (status ${result}):\n${output}")
endif()
file(WRITE "${project}/ui/greeting.ts" "export const greeting: string = 'third greeting';\n")
require_served("once the module is repaired" "third greeting")

# A module that takes the place of the one the import found: .ts comes before .js. Twice, since the date of a directory of NTFS
# told ninja of every other change only.
file(WRITE "${project}/ui/greeting.js" "export const greeting = 'fourth greeting';\n")
file(REMOVE "${project}/ui/greeting.ts")
require_served("with the module in JavaScript" "fourth greeting")
foreach(greeting third fifth)
    file(REMOVE "${project}/ui/greeting.ts")
    require_served("with the module in JavaScript again" "fourth greeting")
    file(WRITE "${project}/ui/greeting.ts" "export const greeting: string = '${greeting} greeting';\n")
    require_served("with a module that comes first" "${greeting} greeting")
endforeach()

# The first package of a project brings its lock: the build then restores what it names, here nothing yet.
file(WRITE "${project}/webfront-packages.lock.json" "{\"format\": 1, \"roots\": {}, \"packages\": {}}\n")
file(TIMESTAMP "${header}" embedded "%s" UTC)
execute_process(COMMAND "${CMAKE_COMMAND}" -E sleep 1.1)
require_served("with the first lock of the project" "fifth greeting")
file(TIMESTAMP "${header}" again "%s" UTC)
if(again STREQUAL embedded)
    message(FATAL_ERROR "The interface was not compiled again when the project got its lock")
endif()

if(EXISTS "${project}/generated")
    message(FATAL_ERROR "The build wrote the provider in the project of the interface")
endif()

# A provider the manifest does not declare stops the configuration, which names it.
file(READ "${project}/webfront.project.json" manifest)
string(REPLACE "GreetingUI\"" "OtherUI\"" manifest "${manifest}")
file(WRITE "${project}/webfront.project.json" "${manifest}")
configure(result output)
if(result EQUAL 0 OR NOT output MATCHES "declares no provider 'GreetingUI'")
    message(FATAL_ERROR "A missing provider must stop the configuration (status ${result}):\n${output}")
endif()
