# webfront_mcp_view refuses at build time what a view cannot hold (ADR-030 section 5).
cmake_minimum_required(VERSION 3.31)
set(work "${BINARY}/mcp-view-refusals")
file(REMOVE_RECURSE "${work}")
file(MAKE_DIRECTORY "${work}/ui")

function(refused page expected)
    file(WRITE "${work}/ui/page.html" "${page}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -DNAME=view "-DENTRY=${work}/ui/page.html" "-DOUTPUT=${work}/view.cpp" -DMAX_BYTES=32768
        -DCONNECT= -DRESOURCE=https://cdn.example.com -DIDENTIFIER=view "-DADAPTER=${ROOT}/js/mcp/WebFrontView.js" -P "${ROOT}/cmake/WebFrontMcpViewBundle.cmake"
        RESULT_VARIABLE result ERROR_VARIABLE error)
    string(REGEX REPLACE "[ \r\n]+" " " error "${error}")
    if(result EQUAL 0 OR NOT error MATCHES "${expected}")
        message(FATAL_ERROR "The page '${page}' should be refused with '${expected}', got ${result}: ${error}")
    endif()
endfunction()

file(WRITE "${work}/outside.js" "x();")
file(WRITE "${work}/ui/module.js" "import {a} from './a.js';")
file(WRITE "${work}/ui/sheet.css" "@import 'other.css';")
string(REPEAT "y" 40000 large)
string(REPEAT "\n" 6000 lines)
refused("<script src=\"https://elsewhere.example.org/a.js\"></script>" "is external")
refused("<img src=\"http://127.0.0.1/a.png\">" "is external")
refused("<script src=\"../outside.js\"></script>" "is not a file under")
refused("<script src=\"missing.js\"></script>" "is not a file under")
refused("<script type=\"module\" src=\"module.js\"></script>" "bundle it first")
refused("<link rel=\"stylesheet\" href=\"sheet.css\">" "@import")
refused("<iframe src=\"page.html\"></iframe>" "cannot be put in a view")
refused("<img src=sheet.css>" "quote the value")
file(WRITE "${work}/ui/plain.js" "x();")
refused("<script defer src=\"plain.js\"></script>" "defer and async")
refused("<script async src=\"plain.js\"></script>" "defer and async")
file(WRITE "${work}/ui/plain.css" "p { color: red; }")
refused("<link rel=\"stylesheet\" href=\"plain.css\" media=\"print\">" "loses media")
file(WRITE "${work}/ui/marked.js" "const text = '<script data-webfront-view';")
refused("<script src=\"marked.js\"></script><script src=\"/WebFront.js\"></script>" "the mark of the bridge")
refused("<script src=\"marked.js\"></script>" "the mark of the bridge")  # a mark without the bridge of the page is a stranger's
refused("<p>${large}</p>" "over the limit")
string(ASCII 27 escape)
string(REPEAT "${escape}" 6000 escapes)
refused("<p>${escapes}</p>" "over the limit")  # as is any control character
refused("" "is empty")
refused("<p>${lines}</p>" "over the limit")  # a line break takes six bytes once escaped
refused("<p data-webfront-view>x</p><img src=sheet.css>" "mark of the bridge")

