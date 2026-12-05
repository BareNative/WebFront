# webfront_write_sbom(): the software bill of materials of an application, in SPDX 2.3 JSON (docs/DISTRIBUTION.md).
#
#   webfront_write_sbom(OUTPUT <file> NAME <application> VERSION <version>
#                       [LOCK <webfront-packages.lock.json>]
#                       [PACKAGE <name> <version> <download location>]...)
#
# It lists WebFront's C++ dependencies (stdnet, stdexec), the packages of a wf lock (every one the lock holds, whether or
# not its code ended up in the bundle) and the packages the application adds. The engine of an embedded frontend and the
# system libraries are not listed: add those you ship with PACKAGE. SOURCE_DATE_EPOCH fixes the creation date.
include_guard(GLOBAL)

set(_webfront_stdnet_commit "8005774eabcba7e73188c02d2eeca2ff43c4ee3a" CACHE INTERNAL "The stdnet commit WebFront pins")

function(_webfront_sbom_string out value)
    string(REPLACE "\\" "\\\\" value "${value}")
    string(REPLACE "\"" "\\\"" value "${value}")
    set(${out} "\"${value}\"" PARENT_SCOPE)
endfunction()

# Appends one package to `packages` and its relationship to `relations` of the caller.
macro(_webfront_sbom_package name version location comment)
    math(EXPR _count "${_count} + 1")
    _webfront_sbom_string(_name "${name}")
    _webfront_sbom_string(_version "${version}")
    _webfront_sbom_string(_location "${location}")
    _webfront_sbom_string(_comment "${comment}")
    string(APPEND _packages ",\n    {\"SPDXID\": \"SPDXRef-Package-${_count}\", \"name\": ${_name}, \"versionInfo\": ${_version},"
        " \"downloadLocation\": ${_location}, \"filesAnalyzed\": false, \"comment\": ${_comment}}")
    string(APPEND _relations ",\n    {\"spdxElementId\": \"SPDXRef-Application\", \"relationshipType\": \"DEPENDS_ON\","
        " \"relatedSpdxElement\": \"SPDXRef-Package-${_count}\"}")
endmacro()

function(webfront_write_sbom)
    cmake_parse_arguments(PARSE_ARGV 0 ARG "" "OUTPUT;NAME;VERSION;LOCK" "PACKAGE")
    foreach(required OUTPUT NAME VERSION)
        if(NOT ARG_${required})
            message(FATAL_ERROR "webfront_write_sbom requires ${required}")
        endif()
    endforeach()
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "webfront_write_sbom: unknown arguments ${ARG_UNPARSED_ARGUMENTS}")
    endif()
    set(_count 0)
    set(_packages "")
    set(_relations "")

    _webfront_sbom_package(stdnet "${_webfront_stdnet_commit}"
        "git+https://github.com/ambroise-leclerc/stdnet.git@${_webfront_stdnet_commit}" "C++ header-only dependency of WebFront")
    if(STDNET_STDEXEC_TAG)
        _webfront_sbom_package(stdexec "${STDNET_STDEXEC_TAG}"
            "git+https://github.com/NVIDIA/stdexec.git@${STDNET_STDEXEC_TAG}" "C++ header-only dependency of stdnet")
    endif()

    if(ARG_LOCK)
        file(READ "${ARG_LOCK}" lock)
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
    string(SHA256 digest "${ARG_NAME} ${ARG_VERSION} ${_packages}")
    file(WRITE "${ARG_OUTPUT}" "{
  \"spdxVersion\": \"SPDX-2.3\",
  \"dataLicense\": \"CC0-1.0\",
  \"SPDXID\": \"SPDXRef-DOCUMENT\",
  \"name\": ${application},
  \"documentNamespace\": \"urn:webfront:sbom:${digest}\",
  \"creationInfo\": {\"created\": \"${created}\", \"creators\": [\"Tool: webfront_write_sbom\"]},
  \"packages\": [
    {\"SPDXID\": \"SPDXRef-Application\", \"name\": ${application}, \"versionInfo\": ${application_version}, \"downloadLocation\": \"NOASSERTION\", \"filesAnalyzed\": false}${_packages}
  ],
  \"relationships\": [
    {\"spdxElementId\": \"SPDXRef-DOCUMENT\", \"relationshipType\": \"DESCRIBES\", \"relatedSpdxElement\": \"SPDXRef-Application\"}${_relations}
  ]
}
")
endfunction()
