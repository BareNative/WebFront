# The Vulkan headers of graphics::VulkanPresenter and of the engines of the native rendering example, and nothing else of Vulkan: the
# loader and every function are found at run time, so no library is linked. The headers are those of WEBFRONT_VULKAN_INCLUDE_DIR,
# else of the installed SDK or loader when CMake finds them, else, where CPM is there, of the pinned Khronos repository.
#   webfront_vulkan_headers(<variable>)   sets <variable> to the include directory, empty when none could be found
include_guard(GLOBAL)

function(webfront_vulkan_headers variable)
    if(WEBFRONT_VULKAN_INCLUDE_DIR)
        if(NOT EXISTS "${WEBFRONT_VULKAN_INCLUDE_DIR}/vulkan/vulkan.h")
            message(FATAL_ERROR "WEBFRONT_VULKAN_INCLUDE_DIR: no vulkan/vulkan.h in '${WEBFRONT_VULKAN_INCLUDE_DIR}'")
        endif()
        set(${variable} "${WEBFRONT_VULKAN_INCLUDE_DIR}" PARENT_SCOPE)
        return()
    endif()
    set(found "")
    find_package(Vulkan QUIET)
    if(Vulkan_FOUND AND Vulkan_INCLUDE_DIR AND EXISTS "${Vulkan_INCLUDE_DIR}/vulkan/vulkan.h")
        set(found "${Vulkan_INCLUDE_DIR}")
    elseif(COMMAND CPMAddPackage)
        CPMAddPackage(
            NAME VulkanHeaders
            GITHUB_REPOSITORY KhronosGroup/Vulkan-Headers
            GIT_TAG v1.4.309
            DOWNLOAD_ONLY YES
        )
        if(VulkanHeaders_SOURCE_DIR AND EXISTS "${VulkanHeaders_SOURCE_DIR}/include/vulkan/vulkan.h")
            set(found "${VulkanHeaders_SOURCE_DIR}/include")
        endif()
    endif()
    set(${variable} "${found}" PARENT_SCOPE)
endfunction()
