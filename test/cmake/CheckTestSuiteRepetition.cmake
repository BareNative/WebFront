cmake_minimum_required(VERSION 3.31)
if(NOT ROOT OR NOT WORK)
    message(FATAL_ERROR "ROOT and WORK are required")
endif()
# Every nested command is bounded: a hang then fails here with its output, instead of CTest killing the whole test silently.
function(run_bounded)
    execute_process(${ARGN} TIMEOUT 60 RESULT_VARIABLE status OUTPUT_VARIABLE out ERROR_VARIABLE err)
    if(status MATCHES "timeout")
        message(FATAL_ERROR "A fixture command did not finish within 60 s (it normally takes seconds): ${ARGN}
${out}${err}")
    endif()
    set(result "${status}" PARENT_SCOPE)
    set(output "${out}" PARENT_SCOPE)
    set(error "${err}" PARENT_SCOPE)
endfunction()
# KERNEL_COUNT is empty where the video clients are not the subject: the result must not depend on the machine.
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/source")
file(WRITE "${WORK}/source/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.31)
project(StatefulTests LANGUAGES NONE)
enable_testing()
add_test(NAME Prepare COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/prepare.cmake")
set_tests_properties(Prepare PROPERTIES FIXTURES_SETUP Fresh)
add_test(NAME Mutate COMMAND "${CMAKE_COMMAND}" -P "${CMAKE_CURRENT_SOURCE_DIR}/mutate.cmake")
set_tests_properties(Mutate PROPERTIES FIXTURES_REQUIRED Fresh)
]=])
file(WRITE "${WORK}/source/prepare.cmake" "file(WRITE state fresh)\n")
file(WRITE "${WORK}/source/mutate.cmake" [=[
file(READ state value)
if(NOT value STREQUAL "fresh")
    message(FATAL_ERROR "Fixture must be prepared before each mutation")
endif()
file(WRITE state consumed)
]=])
run_bounded(COMMAND "${CMAKE_COMMAND}" -S "${WORK}/source" -B "${WORK}/build")
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Fixture configure failed: ${output}${error}")
endif()
get_filename_component(cmake_bin "${CMAKE_COMMAND}" DIRECTORY)
find_program(CTEST_EXECUTABLE ctest HINTS "${cmake_bin}" REQUIRED)
# This is the old CI command: the second mutation must fail, even though Prepare ran three times.
run_bounded(COMMAND "${CTEST_EXECUTABLE}" --test-dir "${WORK}/build" -C Release --repeat until-fail:3 --output-on-failure)
if(result EQUAL 0 OR NOT "${output}${error}" MATCHES "Fixture must be prepared")
    message(FATAL_ERROR "The fixture did not expose repetition of individual mutations: ${output}${error}")
endif()
run_bounded(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/build -DCONFIG=Release -DREPEAT=3 -DKERNEL_COUNT= -P "${ROOT}/test/cmake/RunTestSuite.cmake")
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Whole-suite repetition failed: ${output}${error}")
endif()
foreach(pass RANGE 1 3)
    if(NOT EXISTS "${WORK}/build/test-results-${pass}.xml")
        message(FATAL_ERROR "Missing JUnit report for suite pass ${pass}")
    endif()
endforeach()
# A shorter successful rerun must discard old passes without touching unrelated reports.
file(WRITE "${WORK}/build/test-results-manual.xml" "keep")
file(WRITE "${WORK}/build/test-results-2-extra.xml" "keep")
run_bounded(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/build -DCONFIG=Release -DREPEAT=1 -P "${ROOT}/test/cmake/RunTestSuite.cmake")
if(NOT result EQUAL 0 OR EXISTS "${WORK}/build/test-results-2.xml" OR EXISTS "${WORK}/build/test-results-3.xml"
    OR NOT EXISTS "${WORK}/build/test-results-manual.xml" OR NOT EXISTS "${WORK}/build/test-results-2-extra.xml")
    message(FATAL_ERROR "A shorter rerun must keep only its own numbered reports: ${output}${error}")
