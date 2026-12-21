# webfront_write_sbom(): the software bill of materials of an application, in SPDX 2.3 JSON (docs/DISTRIBUTION.md).
#
#   webfront_write_sbom(OUTPUT <file> NAME <application> VERSION <version> [LICENSE <SPDX expression>]
#                       [LOCK <webfront-packages.lock.json>]
#                       [PACKAGE <name> <version> <download location>]...
#                       [SYSTEM <name> <version>]...
#                       [ENGINES <WebKitGTK|WebView2|WKWebView|AndroidWebView|CEF|NONE>...]
#                       [LICENSES <package name> <SPDX expression>]...)
#
# It lists WebFront, its C++ dependencies (stdnet, stdexec), the packages of a wf lock (every one the lock holds, whether or
# not its code ended up in the bundle), the C++ standard library of the compiler, the web engines of the enabled frontends
# (or ENGINES; AndroidWebView adds the AAR and androidx.webkit), and the PACKAGE and SYSTEM entries of the application. Licenses are those the sources declare (WebFront,
# stdnet, stdexec, the manifests of the lock) or LICENSES; nothing is concluded. SOURCE_DATE_EPOCH fixes the creation date.
include_guard(GLOBAL)

function(_webfront_sbom_string out value)
    string(REPLACE "\\" "\\\\" value "${value}")
    string(REPLACE "\"" "\\\"" value "${value}")
    foreach(code RANGE 1 31)  # JSON forbids control characters in a string
        string(ASCII ${code} character)
        math(EXPR hex "${code}" OUTPUT_FORMAT HEXADECIMAL)
        string(SUBSTRING "${hex}" 2 -1 hex)
        if(code LESS 16)
            set(hex "0${hex}")
        endif()
        string(REPLACE "${character}" "\\u00${hex}" value "${value}")
    endforeach()
    set(${out} "\"${value}\"" PARENT_SCOPE)
endfunction()

# The source directories the build uses: empty when it has none.
set(_webfront_sbom_root "${CMAKE_CURRENT_LIST_DIR}/.." CACHE INTERNAL "The WebFront sources")
function(_webfront_sbom_webfront_source out)
    set(${out} "${_webfront_sbom_root}" PARENT_SCOPE)
endfunction()
# The version of the headers (`webfront::version`), which is the Maven version of the AAR: from the sources, or the version a find_package
# recorded, or NOASSERTION.
function(_webfront_sbom_header_version out source)
    set(version NOASSERTION)
    if(EXISTS "${source}/include/webfront/WebFront.hpp")
        file(STRINGS "${source}/include/webfront/WebFront.hpp" lines REGEX "string_view version = \"[^\"]+\"")
        if(lines MATCHES "version = \"([^\"]+)\"")
            set(version "${CMAKE_MATCH_1}")
        endif()
    elseif(DEFINED WebFront_VERSION AND NOT WebFront_VERSION STREQUAL "")
        set(version "${WebFront_VERSION}")
    endif()
    set(${out} "${version}" PARENT_SCOPE)
endfunction()
function(_webfront_sbom_stdnet_source out)
    set(${out} "${stdnet_SOURCE_DIR}" PARENT_SCOPE)
endfunction()
function(_webfront_sbom_stdexec_source out)
    set(source "")
    get_property(installed GLOBAL PROPERTY WEBFRONT_SBOM_STDEXEC_SOURCE SET)
    if(installed)  # the installed package says where its copy is, if it has one
        get_property(source GLOBAL PROPERTY WEBFRONT_SBOM_STDEXEC_SOURCE)
        set(${out} "${source}" PARENT_SCOPE)
        return()
    endif()
    # stdnet creates this target when it takes stdexec from FetchContent, and not with standard senders or a parent's target.
    if(TARGET stdnet_stdexec)
        include(FetchContent)
        FetchContent_GetProperties(stdexec SOURCE_DIR source)
    endif()
    set(${out} "${source}" PARENT_SCOPE)
endfunction()

