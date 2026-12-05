# webfront_package(): refused arguments, the installer's configuration of this platform, what is staged, and the signing
# command run on the staged executable. The application is built; no installer is produced (CI does that for Life).
#   cmake -DROOT=<checkout> -DWORK=<scratch> -DTEST_GENERATOR=<g> -DTEST_CXX_COMPILER=<c> -DDEPENDENCY_ARGS=<args>
#         -DCPM_MODULE=<CPM> -P CheckApplicationPackage.cmake
cmake_minimum_required(VERSION 3.31)
file(REMOVE_RECURSE "${WORK}")
function(configure directory expected_error)
    execute_process(COMMAND "${CMAKE_COMMAND}" -S "${ROOT}/test/cmake/application-package" -B "${directory}"
        -G "${TEST_GENERATOR}" "-DCMAKE_CXX_COMPILER=${TEST_CXX_COMPILER}" -DCMAKE_BUILD_TYPE=Release
        "-DWEBFRONT_SOURCE_DIR=${ROOT}" "-DCPM_MODULE=${CPM_MODULE}" ${DEPENDENCY_ARGS} -DENABLE_CACHE=OFF
        -DWEBFRONT_AUTODETECT_NATIVE=OFF ${ARGN}
        RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE output)
    if(expected_error STREQUAL "")
        if(NOT result EQUAL 0)
            message(FATAL_ERROR "Configuration failed:\n${output}")
        endif()
    elseif(result EQUAL 0 OR NOT output MATCHES "${expected_error}")
        message(FATAL_ERROR "Expected '${expected_error}', got (${result}):\n${output}")
    endif()
endfunction()
function(expect_match content pattern)
    if(NOT "${content}" MATCHES "${pattern}")
        message(FATAL_ERROR "Missing '${pattern}' in:\n${content}")
    endif()
endfunction()

configure("${WORK}/bad-version" "requires VERSION x.y.z" -DPACKAGE_VERSION_UNDER_TEST=1.0)
configure("${WORK}/twice" "already" -DPACKAGE_VERSION_UNDER_TEST=1.0.0 -DPACKAGE_TWICE=ON)

set(build "${WORK}/build")
configure("${build}" "" -DPACKAGE_VERSION_UNDER_TEST=1.2.3)
file(READ "${build}/CPackConfig.cmake" cpack)
expect_match("${cpack}" "CPACK_PACKAGE_NAME \"demo-app\"")
expect_match("${cpack}" "CPACK_PACKAGE_VERSION \"1.2.3\"")
expect_match("${cpack}" "webfront_app")
if(CMAKE_HOST_WIN32)
    expect_match("${cpack}" "CPACK_GENERATOR \"NSIS\"")
    set(executable "bin/demo-app.exe")
    set(sbom "demo-app.spdx.json")
elseif(CMAKE_HOST_APPLE)
    expect_match("${cpack}" "CPACK_GENERATOR \"DragNDrop\"")
    set(executable "demo-app.app/Contents/MacOS/demo-app")
    set(sbom "demo-app.app/Contents/Resources/demo-app.spdx.json")
else()
    expect_match("${cpack}" "CPACK_GENERATOR \"DEB\"")
    set(executable "bin/demo-app")
    set(sbom "share/doc/demo-app/demo-app.spdx.json")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" --build "${build}" --config Release --target demo-app COMMAND_ERROR_IS_FATAL ANY
    OUTPUT_QUIET)