endif()
# A relative build directory (the container jobs of the CI pass "build") designates the same directory for the reports as for CTest.
file(WRITE "${WORK}/build/test-results-3.xml" "stale")
run_bounded(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=build -DCONFIG=Release -DREPEAT=2 -DKERNEL_COUNT= -P "${ROOT}/test/cmake/RunTestSuite.cmake"
    WORKING_DIRECTORY "${WORK}")
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Repetition with a relative build directory failed: ${output}${error}")
endif()
foreach(pass RANGE 1 2)
    if(NOT EXISTS "${WORK}/build/test-results-${pass}.xml")
        message(FATAL_ERROR "A relative build directory must keep the JUnit report of pass ${pass} in it")
    endif()
endforeach()
if(EXISTS "${WORK}/build/build" OR EXISTS "${WORK}/build/test-results-3.xml")
    message(FATAL_ERROR "A relative build directory must not nest its reports nor keep a stale numbered report")
endif()
# Recreate the successful reports to exercise cleanup when the next invocation fails early.
run_bounded(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/build -DCONFIG=Release -DREPEAT=3 -DKERNEL_COUNT= -P "${ROOT}/test/cmake/RunTestSuite.cmake")
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Preparing reports for the failed rerun failed: ${output}${error}")
endif()
# Failures must stop the loop and propagate a nonzero process status.
file(WRITE "${WORK}/source/mutate.cmake" "message(FATAL_ERROR \"Deliberate suite failure\")\n")
run_bounded(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/build -DCONFIG=Release -DREPEAT=3 -DKERNEL_COUNT= -P "${ROOT}/test/cmake/RunTestSuite.cmake")
if(result EQUAL 0 OR EXISTS "${WORK}/build/test-results-2.xml" OR EXISTS "${WORK}/build/test-results-3.xml"
    OR NOT "${output}${error}" MATCHES "Deliberate suite failure")
    message(FATAL_ERROR "The runner must stop at the first failed suite: ${output}${error}")
endif()

# Worker bounds are checked before CTest can accidentally choose unbounded parallelism.
foreach(parallel 0 -1 invalid)
    run_bounded(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/build -DPARALLEL=${parallel}
        -P "${ROOT}/test/cmake/RunTestSuite.cmake")
    if(result EQUAL 0 OR NOT "${output}${error}" MATCHES "PARALLEL must be a positive integer")
        message(FATAL_ERROR "Invalid parallelism was not rejected: ${output}${error}")
    endif()
endforeach()

