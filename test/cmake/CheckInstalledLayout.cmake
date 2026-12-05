# find_package(WebFront) on an installation with a non-default CMAKE_INSTALL_INCLUDEDIR. Header-only: WebFront is configured and installed, nothing is compiled.
#   cmake -DROOT=<checkout> -DWORK=<scratch> -DSTDNET_SOURCE=<stdnet> -DSTDEXEC_SOURCE=<stdexec or empty>
#         -DTEST_GENERATOR=<g> -DTEST_CXX_COMPILER=<c> -P CheckInstalledLayout.cmake
cmake_minimum_required(VERSION 3.31)
file(REMOVE_RECURSE "${WORK}")
set(prefix "${WORK}/prefix")
function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "${ARGN} failed (${result}):\n${output}")
    endif()
endfunction()
set(common -G "${TEST_GENERATOR}" "-DCMAKE_CXX_COMPILER=${TEST_CXX_COMPILER}" -DCMAKE_BUILD_TYPE=Release
    -DCMAKE_CXX_SCAN_FOR_MODULES=OFF)
run("${CMAKE_COMMAND}" -S "${ROOT}" -B "${WORK}/webfront" ${common} -DCMAKE_INSTALL_INCLUDEDIR=headers/wf
    "-DWEBFRONT_STDNET_SOURCE_DIR=${STDNET_SOURCE}" "-DWEBFRONT_STDEXEC_SOURCE_DIR=${STDEXEC_SOURCE}"
    -DWEBFRONT_AUTODETECT_NATIVE=OFF -DWEBFRONT_BUILD_EXAMPLES=OFF -DWEBFRONT_ENABLE_TESTING=OFF -DENABLE_CACHE=OFF)
foreach(component WebFront WebFrontBdd)
    run("${CMAKE_COMMAND}" --install "${WORK}/webfront" --prefix "${prefix}" --component ${component} --config Release)
endforeach()
if(NOT EXISTS "${prefix}/headers/wf/webfront/WebFront.hpp")
    message(FATAL_ERROR "The headers were not installed in CMAKE_INSTALL_INCLUDEDIR")
endif()

file(CONFIGURE OUTPUT "${WORK}/consumer/CMakeLists.txt" CONTENT [=[
cmake_minimum_required(VERSION 3.31)
project(Layout LANGUAGES CXX)
find_package(WebFront CONFIG REQUIRED)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/main.cpp" "int main() {}\n")
target_link_libraries(app PRIVATE WebFront::WebFront WebFront::Bdd)
]=] @ONLY)
run("${CMAKE_COMMAND}" -S "${WORK}/consumer" -B "${WORK}/consumer-build" ${common} "-DCMAKE_PREFIX_PATH=${prefix}")
