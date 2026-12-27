# The bundles that are checked in (the bootstrap loader, the packages of the environment) are built from the readable sources
# of js/developer/environment and the files listed in js/developer/tools/bundle-inputs.json. bundles.json records the SHA-256 of
# each of those files and of the bundles themselves: a source changed without rebuilding the bundles is detected here, with no
# browser. wf rebuilds the bundles and the checksums (`wf run build build-distribution --refresh-bootstrap`), and the
# SelfBuildRefresh cases prove that the checked-in ones are what wf produces.
#   cmake -DROOT=<checkout> -P test/cmake/CheckBundleInputs.cmake
cmake_minimum_required(VERSION 3.31)

if(NOT ROOT)
    message(FATAL_ERROR "ROOT is required")
endif()
set(manifest_path "${ROOT}/js/developer/environment/bundles.json")
set(list_path "${ROOT}/js/developer/tools/bundle-inputs.json")
file(READ "${manifest_path}" manifest)
file(READ "${list_path}" listed)

# Every input of the build has a checksum, and only those: the two files agree.
string(JSON count LENGTH "${listed}")
math(EXPR last "${count} - 1")
set(inputs "")
foreach(index RANGE 0 ${last})
    string(JSON path GET "${listed}" ${index})
    list(APPEND inputs "${path}")
endforeach()
string(JSON recorded_count LENGTH "${manifest}")
if(NOT recorded_count EQUAL count)
    message(FATAL_ERROR "bundles.json records ${recorded_count} checksums for ${count} inputs: "
        "run wf run build build-distribution --refresh-bootstrap")
endif()

set(changed "")
set(crlf "")
foreach(path IN LISTS inputs)
    string(JSON expected ERROR_VARIABLE missing GET "${manifest}" "${path}")
    if(missing)
        list(APPEND changed "${path} (no checksum)")
        continue()
    endif()
    if(NOT EXISTS "${ROOT}/${path}")
        list(APPEND changed "${path} (missing)")
        continue()
    endif()
    file(SHA256 "${ROOT}/${path}" actual)
    if(NOT actual STREQUAL expected)
        # The same text with CRLF line endings is not a change: Git keeps them in a checkout made before .gitattributes gave the
        # file its line ending, and reports nothing.
        file(READ "${ROOT}/${path}" content)
        string(REPLACE "\r\n" "\n" content "${content}")
        string(SHA256 normalized "${content}")
        if(normalized STREQUAL expected)
            list(APPEND crlf "${path}")
        else()
            list(APPEND changed "${path}")
        endif()
    endif()
endforeach()
set(problems "")
if(changed)
    list(JOIN changed "\n  " text)
    string(APPEND problems "The inputs of the bundles changed without rebuilding them:\n  ${text}\n"
        "Run wf run build build-distribution --refresh-bootstrap\n")
endif()
if(crlf)
    list(JOIN crlf "\n  " text)
    list(JOIN crlf " " paths)
    string(APPEND problems "These inputs of the bundles only differ by their CRLF line endings, do not rebuild the bundles:\n  ${text}\n"
        "Commit your changes to these files, if any, delete the files, then run\n  git checkout -- ${paths}\n")
endif()
if(problems)
    message(FATAL_ERROR "${problems}")
endif()

# A checkout on Windows must have the same bytes: .gitattributes gives each input its line ending. Without Git there is nothing to ask.
find_program(git git)
if(git AND EXISTS "${ROOT}/.git")
    execute_process(COMMAND "${git}" -C "${ROOT}" check-attr eol -- ${inputs} OUTPUT_VARIABLE attributes COMMAND_ERROR_IS_FATAL ANY)
    string(REGEX MATCHALL "[^\n]+: eol: (unspecified|unset|crlf)" unfixed "${attributes}")
    if(unfixed)
        list(JOIN unfixed "\n  " text)
        message(FATAL_ERROR "These inputs of the bundles need `text eol=lf` in .gitattributes, or their checksum changes on Windows:\n  ${text}")
    endif()
endif()
message(STATUS "${count} bundle inputs match bundles.json")