# The commit checked out in `source`, or NOASSERTION: a copy without history says nothing of its revision.
function(_webfront_sbom_revision out source)
    set(revision NOASSERTION)
    # An installed package records the revisions its headers were installed from (WebFrontRevisions.cmake).
    get_property(recorded GLOBAL PROPERTY "WEBFRONT_SBOM_REVISION:${source}")
    if(recorded)
        set(${out} "${recorded}" PARENT_SCOPE)
        return()
    endif()
    if(EXISTS "${source}/.git")
        find_program(GIT_EXECUTABLE git)
        if(GIT_EXECUTABLE)
            execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${source}" rev-parse HEAD
                RESULT_VARIABLE failed OUTPUT_VARIABLE head OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
            if(NOT failed)
                set(revision "${head}")
                # Configure again after a checkout or a commit there: the reflog changes with both, HEAD with a switch.
                foreach(name HEAD logs/HEAD)
                    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${source}" rev-parse --git-path ${name}
                        OUTPUT_VARIABLE path OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
                    get_filename_component(path "${path}" ABSOLUTE BASE_DIR "${source}")
                    if(EXISTS "${path}" AND NOT CMAKE_SCRIPT_MODE_FILE)
                        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${path}")
                    endif()
                endforeach()
            endif()
        endif()
    endif()
    set(${out} "${revision}" PARENT_SCOPE)
endfunction()

# A license the caller's LICENSES names for `name`, else `declared` when it reads as an SPDX expression, else NOASSERTION.
function(_webfront_sbom_license out name declared overrides)
    list(FIND overrides "${name}" index)
    if(NOT index EQUAL -1)
        math(EXPR index "${index} + 1")
        list(GET overrides ${index} declared)
    endif()
    if(NOT declared MATCHES "^[A-Za-z0-9.+() -]+$" OR declared MATCHES "^(SEE |UNLICENSED$)")
        set(declared NOASSERTION)
    endif()
    set(${out} "${declared}" PARENT_SCOPE)
endfunction()

# The web engines of the enabled frontends: what the application loads at run time, or links statically (the WebView2 loader).
function(_webfront_sbom_enabled_engines out)
    if(COMMAND _webfront_load_frontends)
        _webfront_load_frontends()
    endif()
    set(engines "")
    foreach(engine WEBKITGTK:WebKitGTK WEBVIEW2:WebView2 WKWEBVIEW:WKWebView CEF:CEF)
        string(REPLACE ":" ";" engine "${engine}")
        list(GET engine 0 option)
        list(GET engine 1 name)
        if(WEBFRONT_EMBED_${option})
            list(APPEND engines ${name})
        endif()
    endforeach()
    # An iOS application loads the system's WebKit through webfront_link_uikit().
    get_property(_uikit GLOBAL PROPERTY WEBFRONT_UIKIT_LINKED)
    if(_uikit AND NOT "WKWebView" IN_LIST engines)
        list(APPEND engines WKWebView)
    endif()
    set(${out} "${engines}" PARENT_SCOPE)
endfunction()