# The rule on its own, in a script: no project to configure for each domain.
file(WRITE "${work}/domain.cmake" "cmake_minimum_required(VERSION 3.31)
include(\"${ROOT}/cmake/WebFrontMcpView.cmake\")
foreach(domain IN LISTS DOMAINS)
    _webfront_mcp_view_domain(\"\${domain}\")
endforeach()
")
foreach(domain IN ITEMS http://example.com https://localhost https://app.localhost:8080 https://127.0.0.1 "https://[::1]"
        https://2130706433 https://0x7f000001 https://127.1 https://0.0.0.0 https://example.com/path
        https://10.0.0.5 https://192.168.1.1 https://169.254.169.254 https://172.16.0.1 https://100.64.0.1 https://999.1.1.1 https://224.0.0.1
        https://1.2.3.4.5 https://example.com:99999 https://example.com:0)
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DDOMAINS=${domain}" -P "${work}/domain.cmake" RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE error)
    string(REGEX REPLACE "[ \r\n]+" " " error "${error}")
    string(FIND "${error}" "${domain}" named)
    if(result EQUAL 0 OR named EQUAL -1)
        message(FATAL_ERROR "The domain ${domain} should be refused by its name, got ${result}: ${error}")
    endif()
endforeach()
execute_process(COMMAND "${CMAKE_COMMAND}" "-DDOMAINS=https://example.com;wss://*.example.com:443;https://93.184.216.34" -P "${work}/domain.cmake"
    RESULT_VARIABLE result OUTPUT_QUIET ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "Public domains are refused: ${error}")
endif()

# A subdomain origin keeps the references to its subdomains, and only to them.
function(with_origin page origin ok)
    file(WRITE "${work}/ui/page.html" "${page}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -DNAME=view "-DENTRY=${work}/ui/page.html" "-DOUTPUT=${work}/ok/view.cpp" -DMAX_BYTES=32768
        -DCONNECT= "-DRESOURCE=${origin}" -DIDENTIFIER=view "-DADAPTER=${ROOT}/js/mcp/WebFrontView.js" -P "${ROOT}/cmake/WebFrontMcpViewBundle.cmake"
        RESULT_VARIABLE status ERROR_VARIABLE error)
    if(ok AND NOT status EQUAL 0)
        message(FATAL_ERROR "The page '${page}' should keep its reference under ${origin}: ${error}")
    elseif(NOT ok AND status EQUAL 0)
        message(FATAL_ERROR "The page '${page}' should be refused under ${origin}")
    endif()
endfunction()
with_origin("<img src=\"https://a.cdn.example.com/x.png\">" "https://*.cdn.example.com" ON)
with_origin("<img src=\"https://a.b.cdn.example.com/x.png\">" "https://*.cdn.example.com" ON)
with_origin("<img src=\"https://cdn.example.com/x.png\">" "https://*.cdn.example.com" OFF)
with_origin("<img src=\"https://cdnXexample.com/x.png\">" "https://*.cdn.example.com" OFF)
with_origin("<img src=\"https://evil.example.org/x.png\">" "https://*.cdn.example.com" OFF)

# The bridge goes where the page loads the window's bridge, once, and nowhere else.
function(bundled page result)
    file(WRITE "${work}/ui/page.html" "${page}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -DNAME=view "-DENTRY=${work}/ui/page.html" "-DOUTPUT=${work}/ok/view.cpp" -DMAX_BYTES=32768
        -DCONNECT= -DRESOURCE= -DIDENTIFIER=view "-DADAPTER=${ROOT}/js/mcp/WebFrontView.js" -P "${ROOT}/cmake/WebFrontMcpViewBundle.cmake"
        RESULT_VARIABLE status ERROR_VARIABLE error)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "The page '${page}' should be bundled: ${error}")
    endif()
    file(READ "${work}/ok/view.html" document)
    set(${result} "${document}" PARENT_SCOPE)
endfunction()
bundled("<p>no bridge</p><script>own();</script>" own)
if(own MATCHES "data-webfront-view")
    message(FATAL_ERROR "A page that does not load /WebFront.js has no bridge")
endif()
bundled("<script src=\"/WebFront.js\"></script><p>x</p><script src='/WebFront.js'></script>" twice)
string(REGEX MATCHALL "data-webfront-view" marks "${twice}")
list(LENGTH marks count)
if(NOT count EQUAL 1)
    message(FATAL_ERROR "The bridge is put once, not ${count} times")
endif()
string(FIND "${twice}" "</script></script>" broken)
if(NOT broken EQUAL -1)
    message(FATAL_ERROR "The bridge closes its own script element")
endif()
