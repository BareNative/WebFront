# The Vulkan headers of graphics::VulkanPresenter and of the engines of the native rendering example, and nothing else of Vulkan: the
# loader and every function are found at run time, so no library is linked. The headers are those of WEBFRONT_VULKAN_INCLUDE_DIR,
# else of the installed SDK or development package, with or without a loader, else, in a build of WebFront's sources (where CPM is
# there), of the pinned Khronos repository.
#   webfront_vulkan_headers(<variable>)   sets <variable> to the include directory, empty when none could be found
# A download that fails is not an error here: the caller decides what a missing header means.
include_guard(GLOBAL)

# webfront_download_vulkan_headers(<variable> URL <url> SHA256 <hex> DIRECTORY <dir>): the include directory of the archive, unpacked
# once in <dir>, or empty with the reason in the log.
function(webfront_download_vulkan_headers variable)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "URL;SHA256;DIRECTORY" "")
    set(${variable} "" PARENT_SCOPE)
    set(root "${ARG_DIRECTORY}/${ARG_SHA256}")
    if(NOT EXISTS "${root}/include/vulkan/vulkan.h")
        string(RANDOM LENGTH 12 suffix)  # two configurations may share the directory
        set(work "${ARG_DIRECTORY}/partial-${suffix}")
        foreach(attempt RANGE 1 3)
            file(DOWNLOAD "${ARG_URL}" "${work}/headers.tar.gz" STATUS result TLS_VERIFY ON INACTIVITY_TIMEOUT 30 TIMEOUT 120)
            list(GET result 0 failed)
            if(NOT failed)
                break()
            endif()
        endforeach()
        set(actual "")
        if(NOT failed)
            file(SHA256 "${work}/headers.tar.gz" actual)
        endif()
        if(failed OR NOT actual STREQUAL ARG_SHA256)
            file(REMOVE_RECURSE "${work}")
            if(failed)
                list(GET result 1 reason)
            else()
                set(reason "its digest is ${actual}")
            endif()
            message(STATUS "The Vulkan headers were not downloaded from ${ARG_URL}: ${reason}")
            return()
        endif()
        file(ARCHIVE_EXTRACT INPUT "${work}/headers.tar.gz" DESTINATION "${work}/unpacked")
        file(GLOB unpacked LIST_DIRECTORIES TRUE "${work}/unpacked/*")
        file(RENAME "${unpacked}" "${root}" RESULT moved)  # fails when another configuration was first, with the same content
        file(REMOVE_RECURSE "${work}")
    endif()
    if(EXISTS "${root}/include/vulkan/vulkan.h")
        set(${variable} "${root}/include" PARENT_SCOPE)
    endif()
endfunction()

function(webfront_vulkan_headers variable)
    set(${variable} "" PARENT_SCOPE)
    if(WEBFRONT_VULKAN_INCLUDE_DIR)
        if(NOT EXISTS "${WEBFRONT_VULKAN_INCLUDE_DIR}/vulkan/vulkan.h")
            message(FATAL_ERROR "WEBFRONT_VULKAN_INCLUDE_DIR: no vulkan/vulkan.h in '${WEBFRONT_VULKAN_INCLUDE_DIR}'")
        endif()
        set(${variable} "${WEBFRONT_VULKAN_INCLUDE_DIR}" PARENT_SCOPE)
        return()
    endif()
    find_package(Vulkan QUIET)  # not found without a loader: its headers serve all the same
    if(Vulkan_INCLUDE_DIR AND EXISTS "${Vulkan_INCLUDE_DIR}/vulkan/vulkan.h")
        set(${variable} "${Vulkan_INCLUDE_DIR}" PARENT_SCOPE)
    elseif(COMMAND CPMAddPackage)
        set(directory "${CMAKE_BINARY_DIR}/_deps/webfront-vulkan-headers")
        if(CPM_SOURCE_CACHE)
            set(directory "${CPM_SOURCE_CACHE}/webfront-vulkan-headers")
        endif()
        webfront_download_vulkan_headers(headers DIRECTORY "${directory}"
            URL https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v1.4.309.tar.gz
            SHA256 437925ada160d86ed763d29dcb9318c1bb0d024d7deaf77bc7c170b8eb6b6f10)
        set(${variable} "${headers}" PARENT_SCOPE)
    endif()
endfunction()