# A failed Xvfb launch is an unsuccessful invocation too: stale reports must already be gone.
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    file(WRITE "${WORK}/build/test-results-2.xml" "stale")
    run_bounded(COMMAND "${CMAKE_COMMAND}" -E env WEBFRONT_TEST_SHARED_DISPLAY=0
        "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/build -DXVFB_RUN=${CMAKE_COMMAND}
        -P "${ROOT}/test/cmake/RunTestSuite.cmake")
    if(result EQUAL 0 OR EXISTS "${WORK}/build/test-results-2.xml"
        OR NOT EXISTS "${WORK}/build/test-results-manual.xml")
        message(FATAL_ERROR "A failed display launch must discard only numbered stale reports: ${output}${error}")
    endif()
    # The display is the same from the first test to the last: its server must not reset when a test leaves it without a client.
    file(WRITE "${WORK}/xvfb-run" "#!/bin/sh\necho \"$@\" > '${WORK}/display-arguments'\n")
    file(CHMOD "${WORK}/xvfb-run" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    run_bounded(COMMAND "${CMAKE_COMMAND}" -E env WEBFRONT_TEST_SHARED_DISPLAY=0
        "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/build -DXVFB_RUN=${WORK}/xvfb-run -P "${ROOT}/test/cmake/RunTestSuite.cmake")
    file(READ "${WORK}/display-arguments" arguments)
    if(NOT result EQUAL 0 OR NOT arguments MATCHES " -noreset")
        message(FATAL_ERROR "The display of the suite resets between two tests: ${arguments}${output}${error}")
    endif()
endif()

# A label exclusion leaves out the tests carrying it, and only them.
file(MAKE_DIRECTORY "${WORK}/labels/source")
file(WRITE "${WORK}/labels/source/CMakeLists.txt" [=[
cmake_minimum_required(VERSION 3.31)
project(Labelled LANGUAGES NONE)
enable_testing()
add_test(NAME Standard COMMAND "${CMAKE_COMMAND}" -E true)
add_test(NAME Portable COMMAND "${CMAKE_COMMAND}" -E false)
set_tests_properties(Portable PROPERTIES LABELS portability)
add_test(NAME Quick COMMAND "${CMAKE_COMMAND}" -E false)
set_tests_properties(Quick PROPERTIES LABELS fast)
]=])
run_bounded(COMMAND "${CMAKE_COMMAND}" -S "${WORK}/labels/source" -B "${WORK}/labels/build")
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Label fixture configure failed: ${output}${error}")
endif()
# The exclusion is a regular expression of labels: the standard tier of the CI leaves two of them out.
run_bounded(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/labels/build -DCONFIG=Release "-DLABEL_EXCLUDE=^(portability|fast)$"
    -P "${ROOT}/test/cmake/RunTestSuite.cmake")
if(NOT result EQUAL 0 OR "${output}${error}" MATCHES "Portable|Quick")
    message(FATAL_ERROR "The excluded labels must not run: ${output}${error}")
endif()
run_bounded(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/labels/build -DCONFIG=Release -DLABEL_EXCLUDE=portability
    -P "${ROOT}/test/cmake/RunTestSuite.cmake")
if(result EQUAL 0 OR "${output}${error}" MATCHES "Portable" OR NOT "${output}${error}" MATCHES "Quick")
    message(FATAL_ERROR "Only the excluded label must be left out: ${output}${error}")
endif()
run_bounded(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/labels/build -DCONFIG=Release
    -P "${ROOT}/test/cmake/RunTestSuite.cmake")
if(result EQUAL 0)
    message(FATAL_ERROR "Without an exclusion the portability test must run and fail: ${output}${error}")
endif()

# A virtual Mac whose kernel nears the limit of its video clients: the pass that would meet it is not run, and the failure says why.
if(NOT CMAKE_HOST_SYSTEM_NAME STREQUAL "Windows")
    file(WRITE "${WORK}/source/mutate.cmake" "")
    # Each call finds 400 more: 1, 401, 801, then 1201.
    file(WRITE "${WORK}/growing" "#!/bin/sh\nn=$(cat '${WORK}/clients')\necho \"$1 = $n\"\necho $((n + 400)) > '${WORK}/clients'\n")
    file(WRITE "${WORK}/absent" "#!/bin/sh\necho \"$1 = <no such class>\"\n")
    file(CHMOD "${WORK}/growing" "${WORK}/absent" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    file(WRITE "${WORK}/clients" "1\n")
    run_bounded(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/build -DREPEAT=4 -DKERNEL_COUNT=${WORK}/growing
        -P "${ROOT}/test/cmake/RunTestSuite.cmake")
    # On Linux the suite runs under xvfb-run, some versions of which send the errors of its command to the standard output.
    if(result EQUAL 0 OR NOT output MATCHES "before pass 2: 401 video clients in the kernel, 400 more"
        OR NOT "${output}${error}" MATCHES "Pass 3 is not run"
        OR NOT EXISTS "${WORK}/build/test-results-2.xml" OR EXISTS "${WORK}/build/test-results-3.xml")
        message(FATAL_ERROR "The pass that would meet the limit of the video clients must not run: ${output}${error}")
    endif()
    file(WRITE "${WORK}/clients" "1\n")
    run_bounded(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/build -DREPEAT=2 -DKERNEL_COUNT=${WORK}/growing
        -P "${ROOT}/test/cmake/RunTestSuite.cmake")
    if(NOT result EQUAL 0 OR NOT EXISTS "${WORK}/build/test-results-2.xml")
        message(FATAL_ERROR "A suite that stays under the limit must run whole: ${output}${error}")
    endif()
    run_bounded(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK}/build -DREPEAT=2 -DKERNEL_COUNT=${WORK}/absent
        -P "${ROOT}/test/cmake/RunTestSuite.cmake")
    if(NOT result EQUAL 0 OR output MATCHES "video clients")
        message(FATAL_ERROR "A machine without this class must run as before: ${output}${error}")
    endif()
endif()
