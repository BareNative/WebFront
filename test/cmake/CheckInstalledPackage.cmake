# Installs WebFront from a configured build, then configures and builds the consumer project of
# test/cmake/package-consumer against that installation alone, with every proxy pointing at a closed port and
# FetchContent disconnected: nothing may be downloaded.
#   cmake -DROOT=<checkout> -DBUILD=<build> -DCONFIG=<configuration> -DWORK=<scratch> -DTEST_GENERATOR=<generator>
#         -DTEST_CXX_COMPILER=<compiler> -P CheckInstalledPackage.cmake
cmake_minimum_required(VERSION 3.31)
file(REMOVE_RECURSE "${WORK}")
set(prefix "${WORK}/prefix")
set(config_args "")
if(CONFIG)
    set(config_args --config "${CONFIG}")
endif()
function(run)
    execute_process(COMMAND ${ARGN} RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "${ARGN} failed (${result}):\n${output}")
    endif()
endfunction()
foreach(component WebFront WebFrontBdd)
    run("${CMAKE_COMMAND}" --install "${BUILD}" --prefix "${prefix}" --component ${component} ${config_args})
endforeach()
foreach(expected share/cmake/WebFront/wf/driver/WebFrontWf.cpp share/cmake/WebFront/WebFrontEmbedProjectRun.cmake share/cmake/WebFront/WebFrontEmbedProjectNames.cmake include/webfront/WebFront.hpp include/webfront-deps/stdnet/network share/cmake/WebFront/WebFrontConfig.cmake)
    if(NOT EXISTS "${prefix}/${expected}")
        message(FATAL_ERROR "The installation lacks ${expected}")
    endif()
endforeach()
# The dependencies are apart: nothing of theirs lands where another package would install it.
if(EXISTS "${prefix}/include/network" OR EXISTS "${prefix}/include/stdexec")
    message(FATAL_ERROR "The installation holds dependency headers outside include/webfront-deps")
endif()

foreach(proxy http_proxy https_proxy HTTP_PROXY HTTPS_PROXY ALL_PROXY)
    set(ENV{${proxy}} "http://127.0.0.1:9")
endforeach()
set(ENV{CPM_SOURCE_CACHE} "")
set(consumer "${WORK}/consumer")
run("${CMAKE_COMMAND}" -S "${ROOT}/test/cmake/package-consumer" -B "${consumer}" -G "${TEST_GENERATOR}"
    "-DCMAKE_CXX_COMPILER=${TEST_CXX_COMPILER}" -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=${prefix}"
    -DFETCHCONTENT_FULLY_DISCONNECTED=ON -DCMAKE_CXX_SCAN_FOR_MODULES=OFF
    "-DHELLO_WORLD_SOURCE=${ROOT}/examples/hello-world/HelloWorld.cpp")
if(EXISTS "${consumer}/_deps")
    message(FATAL_ERROR "The consumer fetched dependencies")
endif()
run("${CMAKE_COMMAND}" --build "${consumer}" --config Release --parallel 2)
file(READ "${consumer}/consumer.spdx.json" sbom)
foreach(name WebFront stdnet)
    if(NOT sbom MATCHES "\"name\": \"${name}\"")
        message(FATAL_ERROR "The consumer's SBOM lacks ${name}:\n${sbom}")
    endif()
endforeach()
