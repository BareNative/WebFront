# Public helper that builds a view of MCP Apps (ADR-030 section 5): one self-contained HTML document, registered in the
# application for webfront::mcp::serve, in pure CMake.
include_guard(GLOBAL)

# webfront_mcp_view(<target> NAME <view> ENTRY <page.html> [CONNECT_DOMAINS <origin>...] [RESOURCE_DOMAINS <origin>...]
#                   [MAX_BYTES <n>])
#
#   add_executable(app main.cpp)
#   target_link_libraries(app PRIVATE WebFront::WebFront)
#   webfront_mcp_view(app NAME measure ENTRY ui/views/measure.html)
#
# At build time the scripts, style sheets, images and fonts that ENTRY and its style sheets name by a relative path are put
# in the document; a reference to anything else fails the build, except the origins of RESOURCE_DOMAINS. CONNECT_DOMAINS
# and RESOURCE_DOMAINS are public https:// or wss:// origins: this machine is refused. The document, once written as a
# JSON string, may take MAX_BYTES (2 MiB by default, as webfront::mcp::Options::resourceLimit).
#
# The view registers itself before main(): add it to an executable (or an object library), not to a static library, whose
# unreferenced units the linker drops. The tags are recognized in lower case, with quoted attribute values.
function(webfront_mcp_view target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "NAME;ENTRY;MAX_BYTES" "CONNECT_DOMAINS;RESOURCE_DOMAINS")
    if(ARG_UNPARSED_ARGUMENTS OR ARG_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "webfront_mcp_view: invalid arguments (unknown: ${ARG_UNPARSED_ARGUMENTS}; keywords without a value: ${ARG_KEYWORDS_MISSING_VALUES})")
    endif()
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "webfront_mcp_view: ${target} is not a target")
    endif()
    if(NOT ARG_NAME MATCHES "^[A-Za-z0-9_-]+$")
        message(FATAL_ERROR "webfront_mcp_view: NAME is letters, digits, '_' or '-' (got '${ARG_NAME}')")
    endif()
    if(NOT ARG_ENTRY)
        message(FATAL_ERROR "webfront_mcp_view: ENTRY names the page of the view")
    endif()
    if(NOT DEFINED ARG_MAX_BYTES)
        set(ARG_MAX_BYTES 2097152)
    endif()
    cmake_path(ABSOLUTE_PATH ARG_ENTRY BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
    if(NOT EXISTS "${ARG_ENTRY}")
        message(FATAL_ERROR "webfront_mcp_view: ${ARG_ENTRY} does not exist")
    endif()
    foreach(domain IN LISTS ARG_CONNECT_DOMAINS ARG_RESOURCE_DOMAINS)
        _webfront_mcp_view_domain("${domain}")
    endforeach()
    cmake_path(GET ARG_ENTRY PARENT_PATH directory)
    # Every file beside the page may be named by it: any change rebuilds the view.
    string(REGEX REPLACE "([][*?])" "[\\1]" pattern "${directory}")
    file(GLOB_RECURSE sources LIST_DIRECTORIES false CONFIGURE_DEPENDS "${pattern}/*")
    string(MAKE_C_IDENTIFIER "${target}_${ARG_NAME}" identifier)
    set(output "${CMAKE_CURRENT_BINARY_DIR}/webfront_mcp_views/${identifier}.cpp")
    set(script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WebFrontMcpViewBundle.cmake")
    # Beside this module in an installed package, in js/ in the repository.
    set(adapter "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WebFrontView.js")
    if(NOT EXISTS "${adapter}")
        cmake_path(SET adapter NORMALIZE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../js/mcp/WebFrontView.js")
    endif()
    string(REPLACE ";" "|" connect "${ARG_CONNECT_DOMAINS}")
    string(REPLACE ";" "|" resource "${ARG_RESOURCE_DOMAINS}")
    add_custom_command(OUTPUT "${output}"
        COMMAND "${CMAKE_COMMAND}" "-DNAME=${ARG_NAME}" "-DENTRY=${ARG_ENTRY}" "-DOUTPUT=${output}" "-DMAX_BYTES=${ARG_MAX_BYTES}"
            "-DCONNECT=${connect}" "-DRESOURCE=${resource}" "-DIDENTIFIER=${identifier}" "-DADAPTER=${adapter}" -P "${script}"
        DEPENDS ${sources} "${ARG_ENTRY}" "${script}" "${adapter}"
        COMMENT "Building the MCP view ${ARG_NAME}"
        VERBATIM)
    target_sources("${target}" PRIVATE "${output}")
endfunction()

# A public https:// or wss:// origin; never this machine nor an address of its network. webfront::mcp::registerView applies the same rule.
function(_webfront_mcp_view_domain domain)
    set(refused "webfront_mcp_view: '${domain}' is not a public https:// or wss:// origin")
    if(NOT domain MATCHES "^(https|wss)://([*][.])?([A-Za-z0-9-]+([.][A-Za-z0-9-]+)*)(:[0-9]+)?$")
        message(FATAL_ERROR "${refused}")
    endif()
    string(TOLOWER "${CMAKE_MATCH_3}" host)
    if(CMAKE_MATCH_5)
        string(SUBSTRING "${CMAKE_MATCH_5}" 1 -1 port)
        if(port LESS 1 OR port GREATER 65535)
            message(FATAL_ERROR "${refused}: ${port} is not a port")
        endif()
    endif()
    if(host MATCHES "(^|[.])localhost$")
        message(FATAL_ERROR "${refused}: it is this machine")
    endif()
    if(NOT host MATCHES "(^|[.])[a-z][a-z0-9-]*$")
        if(NOT host MATCHES "^([0-9]|[1-9][0-9]?[0-9]?)[.]([0-9]|[1-9][0-9]?[0-9]?)[.]([0-9]|[1-9][0-9]?[0-9]?)[.]([0-9]|[1-9][0-9]?[0-9]?)$")
            message(FATAL_ERROR "${refused}: an address is spelled as four decimal numbers")
        endif()
        set(a "${CMAKE_MATCH_1}")
        set(b "${CMAKE_MATCH_2}")
        foreach(octet IN ITEMS ${CMAKE_MATCH_1} ${CMAKE_MATCH_2} ${CMAKE_MATCH_3} ${CMAKE_MATCH_4})
            if(octet GREATER 255)
                message(FATAL_ERROR "${refused}: ${octet} is not a number of an address")
            endif()
        endforeach()
        if(a EQUAL 0 OR a EQUAL 10 OR a EQUAL 127 OR a GREATER_EQUAL 224
           OR (a EQUAL 100 AND b GREATER_EQUAL 64 AND b LESS_EQUAL 127) OR (a EQUAL 169 AND b EQUAL 254)
           OR (a EQUAL 172 AND b GREATER_EQUAL 16 AND b LESS_EQUAL 31) OR (a EQUAL 192 AND b EQUAL 168))
            message(FATAL_ERROR "${refused}: it is this machine or a private, link-local, shared or reserved address")
        endif()
    endif()
endfunction()