execute_process(COMMAND "${CMAKE_COMMAND}" --install "${build}" --config Release --component webfront_app --prefix "${WORK}/stage"
    COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
foreach(file "${executable}" "${sbom}")
    if(NOT EXISTS "${WORK}/stage/${file}")
        message(FATAL_ERROR "The staged tree lacks ${file}")
    endif()
endforeach()
file(READ "${build}/signed.txt" signed)
if(CMAKE_HOST_APPLE)
    expect_match("${signed}" "demo-app\\.app$")
else()
    expect_match("${signed}" "demo-app(\\.exe)?$")
endif()
# Nothing of WebFront itself goes in an application's package.
if(EXISTS "${WORK}/stage/include")
    message(FATAL_ERROR "The package holds WebFront's headers")
endif()

# The desktop entry quotes the executable and escapes it as the Desktop Entry Specification asks.
if(NOT CMAKE_HOST_WIN32 AND NOT CMAKE_HOST_APPLE)
    configure("${WORK}/spaces" "" -DPACKAGE_VERSION_UNDER_TEST=1.0.0 [[-DOUTPUT_NAME_UNDER_TEST=Demo App $x 100%]])
    file(STRINGS "${WORK}/spaces/webfront-package/demo-app.desktop" exec REGEX "^Exec=")
    set(expected [[Exec="/usr/bin/Demo App \\$x 100%%"]])
    if(NOT exec STREQUAL expected)
        message(FATAL_ERROR "Expected ${expected}, got ${exec}")
    endif()
endif()

# With the WebKitGTK engine, the package depends on it and carries the sandbox profile. Where its development files are
# absent, a stand-in is enough: the application of this test includes nothing of it.
if(NOT CMAKE_HOST_WIN32 AND NOT CMAKE_HOST_APPLE)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(webkit QUIET webkitgtk-6.0)
        if(NOT webkit_FOUND)
            file(WRITE "${WORK}/pkgconfig/webkitgtk-6.0.pc" "Name: webkitgtk-6.0\nDescription: stand-in\nVersion: 2.0\n")
            set(ENV{PKG_CONFIG_PATH} "${WORK}/pkgconfig")
        endif()
        configure("${WORK}/gtk" "" -DPACKAGE_VERSION_UNDER_TEST=1.0.0 -DWEBFRONT_EMBED_WEBKITGTK=ON -DAPPARMOR=ON)
        file(READ "${WORK}/gtk/CPackConfig.cmake" cpack)
        expect_match("${cpack}" "libwebkitgtk-6.0-4")
        expect_match("${cpack}" "postinst")
        file(GLOB profile "${WORK}/gtk/webfront-package/webfront-demo-app")
        file(READ "${profile}" profile)
        expect_match("${profile}" "\"/usr/bin/demo-app\"")

        # The built package holds the profile: nothing is installed on this machine.
        find_program(dpkg_deb dpkg-deb)
        find_program(dpkg_shlibdeps dpkg-shlibdeps)
        find_program(file_utility file)  # CPackDeb needs it for SHLIBDEPS: the CI container lacks it
        if(dpkg_deb AND dpkg_shlibdeps AND file_utility)
            execute_process(COMMAND "${CMAKE_COMMAND}" --build "${WORK}/gtk" --target demo-app COMMAND_ERROR_IS_FATAL ANY
                OUTPUT_QUIET)
            execute_process(COMMAND "${CMAKE_CPACK_COMMAND}" WORKING_DIRECTORY "${WORK}/gtk" RESULT_VARIABLE result
                OUTPUT_VARIABLE output ERROR_VARIABLE output)
            if(NOT result EQUAL 0)
                message(FATAL_ERROR "cpack failed:\n${output}")
            endif()
            file(GLOB package "${WORK}/gtk/*.deb")
            execute_process(COMMAND "${dpkg_deb}" --contents "${package}" OUTPUT_VARIABLE contents COMMAND_ERROR_IS_FATAL ANY)
            foreach(file "etc/apparmor\\.d/webfront-demo-app" "usr/bin/demo-app" "usr/share/applications/demo-app\\.desktop"
                    "usr/share/doc/demo-app/demo-app\\.spdx\\.json")
                expect_match("${contents}" " \\./${file}\n")
            endforeach()
        else()
            message(STATUS "The Debian package is not built: dpkg-deb, dpkg-shlibdeps or file is missing")
        endif()
    endif()
endif()
