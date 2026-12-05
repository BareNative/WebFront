# webfront_write_sbom(): the software bill of materials of an application, in SPDX 2.3 JSON (docs/DISTRIBUTION.md).
#
#   webfront_write_sbom(OUTPUT <file> NAME <application> VERSION <version>
#                       [LOCK <webfront-packages.lock.json>]
#                       [PACKAGE <name> <version> <download location>]...)
#
# It lists WebFront, its C++ dependencies (stdnet, stdexec), the packages of a wf lock (every one the lock holds, whether or
# not its code ended up in the bundle) and the packages the application adds. The engine of an embedded frontend and the
# system libraries are not listed: add those you ship with PACKAGE. SOURCE_DATE_EPOCH fixes the creation date.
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
function(_webfront_sbom_stdnet_source out)
    set(${out} "${stdnet_SOURCE_DIR}" PARENT_SCOPE)
endfunction()
function(_webfront_sbom_stdexec_source out)
    set(source "")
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

# Appends one package to `packages` and its relationship to `relations` of the caller.
macro(_webfront_sbom_package name version location comment)
    math(EXPR _count "${_count} + 1")
    _webfront_sbom_string(_name "${name}")
    _webfront_sbom_string(_version "${version}")
    _webfront_sbom_string(_location "${location}")
    _webfront_sbom_string(_comment "${comment}")
    string(APPEND _packages ",\n    {\"SPDXID\": \"SPDXRef-Package-${_count}\", \"name\": ${_name}, \"versionInfo\": ${_version},"
        " \"downloadLocation\": ${_location}, \"filesAnalyzed\": false, \"comment\": ${_comment},"
        " \"licenseConcluded\": \"NOASSERTION\", \"licenseDeclared\": \"NOASSERTION\", \"copyrightText\": \"NOASSERTION\"}")
    string(APPEND _relations ",\n    {\"spdxElementId\": \"SPDXRef-Application\", \"relationshipType\": \"DEPENDS_ON\","
        " \"relatedSpdxElement\": \"SPDXRef-Package-${_count}\"}")
endmacro()

function(webfront_write_sbom)
    cmake_parse_arguments(PARSE_ARGV 0 ARG "" "OUTPUT;NAME;VERSION;LOCK" "PACKAGE")
    foreach(required OUTPUT NAME VERSION)
        if(NOT DEFINED ARG_${required} OR "${ARG_${required}}" STREQUAL "")
            message(FATAL_ERROR "webfront_write_sbom requires ${required}")
        endif()
    endforeach()
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "webfront_write_sbom: unknown arguments ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    set(_count 0)
    set(_packages "")
    set(_relations "")

    _webfront_sbom_webfront_source(source)
    _webfront_sbom_revision(revision "${source}")
    _webfront_sbom_package(WebFront "${revision}" "NOASSERTION" "C++ header-only library, https://github.com/BareNative/WebFront")
    _webfront_sbom_stdnet_source(source)
    _webfront_sbom_revision(revision "${source}")
    _webfront_sbom_package(stdnet "${revision}" "NOASSERTION" "C++ header-only dependency of WebFront, https://github.com/ambroise-leclerc/stdnet")
    _webfront_sbom_stdexec_source(source)
    if(source)
        _webfront_sbom_revision(revision "${source}")
        _webfront_sbom_package(stdexec "${revision}" "NOASSERTION" "C++ header-only dependency of stdnet, https://github.com/NVIDIA/stdexec")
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
                _webfront_sbom_package("${name}" "${version}" "NOASSERTION" "npm package of the wf lock, integrity ${integrity}")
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
        _webfront_sbom_package("${name}" "${version}" "${location}" "declared by the application")
    endwhile()

    _webfront_sbom_string(application "${ARG_NAME}")
    _webfront_sbom_string(application_version "${ARG_VERSION}")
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
    {\"SPDXID\": \"SPDXRef-Application\", \"name\": ${application}, \"versionInfo\": ${application_version}, \"downloadLocation\": \"NOASSERTION\", \"filesAnalyzed\": false, \"licenseConcluded\": \"NOASSERTION\", \"licenseDeclared\": \"NOASSERTION\", \"copyrightText\": \"NOASSERTION\"}${_packages}
  ],
  \"relationships\": [
    {\"spdxElementId\": \"SPDXRef-DOCUMENT\", \"relationshipType\": \"DESCRIBES\", \"relatedSpdxElement\": \"SPDXRef-Application\"}${_relations}
  ]
}
")
endfunction()
