# webfront_package(): an application's installer, produced by CPack (docs/DISTRIBUTION.md).
#
#   webfront_package(<executable target>
#       VERSION <x.y.z> [NAME <name>] [DESCRIPTION <text>] [VENDOR <name>] [CONTACT <maintainer>] [IDENTIFIER <org.example.app>]
#       [APPARMOR_ABI 4.0] [WEBVIEW2_BOOTSTRAPPER <MicrosoftEdgeWebview2Setup.exe>]
#       [DEPENDS <Debian package>...] [FILES <file>...] [LICENSE_FILE <file>]
#       [SBOM [SBOM_ARGUMENTS <webfront_write_sbom arguments>...]]
#       [SIGN_COMMAND <program> [<argument>...]])
#
# Then `cpack` in the build directory writes one installer: a Debian package on Linux, a disk image on macOS, an NSIS
# installer on Windows. Only what this function installs goes in it. Call it once per build tree.
#
# Linux: the executable goes in /usr/bin with a desktop entry. With the WebKitGTK frontend, the application is built for
# distribution (sandbox required), the package depends on the runtime, and APPARMOR_ABI 4.0 adds the profile of
# webfront_generate_webkitgtk_profile(), loaded when the package is installed (Ubuntu 24.04 and later).
# Windows: with the WebView2 frontend, the installer looks for the Evergreen runtime; when it is absent it runs
# WEBVIEW2_BOOTSTRAPPER, a file the application obtains from Microsoft, and otherwise says that it is missing.
# SIGN_COMMAND signs with your own identity and key: it is run on the staged executable (the bundle on macOS), whose path
# is appended, before the installer is built. WebFront holds no key and signs nothing by default.
include_guard(GLOBAL)

set_property(GLOBAL PROPERTY WEBFRONT_PACKAGE_DIR "${CMAKE_CURRENT_LIST_DIR}")

# A file name that Debian, NSIS and the file systems accept.
function(_webfront_package_slug out name)
    string(TOLOWER "${name}" slug)
    string(REGEX REPLACE "[^a-z0-9+.-]+" "-" slug "${slug}")
    string(REGEX REPLACE "^[^a-z0-9]+|-+$" "" slug "${slug}")
    if(slug STREQUAL "")
        message(FATAL_ERROR "webfront_package: NAME '${name}' has no letter or digit")
    endif()
    set(${out} "${slug}" PARENT_SCOPE)
endfunction()

# One argument of a desktop entry's Exec key (Desktop Entry Specification): quoted, with `"`, backtick, `$` and `\`
# escaped, those backslashes escaped again as in any string value, and `%` doubled so that it is not a field code.
function(_webfront_desktop_exec out path)
    string(REGEX REPLACE "([\"`$\\])" "\\\\\\1" quoted "${path}")
    string(REPLACE "\\" "\\\\" quoted "${quoted}")
    string(REPLACE "%" "%%" quoted "${quoted}")
    set(${out} "\"${quoted}\"" PARENT_SCOPE)
endfunction()

# NSIS commands run at the end of the installation: find the Evergreen WebView2 runtime, as Microsoft documents it
# (the `pv` value of its client key), and run the application's bootstrapper when it is absent.
function(_webfront_package_webview2_nsis out bootstrapper)
    set(client "Microsoft\\EdgeUpdate\\Clients\\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}")
    set(script "")
    foreach(key "HKLM|SOFTWARE\\WOW6432Node\\" "HKLM|SOFTWARE\\" "HKCU|Software\\")
        string(REPLACE "|" ";" key "${key}")
        list(GET key 0 hive)
        list(GET key 1 prefix)
        string(APPEND script "  ClearErrors\n  ReadRegStr $0 ${hive} \"${prefix}${client}\" \"pv\"\n"
            "  StrCmp $0 \"\" +2\n  StrCmp $0 \"0.0.0.0\" 0 webview2_found\n")
    endforeach()
    set(missing "The Microsoft Edge WebView2 Runtime is not installed. Install it from https://developer.microsoft.com/microsoft-edge/webview2/ before starting the application.")
    if(bootstrapper)
        get_filename_component(file "${bootstrapper}" NAME)
        string(APPEND script "  DetailPrint \"Installing the WebView2 Runtime\"\n"
            "  ExecWait '\"$INSTDIR\\bin\\${file}\" /silent /install' $1\n"
            "  IntCmp $1 0 webview2_found\n")
    endif()
    string(APPEND script "  MessageBox MB_OK|MB_ICONEXCLAMATION \"${missing}\" /SD IDOK\n  webview2_found:\n")
    set(${out} "${script}" PARENT_SCOPE)
