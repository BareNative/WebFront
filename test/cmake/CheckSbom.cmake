# webfront_write_sbom() writes SPDX JSON that lists the dependencies, the packages of a lock and the declared ones.
# Usage: cmake -DROOT=<checkout> -DWORK=<scratch directory> -P CheckSbom.cmake
cmake_minimum_required(VERSION 3.31)
include("${ROOT}/cmake/WebFrontSbom.cmake")
file(REMOVE_RECURSE "${WORK}")
set(ENV{SOURCE_DATE_EPOCH} 0)
# Stand-ins for what a configured build knows: a stdnet that is this checkout (a git one or not), and a stdexec.
set(stdexec_stand_in "${WORK}/stdexec")
function(_webfront_sbom_stdnet_source out)
    set(${out} "${ROOT}" PARENT_SCOPE)
endfunction()
function(_webfront_sbom_stdexec_source out)
    set(${out} "${stdexec_stand_in}" PARENT_SCOPE)
endfunction()
string(ASCII 9 tab)
webfront_write_sbom(OUTPUT "${WORK}/sbom.json" NAME "Life \"demo\"" VERSION 1.2.3
    LOCK "${ROOT}/js/developer/webfront-packages.lock.json"
    PACKAGE WebView2 1.0.3537.50 https://www.nuget.org/packages/Microsoft.Web.WebView2)
file(READ "${WORK}/sbom.json" sbom)
# A version CMake reads as false, and control characters, give valid JSON.
webfront_write_sbom(OUTPUT "${WORK}/odd.json" NAME "a${tab}b\nc" VERSION 0)
file(READ "${WORK}/odd.json" odd)
string(JSON odd_name GET "${odd}" name)
if(NOT odd_name STREQUAL "a${tab}b\nc" OR odd MATCHES "a${tab}b")
    message(FATAL_ERROR "Control characters are not escaped")
endif()

string(JSON version GET "${sbom}" spdxVersion)
string(JSON application GET "${sbom}" name)
string(JSON created GET "${sbom}" creationInfo created)
if(NOT version STREQUAL "SPDX-2.3" OR NOT application STREQUAL "Life \"demo\"" OR NOT created STREQUAL "1970-01-01T00:00:00Z")
    message(FATAL_ERROR "Unexpected document: ${version} ${application} ${created}")
endif()

file(READ "${ROOT}/js/developer/webfront-packages.lock.json" lock)
string(JSON locked LENGTH "${lock}" packages)
string(JSON listed LENGTH "${sbom}" packages)
string(JSON related LENGTH "${sbom}" relationships)
math(EXPR expected "${locked} + 5")  # the application, WebFront, stdnet, stdexec and WebView2 (no compiler in a script)
if(NOT listed EQUAL expected OR NOT related EQUAL expected)
    message(FATAL_ERROR "Expected ${expected} packages and relationships, got ${listed} and ${related}")
endif()
foreach(name WebFront stdnet stdexec esbuild-wasm WebView2)
    if(NOT sbom MATCHES "\"name\": \"${name}\"")
        message(FATAL_ERROR "${name} is missing from the SBOM")
    endif()
endforeach()

# The same inputs give the same bytes.
webfront_write_sbom(OUTPUT "${WORK}/again.json" NAME "Life \"demo\"" VERSION 1.2.3
    LOCK "${ROOT}/js/developer/webfront-packages.lock.json"
    PACKAGE WebView2 1.0.3537.50 https://www.nuget.org/packages/Microsoft.Web.WebView2)
file(SHA256 "${WORK}/sbom.json" first)
file(SHA256 "${WORK}/again.json" second)
if(NOT first STREQUAL second)
    message(FATAL_ERROR "The SBOM is not reproducible")
endif()

foreach(field licenseConcluded copyrightText)
    math(EXPR last "${listed} - 1")
    foreach(index RANGE ${last})
        string(JSON value GET "${sbom}" packages ${index} ${field})
    endforeach()
endforeach()

# Another date, another document: the namespace follows. Without a fetched stdexec, none is listed.
set(ENV{SOURCE_DATE_EPOCH} 86400)
set(stdexec_stand_in "")
webfront_write_sbom(OUTPUT "${WORK}/later.json" NAME demo VERSION 1)
file(READ "${WORK}/later.json" later)
set(ENV{SOURCE_DATE_EPOCH} 0)
webfront_write_sbom(OUTPUT "${WORK}/earlier.json" NAME demo VERSION 1)
file(READ "${WORK}/earlier.json" earlier)
string(JSON later_namespace GET "${later}" documentNamespace)
string(JSON earlier_namespace GET "${earlier}" documentNamespace)
if(later_namespace STREQUAL earlier_namespace OR later MATCHES "\"name\": \"stdexec\"")
    message(FATAL_ERROR "The namespace ignores the date, or an unused stdexec is listed")
endif()

# Licenses: declared by the sources, by the application, never concluded. Engines and system libraries are listed.
webfront_write_sbom(OUTPUT "${WORK}/full.json" NAME demo VERSION 1 LICENSE MIT
    LOCK "${ROOT}/js/developer/webfront-packages.lock.json"
    PACKAGE extra 2 https://example.org/extra
    SYSTEM OpenSSL 3.5.0
    ENGINES WebView2 WKWebView AndroidWebView
    LICENSES extra BSD-3-Clause OpenSSL Apache-2.0 "WebView2 Runtime" "not an expression!")
file(READ "${WORK}/full.json" full)
string(JSON count LENGTH "${full}" packages)
math(EXPR last "${count} - 1")
foreach(index RANGE ${last})
    string(JSON name GET "${full}" packages ${index} name)
    string(JSON license GET "${full}" packages ${index} licenseDeclared)
    string(JSON concluded GET "${full}" packages ${index} licenseConcluded)
    if(NOT concluded STREQUAL "NOASSERTION")
        message(FATAL_ERROR "A license was concluded for ${name}")
    endif()
    string(MAKE_C_IDENTIFIER "${name}" key)
    set(license_${key} "${license}")
endforeach()
foreach(expected "demo=MIT" "WebFront=Apache-2.0 OR CECILL-B" "stdnet=Apache-2.0 WITH LLVM-exception" "react=MIT"
        "extra=BSD-3-Clause" "OpenSSL=Apache-2.0" "WebView2 Runtime=NOASSERTION" "WebKit.framework=NOASSERTION" "Android System WebView=NOASSERTION"
        "Microsoft.Web.WebView2=NOASSERTION"
        "org.webfront:webfront=Apache-2.0 OR CECILL-B" "androidx.webkit:webkit=Apache-2.0")
    string(REGEX REPLACE "=.*" "" name "${expected}")
    string(REGEX REPLACE "^[^=]*=" "" license "${expected}")
    string(MAKE_C_IDENTIFIER "${name}" key)
    if(NOT "${license_${key}}" STREQUAL license)
        message(FATAL_ERROR "License of ${name}: '${license_${key}}', expected '${license}'")
    endif()
endforeach()

# The SBOM names the androidx.webkit the AAR requests, without asserting the version the application resolves, and the AAR at the version of the headers.
file(READ "${ROOT}/platform/android/webfront/build.gradle.kts" gradle_file)
if(NOT gradle_file MATCHES "androidx\\.webkit:webkit:([0-9.]+)")
    message(FATAL_ERROR "platform/android/webfront/build.gradle.kts declares no androidx.webkit")
endif()
set(declared "${CMAKE_MATCH_1}")
if(NOT full MATCHES "\"name\": \"androidx\\.webkit:webkit\", \"versionInfo\": \"NOASSERTION\"[^}]*requests version ${declared}[;,]")
    message(FATAL_ERROR "The SBOM does not say that the AAR requests androidx.webkit ${declared}")
endif()
file(READ "${ROOT}/include/webfront/WebFront.hpp" header)
string(REGEX MATCH "string_view version = \"([^\"]+)\"" _ "${header}")
if(NOT full MATCHES "\"name\": \"org\\.webfront:webfront\", \"versionInfo\": \"${CMAKE_MATCH_1}\"")
    message(FATAL_ERROR "The SBOM does not give the AAR the version ${CMAKE_MATCH_1} of the headers")
endif()
