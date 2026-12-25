# The build step of webfront_embed_project(): runs wf on the project, then writes the header and the files it depends on.
# cmake -DDRIVER=<webfront-wf> -DENVIRONMENT=<archive> -DINTEGRITY=<sri> -DPROJECT=<dir> -DMANIFEST_DIR=<dir or empty>
#       -DLOCK=<lock of the project, or empty> -DPROVIDER=<name> -DGENERATED=<output of the manifest> -DWORK=<dir> -DHEADER=<file> -DDEPFILE=<file> -P <this file>
cmake_minimum_required(VERSION 3.31)
include("${CMAKE_CURRENT_LIST_DIR}/WebFrontEmbedProjectNames.cmake")

set(options --project "${PROJECT}" --environment "${ENVIRONMENT}" --integrity "${INTEGRITY}")
if(MANIFEST_DIR)
    list(APPEND options --manifest-dir "${MANIFEST_DIR}")
endif()
file(REMOVE_RECURSE "${WORK}/generated")
file(REMOVE "${WORK}/inputs.txt")
file(MAKE_DIRECTORY "${WORK}/generated")
list(APPEND options --inputs "${WORK}/inputs.txt" --output-dir "${WORK}/generated" --timeout 600 --)
if(LOCK)
    list(APPEND options restore --then)
endif()

# A window that shows while an application is built belongs to no one: a virtual display when there is one.
set(display "")
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
    find_program(XVFB_RUN xvfb-run NO_CACHE)
    if(XVFB_RUN)
        set(display "${XVFB_RUN}" -a)
    elseif("$ENV{DISPLAY}" STREQUAL "" AND "$ENV{WAYLAND_DISPLAY}" STREQUAL "")
        message(FATAL_ERROR "wf runs in a web view, which needs a display: install Xvfb (xvfb-run) to build ${PROVIDER} without one")
    endif()
endif()
execute_process(COMMAND ${display} "${DRIVER}" ${options} embed "${PROVIDER}"
    RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE output)
if(NOT status EQUAL 0)
    message(FATAL_ERROR "wf embed ${PROVIDER} failed in ${PROJECT} (${status}):\n${output}")
endif()
if(NOT EXISTS "${WORK}/generated/${GENERATED}")
    message(FATAL_ERROR "wf embed ${PROVIDER} wrote no ${GENERATED}:\n${output}")
endif()

# A header that did not change keeps its content and gets a new date: the build then knows the step is done.
get_filename_component(name "${HEADER}" DIRECTORY)
file(MAKE_DIRECTORY "${name}")
file(RENAME "${WORK}/generated/${GENERATED}" "${HEADER}")
file(TOUCH "${HEADER}")

# A dependency file as make reads it: spaces, '#' and '$' of a path are escaped.
function(escaped path out)
    string(REPLACE "$" "$$" path "${path}")
    string(REPLACE "#" "\\#" path "${path}")
    string(REPLACE " " "\\ " path "${path}")
    set(${out} "${path}" PARENT_SCOPE)
endfunction()
escaped("${HEADER}" rule)
string(APPEND rule ":")
set(watched "")
file(STRINGS "${WORK}/inputs.txt" inputs ENCODING UTF-8)
foreach(input IN LISTS inputs)
    escaped("${PROJECT}/${input}" dependency)
    string(APPEND rule " \\\n  ${dependency}")
    # The manifest and the lock are found by their name, and nothing beside them takes their place.
    if(NOT input MATCHES "(^|/)webfront(\\.project|-packages\\.lock)\\.json$")
        get_filename_component(directory "${PROJECT}/${input}" DIRECTORY)
        list(APPEND watched "${directory}")
    endif()
endforeach()
list(REMOVE_DUPLICATES watched)
file(WRITE "${DEPFILE}" "${rule}\n")

# What the next builds compare: a file that comes or goes beside a module.
list(JOIN watched "\n" watched)
file(WRITE "${WORK}/directories.txt" "${watched}\n")
webfront_embed_project_names("${WORK}/directories.txt" names)
file(WRITE "${WORK}/names.txt" "${names}")