function(_webfront_sbom_webkitgtk_version out)
    set(version NOASSERTION)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        execute_process(COMMAND "${PKG_CONFIG_EXECUTABLE}" --modversion webkitgtk-6.0 RESULT_VARIABLE failed
            OUTPUT_VARIABLE found OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        if(NOT failed)
            set(version "${found}")
        endif()
    endif()
    set(${out} "${version}" PARENT_SCOPE)
endfunction()

# Appends one package to `packages` and its relationship to `relations` of the caller; `license` is the declared one.
macro(_webfront_sbom_package name version location comment license)
    _webfront_sbom_license(_declared "${name}" "${license}" "${ARG_LICENSES}")
    _webfront_sbom_string(_declared "${_declared}")
    math(EXPR _count "${_count} + 1")
    _webfront_sbom_string(_name "${name}")
    _webfront_sbom_string(_version "${version}")
    _webfront_sbom_string(_location "${location}")
    _webfront_sbom_string(_comment "${comment}")
    string(APPEND _packages ",\n    {\"SPDXID\": \"SPDXRef-Package-${_count}\", \"name\": ${_name}, \"versionInfo\": ${_version},"
        " \"downloadLocation\": ${_location}, \"filesAnalyzed\": false, \"comment\": ${_comment},"
        " \"licenseConcluded\": \"NOASSERTION\", \"licenseDeclared\": ${_declared}, \"copyrightText\": \"NOASSERTION\"}")
    string(APPEND _relations ",\n    {\"spdxElementId\": \"SPDXRef-Application\", \"relationshipType\": \"DEPENDS_ON\","
        " \"relatedSpdxElement\": \"SPDXRef-Package-${_count}\"}")
endmacro()

function(webfront_write_sbom)
    cmake_parse_arguments(PARSE_ARGV 0 ARG "" "OUTPUT;NAME;VERSION;LOCK;LICENSE" "PACKAGE;SYSTEM;ENGINES;LICENSES")
    foreach(required OUTPUT NAME VERSION)
        if(NOT DEFINED ARG_${required} OR "${ARG_${required}}" STREQUAL "")
            message(FATAL_ERROR "webfront_write_sbom requires ${required}")
        endif()
    endforeach()
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "webfront_write_sbom: unknown arguments ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    list(LENGTH ARG_LICENSES length)
    math(EXPR remainder "${length} % 2")
    if(remainder)
        message(FATAL_ERROR "webfront_write_sbom: LICENSES takes a package name and an SPDX expression")
    endif()
    set(_count 0)
    set(_packages "")
    set(_relations "")

    _webfront_sbom_webfront_source(source)
    _webfront_sbom_revision(revision "${source}")
    set(webfront_revision "${revision}")
    _webfront_sbom_header_version(webfront_version "${source}")
    _webfront_sbom_package(WebFront "${revision}" "NOASSERTION" "C++ header-only library, https://github.com/BareNative/WebFront" "Apache-2.0 OR CECILL-B")
    _webfront_sbom_stdnet_source(source)
    _webfront_sbom_revision(revision "${source}")
    _webfront_sbom_package(stdnet "${revision}" "NOASSERTION" "C++ header-only dependency of WebFront, https://github.com/ambroise-leclerc/stdnet" "Apache-2.0 WITH LLVM-exception")
    _webfront_sbom_stdexec_source(source)
    if(source)
        _webfront_sbom_revision(revision "${source}")
        _webfront_sbom_package(stdexec "${revision}" "NOASSERTION" "C++ header-only dependency of stdnet, https://github.com/NVIDIA/stdexec" "Apache-2.0 WITH LLVM-exception")
    endif()

    if(ARG_LOCK)
        get_filename_component(lock_file "${ARG_LOCK}" ABSOLUTE)
        if(NOT CMAKE_SCRIPT_MODE_FILE)  # `wf install` changes the lock: configure again at the next build
            set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${lock_file}")
        endif()
        file(READ "${lock_file}" lock)
        string(JSON length LENGTH "${lock}" packages)
        if(length GREATER 0)
            math(EXPR last "${length} - 1")
            foreach(index RANGE ${last})
                string(JSON id MEMBER "${lock}" packages ${index})
                string(JSON name GET "${lock}" packages "${id}" name)
                string(JSON version GET "${lock}" packages "${id}" version)
                string(JSON integrity GET "${lock}" packages "${id}" integrity)
                string(JSON license ERROR_VARIABLE no_license GET "${lock}" packages "${id}" manifest license)
                if(no_license)
                    set(license NOASSERTION)
                endif()
                _webfront_sbom_package("${name}" "${version}" "NOASSERTION" "npm package of the wf lock, integrity ${integrity}" "${license}")
            endforeach()
        endif()
    endif()

    list(LENGTH ARG_PACKAGE length)
    math(EXPR remainder "${length} % 3")
    if(remainder)
        message(FATAL_ERROR "webfront_write_sbom: PACKAGE takes a name, a version and a download location")
    endif()
    while(ARG_PACKAGE)
        list(POP_FRONT ARG_PACKAGE name version location)
        _webfront_sbom_package("${name}" "${version}" "${location}" "declared by the application" NOASSERTION)
    endwhile()

    # Without a compiler (a script), there is no standard library to name.
    if(CMAKE_CXX_COMPILER_ID)
        _webfront_sbom_package("C++ standard library" "${CMAKE_CXX_COMPILER_VERSION}" "NOASSERTION"
            "system library of the ${CMAKE_CXX_COMPILER_ID} toolchain; the version is the compiler's" NOASSERTION)
    endif()
    if(DEFINED ARG_ENGINES)
        set(engines ${ARG_ENGINES})
        list(REMOVE_ITEM engines NONE)
    else()
        _webfront_sbom_enabled_engines(engines)
    endif()
    foreach(engine IN LISTS engines)
        if(engine STREQUAL "WebKitGTK")
            _webfront_sbom_webkitgtk_version(version)
            _webfront_sbom_package(WebKitGTK "${version}" "NOASSERTION"
                "web engine, a system library loaded at run time; version of the build machine" NOASSERTION)
        elseif(engine STREQUAL "WebView2")
            _webfront_sbom_package("Microsoft.Web.WebView2" "1.0.3537.50" "https://www.nuget.org/packages/Microsoft.Web.WebView2"
                "SDK whose loader is linked statically" NOASSERTION)
            _webfront_sbom_package("WebView2 Runtime" "NOASSERTION" "NOASSERTION"
                "web engine installed on the user's machine (Evergreen, updated by Microsoft)" NOASSERTION)
        elseif(engine STREQUAL "WKWebView")
            _webfront_sbom_package("WebKit.framework" "NOASSERTION" "NOASSERTION" "web engine of macOS" NOASSERTION)
        elseif(engine STREQUAL "AndroidWebView")
            _webfront_sbom_package("Android System WebView" "NOASSERTION" "NOASSERTION"
                "web engine of Android, updated on the device independently of the application (the version is the device's)" NOASSERTION)
            # What the application's Gradle build adds with the AAR (docs/DISTRIBUTION.md): the AAR carries WebFront's own sources, and
            # androidx.webkit is its declared dependency (platform/android/webfront/build.gradle.kts, which CheckSbom keeps in step). The
            # version shipped and the libraries it pulls in are resolved by the application's Gradle build, which the SBOM does not see.
            _webfront_sbom_package("org.webfront:webfront" "${webfront_version}" "NOASSERTION"
                "AAR of the Android host: its Java classes and the headers of WebFront, the same sources as the WebFront entry" "Apache-2.0 OR CECILL-B")
            _webfront_sbom_package("androidx.webkit:webkit" "NOASSERTION" "https://maven.google.com"
                "Gradle dependency of the AAR, which requests version 1.18.0; the version shipped is the one the application's Gradle build resolves, as are the libraries it pulls in" "Apache-2.0")
        elseif(engine STREQUAL "CEF")
            if(CEF_VERSION)
                set(version "${CEF_VERSION}")
            else()
                set(version NOASSERTION)
            endif()
            _webfront_sbom_package(CEF "${version}" "NOASSERTION" "web engine shipped with the application" NOASSERTION)
        else()
            message(FATAL_ERROR "webfront_write_sbom: unknown engine '${engine}'")
        endif()
    endforeach()

    # webfront_use_updater(), called before this function, links OpenSSL's libcrypto.
    get_property(openssl GLOBAL PROPERTY WEBFRONT_UPDATER_OPENSSL_VERSION)
    if(openssl)
        _webfront_sbom_package(OpenSSL "${openssl}" "NOASSERTION" "system library of the updater; version of the build machine" NOASSERTION)
    endif()

    list(LENGTH ARG_SYSTEM length)
    math(EXPR remainder "${length} % 2")
    if(remainder)
        message(FATAL_ERROR "webfront_write_sbom: SYSTEM takes a name and a version")
    endif()
    while(ARG_SYSTEM)
        list(POP_FRONT ARG_SYSTEM name version)
        _webfront_sbom_package("${name}" "${version}" "NOASSERTION" "system library declared by the application" NOASSERTION)
    endwhile()

    _webfront_sbom_string(application "${ARG_NAME}")
    _webfront_sbom_string(application_version "${ARG_VERSION}")
    _webfront_sbom_license(license "${ARG_NAME}" "${ARG_LICENSE}" "${ARG_LICENSES}")
    _webfront_sbom_string(license "${license}")
    string(TIMESTAMP created "%Y-%m-%dT%H:%M:%SZ" UTC)
    string(SHA256 digest "${ARG_NAME} ${ARG_VERSION} ${created} ${_packages}")
    file(WRITE "${ARG_OUTPUT}" "{
  \"spdxVersion\": \"SPDX-2.3\",
  \"dataLicense\": \"CC0-1.0\",
  \"SPDXID\": \"SPDXRef-DOCUMENT\",
  \"name\": ${application},
  \"documentNamespace\": \"urn:webfront:sbom:${digest}\",
  \"creationInfo\": {\"created\": \"${created}\", \"creators\": [\"Tool: webfront_write_sbom\"]},
  \"packages\": [
    {\"SPDXID\": \"SPDXRef-Application\", \"name\": ${application}, \"versionInfo\": ${application_version}, \"downloadLocation\": \"NOASSERTION\", \"filesAnalyzed\": false, \"licenseConcluded\": \"NOASSERTION\", \"licenseDeclared\": ${license}, \"copyrightText\": \"NOASSERTION\"}${_packages}
  ],
  \"relationships\": [
    {\"spdxElementId\": \"SPDXRef-DOCUMENT\", \"relationshipType\": \"DESCRIBES\", \"relatedSpdxElement\": \"SPDXRef-Application\"}${_relations}
  ]
}
")
endfunction()
