# The interface of an application developed with wf (TypeScript, TSX, npm packages of its lock), compiled and embedded when
# the application is built: no generated header to keep with the sources, and no JavaScript runtime (#1224).
include_guard(GLOBAL)

set_property(GLOBAL PROPERTY WEBFRONT_EMBED_PROJECT_MODULE_DIR "${CMAKE_CURRENT_LIST_DIR}")

# The entry point of the driver, in the sources or in an installed package.
function(_webfront_wf_driver_sources out)
    get_property(modules GLOBAL PROPERTY WEBFRONT_EMBED_PROJECT_MODULE_DIR)
    # An installed package holds the driver beside its modules; the sources, with the tests.
    foreach(directory "${modules}/wf" "${modules}/../test")
        if(EXISTS "${directory}/driver/WebFrontWf.cpp")
            set(${out} "${directory}/driver/WebFrontWf.cpp" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    message(FATAL_ERROR "webfront-wf: this copy of WebFront has no sources of the driver (driver/WebFrontWf.cpp)")
endfunction()

# The pinned environment of wf, verified: its archive and its integrity.
function(_webfront_provision_wf_environment out_archive out_integrity)
    get_property(modules GLOBAL PROPERTY WEBFRONT_EMBED_PROJECT_MODULE_DIR)
    include("${modules}/WebFrontBootstrap.cmake")
    webfront_provision_bootstrap(archive URL "${WEBFRONT_BOOTSTRAP_URL}" INTEGRITY "${WEBFRONT_BOOTSTRAP_INTEGRITY}"
        DESTINATION "${CMAKE_BINARY_DIR}/bootstrap" LOCAL_DIR "${WEBFRONT_BOOTSTRAP_DIR}")
    set(${out_archive} "${archive}" PARENT_SCOPE)
    set(${out_integrity} "${WEBFRONT_BOOTSTRAP_INTEGRITY}" PARENT_SCOPE)
endfunction()

# webfront_add_wf_driver(): the target webfront-wf, which runs wf commands on a project without interaction, with the web
# engine of the system, in the directory wf/ of the build tree. WebFront's own tests, or an earlier call, may have made it.
# -DWEBFRONT_BUILD_WF_DRIVER=ON builds it with the default targets.
function(webfront_add_wf_driver)
    if(TARGET webfront-wf)
        return()
    endif()
    if(CMAKE_CROSSCOMPILING)
        message(FATAL_ERROR "webfront-wf runs on the machine that builds: build it there and give its path with -DWEBFRONT_WF_EXECUTABLE=<path>")
    endif()
    # The engine of the system when it is enabled, else the one the project embeds.
    _webfront_load_frontends()
    webfront_native_frontend_option(native)
    set(frontend "")
    if(native AND ${native})
        foreach(name IN LISTS WEBFRONT_FRONTEND_REGISTRY)
            if(WEBFRONT_FRONTEND_${name}_OPTION STREQUAL native)
                set(frontend "${name}")
            endif()
        endforeach()
    else()
        webfront_default_embedded_frontend(frontend)
    endif()
    if(NOT frontend)
        webfront_native_window_advice(advice)
        message(FATAL_ERROR "webfront-wf needs a web engine: ${advice}")
    endif()
    _webfront_wf_driver_sources(source)
    _webfront_provision_wf_environment(archive integrity)
    add_executable(webfront-wf EXCLUDE_FROM_ALL "${source}")
    target_link_libraries(webfront-wf PRIVATE WebFront::WebFront)
    # GCC 16 crashes in stdexec with it (cmake/ModuleScan.cmake), and the driver has no module.
    set_target_properties(webfront-wf PROPERTIES CXX_SCAN_FOR_MODULES OFF RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/wf")
    target_compile_definitions(webfront-wf PRIVATE WEBFRONT_DRIVER_FRONTEND=webfront::frontend::${frontend}Frontend
        WEBFRONT_BOOTSTRAP_ARCHIVE="${archive}" WEBFRONT_BOOTSTRAP_INTEGRITY="${integrity}")
    webfront_setup_frontends_for_target(webfront-wf)
endfunction()

# webfront_embed_project(<target> PROJECT <directory> PROVIDER <name> [MANIFEST_DIR <directory>])
#
# Compiles the interface of a wf project when <target> is built, and lets <target> include it as <name>.hpp:
#
#   webfront_embed_project(app PROJECT "${CMAKE_CURRENT_SOURCE_DIR}" PROVIDER AppUI)   # #include <AppUI.hpp>
#
# <directory> is the one wf runs in; its manifest (webfront.project.json, in MANIFEST_DIR below it when it is not there)
# declares <name> under "providers". The class is the one `wf embed <name>` writes, webfront::fs::<name>, for
# webfront::DistributedApp or fs::DefaultFSWith. The header goes to the build tree: "output" of the manifest is not written,
# and need not be kept with the sources.
#
# The build runs `wf restore`, when the project has a lock, then `wf embed <name>`, and runs them again when a file they read
# changes, or a file is added beside them: the manifest, the lock, and the modules, styles and images the entry reaches. The packages are
# those of the lock, in the project's own cache (.webfront/, which Git must ignore): a missing one is downloaded from the
# registry of the manifest and verified, the others need no network.
#
# wf runs in webfront-wf, which this function builds with the web engine of the system when the project has none, or in the
# program named by WEBFRONT_WF_EXECUTABLE (a build for another system needs it). On Linux it runs under xvfb-run when that is
# installed, else on the display of the session; on Windows and macOS its window shows for the time of the command.
function(webfront_embed_project target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "PROJECT;PROVIDER;MANIFEST_DIR" "")
    if(ARG_UNPARSED_ARGUMENTS OR ARG_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "webfront_embed_project: invalid arguments (unknown: ${ARG_UNPARSED_ARGUMENTS}; keywords without a value: ${ARG_KEYWORDS_MISSING_VALUES})")
    endif()
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "webfront_embed_project: ${target} is not a target")
    endif()
    get_target_property(aliased "${target}" ALIASED_TARGET)
    if(aliased)
        set(target "${aliased}")
    endif()
    if(NOT ARG_PROJECT OR NOT ARG_PROVIDER)
        message(FATAL_ERROR "webfront_embed_project: PROJECT <directory> and PROVIDER <name> are required")
    endif()
    get_filename_component(project "${ARG_PROJECT}" ABSOLUTE)
    set(manifest_directory "${project}")
    if(ARG_MANIFEST_DIR)
        set(manifest_directory "${project}/${ARG_MANIFEST_DIR}")
    endif()
    set(manifest "${manifest_directory}/webfront.project.json")
    if(NOT EXISTS "${manifest}")
        message(FATAL_ERROR "webfront_embed_project: ${manifest} does not exist; wf init writes it")
    endif()
    file(READ "${manifest}" content)
    string(JSON output ERROR_VARIABLE missing GET "${content}" providers "${ARG_PROVIDER}" output)
    if(missing)
        message(FATAL_ERROR "webfront_embed_project: ${manifest} declares no provider '${ARG_PROVIDER}' "
            "(\"providers\": {\"${ARG_PROVIDER}\": {\"entry\": \"main\", \"output\": \"generated/${ARG_PROVIDER}.hpp\"}})")
    endif()
    # The provider may be renamed or given another output: the configuration reads it again.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${manifest}")
    # A project gets its lock with its first package: a file that appears is no dependency the step could have recorded, so the
    # build looks for it, and configures again when it comes or goes. The brackets of a path are not those of a pattern.
    string(REGEX REPLACE "([][*?])" "[\\1]" pattern "${manifest_directory}")
    file(GLOB lock LIST_DIRECTORIES false CONFIGURE_DEPENDS "${pattern}/webfront-packages.lock.json")

    set(WEBFRONT_WF_EXECUTABLE "" CACHE FILEPATH "A webfront-wf already built for this machine, instead of building one")
    if(WEBFRONT_WF_EXECUTABLE)
        set(driver "${WEBFRONT_WF_EXECUTABLE}")
        set(driver_dependency "${WEBFRONT_WF_EXECUTABLE}")
    else()
        webfront_add_wf_driver()
        set(driver "$<TARGET_FILE:webfront-wf>")
        set(driver_dependency webfront-wf)
    endif()
    _webfront_provision_wf_environment(archive integrity)

    get_property(modules GLOBAL PROPERTY WEBFRONT_EMBED_PROJECT_MODULE_DIR)
    set(directory "${CMAKE_CURRENT_BINARY_DIR}/webfront-embed/${target}/${ARG_PROVIDER}")
    set(header "${directory}/include/${ARG_PROVIDER}.hpp")
    # A new module may take the place of the one an import found (widget.ts before widget.js): each build looks for one.
    string(MAKE_C_IDENTIFIER "webfront-embed-${target}-${ARG_PROVIDER}-names" watcher)
    add_custom_target(${watcher} COMMAND "${CMAKE_COMMAND}" "-DWORK=${directory}" -P "${modules}/WebFrontEmbedProjectNames.cmake"
        BYPRODUCTS "${directory}/names.stamp" COMMENT "Looking for new modules of the interface ${ARG_PROVIDER}" VERBATIM)
    add_custom_command(OUTPUT "${header}"
        COMMAND "${CMAKE_COMMAND}" "-DDRIVER=${driver}" "-DENVIRONMENT=${archive}" "-DINTEGRITY=${integrity}" "-DPROJECT=${project}"
            "-DMANIFEST_DIR=${ARG_MANIFEST_DIR}" "-DLOCK=${lock}" "-DPROVIDER=${ARG_PROVIDER}" "-DGENERATED=${output}" "-DWORK=${directory}"
            "-DHEADER=${header}" "-DDEPFILE=${directory}/inputs.d" -P "${modules}/WebFrontEmbedProjectRun.cmake"
        DEPENDS "${manifest}" ${lock} "${driver_dependency}" "${archive}" "${modules}/WebFrontEmbedProjectRun.cmake" ${watcher} "${directory}/names.stamp"
        DEPFILE "${directory}/inputs.d"
        COMMENT "Embedding the interface ${ARG_PROVIDER} of ${project}" VERBATIM)
    get_target_property(type "${target}" TYPE)
    if(type STREQUAL "INTERFACE_LIBRARY")
        target_sources("${target}" INTERFACE "${header}")
        target_include_directories("${target}" INTERFACE "${directory}/include")
    else()
        target_sources("${target}" PRIVATE "${header}")
        target_include_directories("${target}" PRIVATE "${directory}/include")
    endif()
endfunction()