endfunction()

function(webfront_package target)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "SBOM" "NAME;VERSION;DESCRIPTION;VENDOR;CONTACT;IDENTIFIER;APPARMOR_ABI;WEBVIEW2_BOOTSTRAPPER;LICENSE_FILE"
        "DEPENDS;FILES;SBOM_ARGUMENTS;SIGN_COMMAND")
    if(ARG_UNPARSED_ARGUMENTS OR ARG_KEYWORDS_MISSING_VALUES)
        message(FATAL_ERROR "webfront_package: invalid arguments (unknown: ${ARG_UNPARSED_ARGUMENTS}; keywords without a value: ${ARG_KEYWORDS_MISSING_VALUES})")
    endif()
    if(NOT TARGET "${target}")
        message(FATAL_ERROR "webfront_package: unknown target '${target}'")
    endif()
    get_target_property(kind "${target}" TYPE)
    if(NOT kind STREQUAL "EXECUTABLE")
        message(FATAL_ERROR "webfront_package requires an executable target")
    endif()
    if(NOT ARG_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
        message(FATAL_ERROR "webfront_package requires VERSION x.y.z (got '${ARG_VERSION}')")
    endif()
    get_property(packaged GLOBAL PROPERTY WEBFRONT_PACKAGED_TARGET)
    if(packaged)
        message(FATAL_ERROR "webfront_package: '${packaged}' is already packaged; one installer per build tree")
    endif()
    set_property(GLOBAL PROPERTY WEBFRONT_PACKAGED_TARGET "${target}")
    get_property(modules GLOBAL PROPERTY WEBFRONT_PACKAGE_DIR)

    if(NOT ARG_NAME)
        set(ARG_NAME "${target}")
    endif()
    _webfront_package_slug(slug "${ARG_NAME}")
    if(NOT ARG_DESCRIPTION)
        set(ARG_DESCRIPTION "${ARG_NAME}")
    endif()
    if(NOT ARG_VENDOR)
        set(ARG_VENDOR "${ARG_NAME}")
    endif()
    if(NOT ARG_IDENTIFIER)
        set(ARG_IDENTIFIER "local.${slug}")
    endif()
    get_target_property(output_name "${target}" OUTPUT_NAME)
    if(NOT output_name)
        set(output_name "${target}")
    endif()
    if(COMMAND _webfront_load_frontends)  # the frontends WebFront's own directory enabled or detected
        _webfront_load_frontends()
    endif()
    set(component webfront_app)
    set(staging "${CMAKE_CURRENT_BINARY_DIR}/webfront-package")

    if(APPLE)
        set_target_properties("${target}" PROPERTIES MACOSX_BUNDLE TRUE
            MACOSX_BUNDLE_GUI_IDENTIFIER "${ARG_IDENTIFIER}" MACOSX_BUNDLE_BUNDLE_NAME "${ARG_NAME}"
            MACOSX_BUNDLE_BUNDLE_VERSION "${ARG_VERSION}" MACOSX_BUNDLE_SHORT_VERSION_STRING "${ARG_VERSION}")
        install(TARGETS "${target}" BUNDLE DESTINATION . COMPONENT ${component})
        set(documents "${output_name}.app/Contents/Resources")
        set(extra "${documents}")
        set(signed "${output_name}.app")
        set(sbom_directory "${documents}")
    elseif(WIN32)
        install(TARGETS "${target}" RUNTIME DESTINATION bin COMPONENT ${component})
        set(documents ".")
        set(extra "bin")
        set(signed "bin/${output_name}.exe")
        set(sbom_directory "${documents}")
    else()
        install(TARGETS "${target}" RUNTIME DESTINATION bin COMPONENT ${component})
        set(documents "share/doc/${slug}")
        set(extra "share/${slug}")
        # Not with the documents: minimal systems tell dpkg to leave /usr/share/doc out, and the SBOM must stay.
        set(sbom_directory "${extra}")
        set(signed "bin/${output_name}")
        _webfront_desktop_exec(exec "/usr/bin/${output_name}")
        file(CONFIGURE OUTPUT "${staging}/${slug}.desktop" CONTENT "[Desktop Entry]
Type=Application
Name=@ARG_NAME@
Comment=@ARG_DESCRIPTION@
Exec=@exec@
Terminal=false
Categories=Utility;
" @ONLY)
        install(FILES "${staging}/${slug}.desktop" DESTINATION share/applications COMPONENT ${component})
    endif()
    if(ARG_FILES)
        install(FILES ${ARG_FILES} DESTINATION "${extra}" COMPONENT ${component})
    endif()
    if(ARG_LICENSE_FILE)
        get_filename_component(license "${ARG_LICENSE_FILE}" ABSOLUTE)
        install(FILES "${license}" DESTINATION "${documents}" COMPONENT ${component})
    endif()
    if(ARG_SBOM)
        webfront_write_sbom(OUTPUT "${staging}/${slug}.spdx.json" NAME "${ARG_NAME}" VERSION "${ARG_VERSION}" ${ARG_SBOM_ARGUMENTS})
        install(FILES "${staging}/${slug}.spdx.json" DESTINATION "${sbom_directory}" COMPONENT ${component})
    elseif(ARG_SBOM_ARGUMENTS)
        message(FATAL_ERROR "webfront_package: SBOM_ARGUMENTS needs SBOM")
    endif()

    set(CPACK_PACKAGE_NAME "${slug}")
    set(CPACK_PACKAGE_VERSION "${ARG_VERSION}")
    set(CPACK_PACKAGE_VENDOR "${ARG_VENDOR}")
    set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${ARG_DESCRIPTION}")
    if(ARG_CONTACT)
        set(CPACK_PACKAGE_CONTACT "${ARG_CONTACT}")
    endif()
    set(CPACK_PACKAGE_FILE_NAME "${slug}-${ARG_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
    set(CPACK_PACKAGE_INSTALL_DIRECTORY "${ARG_NAME}")
    set(CPACK_VERBATIM_VARIABLES ON)
    # Only what is installed above, whatever else the build tree installs.
    set(CPACK_INSTALL_CMAKE_PROJECTS "${CMAKE_BINARY_DIR};${CMAKE_PROJECT_NAME};${component};/")

    if(APPLE)
        set(CPACK_GENERATOR DragNDrop)
    elseif(WIN32)
        set(CPACK_GENERATOR NSIS)
        set(CPACK_NSIS_DISPLAY_NAME "${ARG_NAME}")
        set(CPACK_NSIS_PACKAGE_NAME "${ARG_NAME}")
        set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
        set(CPACK_NSIS_INSTALLED_ICON_NAME "bin\\${output_name}.exe")
        set(CPACK_PACKAGE_EXECUTABLES "${output_name}" "${ARG_NAME}")
        if(WEBFRONT_EMBED_WEBVIEW2)
            if(ARG_WEBVIEW2_BOOTSTRAPPER)
                get_filename_component(bootstrapper "${ARG_WEBVIEW2_BOOTSTRAPPER}" ABSOLUTE)
                if(NOT EXISTS "${bootstrapper}")
                    message(FATAL_ERROR "webfront_package: WEBVIEW2_BOOTSTRAPPER ${bootstrapper} does not exist")
                endif()
                install(PROGRAMS "${bootstrapper}" DESTINATION bin COMPONENT ${component})
            else()
                set(bootstrapper "")
            endif()
            _webfront_package_webview2_nsis(CPACK_NSIS_EXTRA_INSTALL_COMMANDS "${bootstrapper}")
        endif()
    else()
        set(CPACK_GENERATOR DEB)
        set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")
        if(NOT ARG_CONTACT)
            set(CPACK_PACKAGE_CONTACT "${ARG_VENDOR}")
        endif()
        set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
        set(CPACK_DEBIAN_FILE_NAME "${CPACK_PACKAGE_FILE_NAME}.deb")
        set(depends ${ARG_DEPENDS})
        if(WEBFRONT_EMBED_WEBKITGTK)
            # Loaded with dlopen: the dependency scanner of Debian cannot see it.
            list(APPEND depends libwebkitgtk-6.0-4)
            webfront_use_distribution("${target}")
        endif()
        list(JOIN depends ", " CPACK_DEBIAN_PACKAGE_DEPENDS)
        if(ARG_APPARMOR_ABI)
            if(NOT WEBFRONT_EMBED_WEBKITGTK)
                message(STATUS "webfront_package: APPARMOR_ABI is for the WebKitGTK frontend, which is not enabled")
            else()
                set(profile "webfront-${slug}")
                webfront_generate_webkitgtk_profile(APPARMOR_ABI "${ARG_APPARMOR_ABI}" TARGET "${target}"
                    EXECUTABLE "/usr/bin/${output_name}" OUTPUT "${staging}/${profile}")
                install(FILES "${staging}/${profile}" DESTINATION /etc/apparmor.d COMPONENT ${component})
                file(CONFIGURE OUTPUT "${staging}/postinst" CONTENT "#!/bin/sh
set -e
if [ \"$1\" = configure ] && command -v apparmor_parser >/dev/null && [ -d /sys/kernel/security/apparmor ]; then
    apparmor_parser -r -T -W /etc/apparmor.d/@profile@ || echo '@profile@: the AppArmor profile was not loaded' >&2
fi
" @ONLY)
                file(CONFIGURE OUTPUT "${staging}/prerm" CONTENT "#!/bin/sh
set -e
if [ \"$1\" = remove ] && command -v apparmor_parser >/dev/null && [ -d /sys/kernel/security/apparmor ]; then
    apparmor_parser -R /etc/apparmor.d/@profile@ || true
fi
" @ONLY)
                file(CHMOD "${staging}/postinst" "${staging}/prerm" PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE
                    GROUP_READ GROUP_EXECUTE WORLD_READ WORLD_EXECUTE)
                set(CPACK_DEBIAN_PACKAGE_CONTROL_EXTRA "${staging}/postinst;${staging}/prerm")
                set(CPACK_DEBIAN_PACKAGE_CONTROL_STRICT_PERMISSION TRUE)
            endif()
        elseif(WEBFRONT_EMBED_WEBKITGTK)
            message(STATUS "webfront_package: no AppArmor profile without APPARMOR_ABI 4.0; where unprivileged user namespaces "
                "are restricted (Ubuntu 24.04 and later), the WebKitGTK sandbox then refuses to start (docs/WEBKITGTK.md)")
        endif()
    endif()

    if(ARG_SIGN_COMMAND)
        # Declared after every file: the install rules run in order, so the signature covers the finished tree.
        install(CODE "set(WEBFRONT_SIGN_COMMAND [==[${ARG_SIGN_COMMAND}]==])
set(WEBFRONT_SIGN_PATH \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${signed}\")
include([==[${modules}/WebFrontPackageStage.cmake]==])" COMPONENT ${component})
    endif()
    include(CPack)
endfunction()
