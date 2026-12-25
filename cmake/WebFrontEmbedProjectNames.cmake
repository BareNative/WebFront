# Run by each build before the step of webfront_embed_project(): compiles the interface again when a file came or went beside one of its
# modules, since it may take the place of the one an import found (widget.ts before widget.js). The names are read here: the date of a
# directory would tell the same, but NTFS gives ninja an old one half the time, and Visual Studio and Xcode follow files only.
# cmake -DWORK=<dir> -P <this file>
#   directories.txt, names.txt: written by WebFrontEmbedProjectRun.cmake after each compilation; names.stamp: what the step depends on
cmake_minimum_required(VERSION 3.31)

# The names in the directories of `list_file`, one directory a line.
function(webfront_embed_project_names list_file out)
    set(names "")
    if(EXISTS "${list_file}")
        file(STRINGS "${list_file}" directories ENCODING UTF-8)
        foreach(directory IN LISTS directories)
            string(REGEX REPLACE "([][*?])" "[\\1]" pattern "${directory}")  # the brackets of a path are not those of a pattern
            file(GLOB found LIST_DIRECTORIES true RELATIVE "${directory}" "${pattern}/*")
            string(APPEND names "${directory}: ${found}\n")
        endforeach()
    endif()
    set(${out} "${names}" PARENT_SCOPE)
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    webfront_embed_project_names("${WORK}/directories.txt" now)
    set(before "")
    if(EXISTS "${WORK}/names.txt")
        file(READ "${WORK}/names.txt" before)
    endif()
    if(NOT EXISTS "${WORK}/names.stamp" OR NOT now STREQUAL before)
        file(MAKE_DIRECTORY "${WORK}")
        file(TOUCH "${WORK}/names.stamp")
    endif()
endif()
