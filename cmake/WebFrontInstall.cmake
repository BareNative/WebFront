# The install rules of the WebFront package, so that find_package(WebFront) works offline (docs/DISTRIBUTION.md). Included by
# the top-level CMakeLists.txt when WEBFRONT_INSTALL is ON. The headers of the pinned stdnet and stdexec are installed in
# include/webfront-deps/, apart from any copy of them that another package provides.
include_guard(GLOBAL)
include(GNUInstallDirs)
include(CMakePackageConfigHelpers)

set(_webfront_cmake_dir "${CMAKE_INSTALL_DATADIR}/cmake/WebFront")
set(_webfront_license_dir "${CMAKE_INSTALL_DATADIR}/doc/WebFront")
set(_webfront_root "${CMAKE_CURRENT_LIST_DIR}/..")

install(DIRECTORY "${_webfront_root}/include/webfront" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}" COMPONENT WebFront
    FILES_MATCHING PATTERN "*.hpp" PATTERN "*.h")
install(DIRECTORY "${stdnet_SOURCE_DIR}/include/" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/webfront-deps/stdnet" COMPONENT WebFront)
install(FILES "${stdnet_SOURCE_DIR}/LICENSE" DESTINATION "${_webfront_license_dir}" RENAME stdnet-LICENSE COMPONENT WebFront)
install(FILES "${_webfront_root}/LICENSE" DESTINATION "${_webfront_license_dir}" COMPONENT WebFront)

# stdexec is absent when the compiler's standard library has senders: the package then needs such a library too.
set(_webfront_stdexec_source "")
if(TARGET stdnet_stdexec)
    include(FetchContent)
    FetchContent_GetProperties(stdexec SOURCE_DIR _webfront_stdexec_source)
    install(DIRECTORY "${_webfront_stdexec_source}/include/" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/webfront-deps/stdexec"
        COMPONENT WebFront)
    install(FILES "${_webfront_stdexec_source}/LICENSE.txt" DESTINATION "${_webfront_license_dir}" RENAME stdexec-LICENSE.txt
        COMPONENT WebFront)
endif()

# What webfront_write_sbom() says of the sources of the installed headers.
_webfront_sbom_revision(_webfront_revision "${_webfront_root}")
_webfront_sbom_revision(_webfront_stdnet_revision "${stdnet_SOURCE_DIR}")
if(_webfront_stdnet_revision STREQUAL "NOASSERTION")
    set(_webfront_stdnet_revision "${WEBFRONT_SBOM_STDNET_REVISION}")
endif()
set(_webfront_stdexec_revision NOASSERTION)
if(_webfront_stdexec_source)
    _webfront_sbom_revision(_webfront_stdexec_revision "${_webfront_stdexec_source}")
    if(_webfront_stdexec_revision STREQUAL "NOASSERTION")
        set(_webfront_stdexec_revision "${WEBFRONT_SBOM_STDEXEC_REVISION}")
    endif()
endif()
# A package build from source archives has no Git history: it states the revisions of the archives it verified.
if(_webfront_revision STREQUAL "NOASSERTION" AND WEBFRONT_SBOM_REVISION)
    set(_webfront_revision "${WEBFRONT_SBOM_REVISION}")
endif()
foreach(_name _webfront_stdnet_revision _webfront_stdexec_revision)
    if(NOT ${_name})
        set(${_name} NOASSERTION)
    endif()
endforeach()

configure_file("${CMAKE_CURRENT_LIST_DIR}/WebFrontConfig.cmake.in" "${CMAKE_CURRENT_BINARY_DIR}/WebFrontConfig.cmake" @ONLY)
write_basic_package_version_file("${CMAKE_CURRENT_BINARY_DIR}/WebFrontConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion ARCH_INDEPENDENT)
set(_webfront_modules
    Frontends.cmake CEFIntegration.cmake CEFSupport.cmake CEFCopy.cmake WebKitGTKSupport.cmake WebView2Support.cmake WKWebViewSupport.cmake
    ModuleScan.cmake ApplicationUnit.cmake WebFrontEmbedDirectory.cmake WebFrontEmbedDirectoryRender.cmake WebFrontSbom.cmake
    WebFrontEmbedProject.cmake WebFrontEmbedProjectRun.cmake WebFrontEmbedProjectNames.cmake WebFrontBootstrap.cmake
    WebFrontMcpView.cmake WebFrontMcpViewBundle.cmake
    WebFrontDistribution.cmake WebFrontPackage.cmake WebFrontPackageStage.cmake WebFrontUpdater.cmake WebFrontAgentGuide.cmake
    WebFrontBdd.cmake WebFrontVideo.cmake WebFrontGraphics.cmake WebFrontVulkanHeaders.cmake WebFrontSharedImages.cmake
    WebFrontUIKit.cmake WebFrontUIKitInfo.plist.in WebFrontPrivacyInfo.xcprivacy WebFrontAndroid.cmake)
list(TRANSFORM _webfront_modules PREPEND "${CMAKE_CURRENT_LIST_DIR}/")
list(APPEND _webfront_modules "${_webfront_root}/js/mcp/WebFrontView.js" "${_webfront_root}/js/mcp/WebFrontView.d.ts")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/WebFrontConfig.cmake" "${CMAKE_CURRENT_BINARY_DIR}/WebFrontConfigVersion.cmake"
    ${_webfront_modules} "${_webfront_root}/js/developer/starters/agent-guide.md"
    DESTINATION "${_webfront_cmake_dir}" COMPONENT WebFront)
# The packages webfront_embed_directory(... PACKAGES) serves, with their declarations for the editors.
get_property(_webfront_packages GLOBAL PROPERTY WEBFRONT_EMBED_PACKAGES)
foreach(_package IN LISTS _webfront_packages)
    install(FILES "${_webfront_root}/js/${_package}/index.mjs" "${_webfront_root}/js/${_package}/index.d.ts"
        "${_webfront_root}/js/${_package}/LICENSE" DESTINATION "${_webfront_cmake_dir}/packages/${_package}" COMPONENT WebFront)
endforeach()
# webfront_embed_project() builds the driver of the developer environment from these sources.
install(DIRECTORY "${_webfront_root}/test/driver/" DESTINATION "${_webfront_cmake_dir}/wf/driver" COMPONENT WebFront)
install(FILES "${_webfront_root}/test/unit/TemporaryDirectory.hpp" DESTINATION "${_webfront_cmake_dir}/wf/unit" COMPONENT WebFront)
# The toolchain an iOS consumer passes to its own configure (docs/IOS.md).
install(FILES "${CMAKE_CURRENT_LIST_DIR}/toolchains/ios.cmake" DESTINATION "${_webfront_cmake_dir}/toolchains" COMPONENT WebFront)
