# The Vulkan headers of the Windows engine of the native rendering example (docs/NATIVE_RENDERING_WINDOWS.md), and nothing else of
# Vulkan: the engine loads vulkan-1.dll and every function at run time, so no library is linked. The headers come from the installed
# SDK or loader when CMake finds them, otherwise from the pinned Khronos repository.
#   webfront_vulkan_headers(<variable>)   sets <variable> to the include directory, empty when none could be found
include_guard(GLOBAL)

function(webfront_vulkan_headers variable)
    set(found "")
    find_package(Vulkan QUIET)
    if(Vulkan_FOUND AND Vulkan_INCLUDE_DIR AND EXISTS "${Vulkan_INCLUDE_DIR}/vulkan/vulkan.h")
        set(found "${Vulkan_INCLUDE_DIR}")
    else()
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
