# The paths that are Windows code for the MSVC analysis (msvc-analysis.cmake, msvc-analysis-units.cmake; #1273), matched
# against a path in lower case. A path that enters no compilation is never one, whatever its name.
set(WEBFRONT_ANALYSIS_DOCUMENTS "(^|/)docs/|\\.md$")
set(WEBFRONT_ANALYSIS_WINDOWS
    "(^|/)(include/webfront/components/pty/|include/webfront/frontend/webview2|cmake/webview2|cmake/compilerwarnings|\\.github/workflows/buildandtest\\.yml|\\.github/scripts/msvc-analysis)|windows|win32")

# Whether this path, relative to the repository, is Windows code.
function(webfront_is_windows_code path result)
    string(TOLOWER "${path}" lower)
    if(NOT lower MATCHES "${WEBFRONT_ANALYSIS_DOCUMENTS}" AND lower MATCHES "${WEBFRONT_ANALYSIS_WINDOWS}")
        set(${result} TRUE PARENT_SCOPE)
    else()
        set(${result} FALSE PARENT_SCOPE)
    endif()
endfunction()
