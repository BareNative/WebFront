# Public helper that embeds a plain directory (HTML, JavaScript, CSS, images, vendored files) in an application, in pure
# CMake: no developer environment, no JavaScript runtime and no package manager (#675).
include_guard(GLOBAL)

# Refuses the call that set `refusal`, and leaves the calling function. The configuration stops there, unless the argument
# test asked to collect the refusals, so that one configuration holds all its cases (#966).
macro(_webfront_embed_directory_refuse)
    get_property(collect GLOBAL PROPERTY WEBFRONT_EMBED_DIRECTORY_COLLECT_REFUSALS)
    if(NOT collect)
        message(FATAL_ERROR "webfront_embed_directory: ${refusal}")
    endif()
    set_property(GLOBAL PROPERTY WEBFRONT_EMBED_DIRECTORY_REFUSAL "webfront_embed_directory: ${refusal}")
    return()
endmacro()

# The packages of js/ a page can import as they are: what they import is in their own module. @webfront/react and
# @webfront/pty import others by name (React, xterm.js), which only a bundler or an import map resolves: wf provides them.
set_property(GLOBAL PROPERTY WEBFRONT_EMBED_PACKAGES regions services store)

# webfront_embed_directory(<target> <directory> [CLASS <name>] [NAMESPACE <ns>] [EXCLUDE <regex>...] [PACKAGES <name>...])
#
# Generates at build time a provider (ADR-002) for every file of <directory> and its subdirectories, and lets <target>
# include it as <CLASS>.hpp:
#
#   add_subdirectory(WebFront)                                   # or FetchContent / CPM
#   add_executable(app main.cpp)
#   target_link_libraries(app PRIVATE WebFront::WebFront)
#   webfront_embed_directory(app ui CLASS AppUI NAMESPACE app)   # #include <AppUI.hpp>, class app::AppUI
#
# The provider serves each file by its path relative to <directory> ("index.html", "lib/chart.js"), with the bytes of the
# file, identity encoded; the server derives the MIME type from the extension, as for a file on disk. Compose it with
# fs::DefaultFSWith<app::AppUI> for the distributed build, or fs::DocumentRootFirstFSWith<app::AppUI> so that a document
# root given at run time (a --ui <dir> option) is served in front of it during development.
#
# The header names the files; their bytes are in <CLASS>.cpp, which the call adds to <target>. When a file of the directory
# changes, the build renders and compiles that small unit alone, not the ones that include the header (#1227); when a file
# is added or removed, it configures again (file(GLOB_RECURSE CONFIGURE_DEPENDS)) and renders both. Neither holds the path
# of the directory. An INTERFACE library compiles nothing: its header holds the bytes too. CLASS defaults to EmbeddedDirectory and NAMESPACE to webfront::fs; a
# C++ keyword, a reserved identifier, the member name open and, under webfront, a name WebFront declares are refused.
# EXCLUDE drops the relative paths that match one of its regular expressions (for instance "(^|/)[.]" for hidden files
# such as .DS_Store). A path may only hold letters, digits and the characters _ . - + @ ~ and space, without an empty,
# "." or ".." part; another name fails the configuration and names the file. A directory reached through a symbolic link
# is not entered. PACKAGES names optional packages of WebFront (regions, services, store): each is served as
# "@webfront/<name>/index.mjs", and their licence as "@webfront/LICENSE", from the WebFront the project links, so that a page imports it by a relative path and a
# new version of the library brings its own. A file of <directory> at the same path is an error. The path of <directory> itself may hold glob characters (ui[1]), but not ';' or an unpaired [ or ], which
# CMake lists cannot carry; a directory with no file left to embed is an error.
#
# The bytes are held uncompressed, as 64-bit words: a few megabytes are fine, a much larger interface compiles
# slowly. `wf embed` generates a gzip-compressed provider for an application built with the developer environment.
function(webfront_embed_directory target directory)
    cmake_parse_arguments(PARSE_ARGV 2 ARG "" "CLASS;NAMESPACE" "EXCLUDE;PACKAGES")
    if(ARG_UNPARSED_ARGUMENTS OR ARG_KEYWORDS_MISSING_VALUES)
        string(CONCAT refusal "invalid arguments (unknown: ${ARG_UNPARSED_ARGUMENTS}; keywords without a value: ${ARG_KEYWORDS_MISSING_VALUES})")
        _webfront_embed_directory_refuse()
    endif()
    if(NOT TARGET "${target}")
        string(CONCAT refusal "${target} is not a target")
        _webfront_embed_directory_refuse()
    endif()
    get_target_property(aliased "${target}" ALIASED_TARGET)
    if(aliased)
        set(target "${aliased}")
    endif()
    if(NOT DEFINED ARG_CLASS)
        set(ARG_CLASS EmbeddedDirectory)
    endif()
    if(NOT DEFINED ARG_NAMESPACE)
        set(ARG_NAMESPACE webfront::fs)
    endif()
    if(NOT ARG_CLASS MATCHES "^[A-Za-z][A-Za-z0-9_]*$")
        string(CONCAT refusal "CLASS must be a C++ identifier (got '${ARG_CLASS}')")
        _webfront_embed_directory_refuse()
    endif()
    if(NOT ARG_NAMESPACE MATCHES "^[A-Za-z_][A-Za-z0-9_]*(::[A-Za-z_][A-Za-z0-9_]*)*$")
        string(CONCAT refusal "NAMESPACE must be a C++ namespace such as app or app::ui (got '${ARG_NAMESPACE}')")
        _webfront_embed_directory_refuse()
    endif()
    # The C++ keywords (C++26 included) and the identifiers with a special meaning (final, override, import, module),
    # between semicolons so that a name matches only as a whole. Defined here: the function runs in its caller's scope.
    set(reserved ";alignas;alignof;and;and_eq;asm;auto;bitand;bitor;bool;break;case;catch;char;char8_t;char16_t;\
char32_t;class;compl;concept;const;consteval;constexpr;constinit;const_cast;continue;contract_assert;co_await;co_return;\
co_yield;decltype;default;delete;do;double;dynamic_cast;else;enum;explicit;export;extern;false;final;float;for;friend;goto;\
if;import;inline;int;long;module;mutable;namespace;new;noexcept;not;not_eq;nullptr;operator;or;or_eq;override;\
private;protected;public;register;reinterpret_cast;requires;return;short;signed;sizeof;static;static_assert;static_cast;\
struct;switch;template;this;thread_local;throw;true;try;typedef;typeid;typename;union;unsigned;using;virtual;void;volatile;\
wchar_t;while;xor;xor_eq;")
    # The header must compile: a keyword, a reserved identifier or the name of a generated member would not.
    if(reserved MATCHES ";${ARG_CLASS};" OR ARG_CLASS MATCHES "__|^Asset[0-9]+$|^open$")
        string(CONCAT refusal "CLASS cannot be '${ARG_CLASS}': a C++ keyword, a reserved identifier "
            "(with '__') or a name of the generated members (open, Asset<n>) would not compile")
        _webfront_embed_directory_refuse()
    endif()
    string(REPLACE "::" ";" components "${ARG_NAMESPACE}")
    foreach(component IN LISTS components)
        if(reserved MATCHES ";${component};" OR component MATCHES "__|^_[A-Z]")
            string(CONCAT refusal "NAMESPACE cannot hold '${component}': a C++ keyword or a reserved "
                "identifier (with '__', or '_' and a capital letter) would not compile or could meet a macro")
            _webfront_embed_directory_refuse()
        endif()
    endforeach()
    # Under webfront, a name WebFront declares itself (fs::File, fs::Multi...) would be defined twice. Any type, alias,
    # concept or enumeration of that name in WebFront's headers is refused, whatever its namespace: the application has
    # its own namespace for it.
    if(ARG_NAMESPACE MATCHES "^webfront(::|$)")
        list(SUBLIST components 1 -1 inner)
        # A type, an alias (using NAME =), a concept or an enumeration may not take a name of the namespace or the class;
        # a namespace may only meet the class (reopening webfront::fs is the point).
        set(names "${ARG_CLASS}")
        foreach(component IN LISTS inner)
            string(APPEND names "|${component}")
        endforeach()
        set(declared "(class|struct|union|concept|enum)[ \t]+(${names})([^A-Za-z0-9_]|$)")
        string(APPEND declared "|using[ \t]+(${names})[ \t]*=|namespace[ \t]+([A-Za-z0-9_]+::)*${ARG_CLASS}([^A-Za-z0-9_:]|$)")
        # An installed package says where its headers are (WebFrontConfig.cmake).
        get_property(include_dir GLOBAL PROPERTY WEBFRONT_INSTALLED_INCLUDE)
        if(NOT include_dir)
            set(include_dir "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../include")
        endif()
        file(GLOB_RECURSE headers "${include_dir}/webfront/*.hpp")
        # Reading every header takes a third of a second: once for a configuration, which keeps the lines that may declare a
        # name. Whatever separates them is no part of a name, so a call finds here exactly what it would find in the headers,
        # which are read again only to say where.
        get_property(scanned GLOBAL PROPERTY WEBFRONT_EMBED_DIRECTORY_DECLARATIONS SET)
        if(NOT scanned)
            set(declarations "")
            foreach(header IN LISTS headers)
                file(STRINGS "${header}" lines REGEX "(class|struct|union|concept|enum|using|namespace)[ \t]")
                string(APPEND declarations "${lines};")
            endforeach()
            set_property(GLOBAL PROPERTY WEBFRONT_EMBED_DIRECTORY_DECLARATIONS "${declarations}")
        endif()
        get_property(declarations GLOBAL PROPERTY WEBFRONT_EMBED_DIRECTORY_DECLARATIONS)
        if(NOT declarations MATCHES "${declared}")
            set(headers "")
        endif()
        foreach(header IN LISTS headers)
            file(STRINGS "${header}" hits REGEX "${declared}" LIMIT_COUNT 1)
            if(hits)
                string(STRIP "${hits}" hits)
                cmake_path(GET header FILENAME header_name)
                string(CONCAT refusal "${ARG_NAMESPACE}::${ARG_CLASS} meets a name WebFront declares "
                    "(${header_name}: '${hits}'). Choose another CLASS, or the application's own NAMESPACE.")
                _webfront_embed_directory_refuse()
            endif()
        endforeach()
    endif()
    # Beside this module in an installed package, in js/ in the repository.
    set(packages_root "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/packages")
    if(NOT IS_DIRECTORY "${packages_root}")
        cmake_path(SET packages_root NORMALIZE "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../js")
    endif()
    get_property(known_packages GLOBAL PROPERTY WEBFRONT_EMBED_PACKAGES)
    list(REMOVE_DUPLICATES ARG_PACKAGES)
    foreach(package IN LISTS ARG_PACKAGES)
        if(NOT package IN_LIST known_packages)
            list(JOIN known_packages ", " known)
            string(CONCAT refusal "PACKAGES cannot take '${package}': the packages a page imports without a build are "
                "${known}. A project of the developer environment gets every package of WebFront from wf.")
            _webfront_embed_directory_refuse()
        endif()
        foreach(file index.mjs LICENSE)
            if(NOT EXISTS "${packages_root}/${package}/${file}")
                string(CONCAT refusal "this WebFront has no ${package}/${file} in ${packages_root}")
                _webfront_embed_directory_refuse()
            endif()
        endforeach()
    endforeach()
    cmake_path(ABSOLUTE_PATH directory BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
    string(REGEX REPLACE "(.)/$" "\\1" directory "${directory}")
    if(directory MATCHES ";")
        string(CONCAT refusal "cannot embed a directory whose path holds ';' (${directory}): CMake "
            "would split its file names. Rename it.")
        _webfront_embed_directory_refuse()
    endif()
    # A [ or ] without its pair stops CMake from splitting a list at ';', so the paths of the glob would run together.
    set(unpaired "${directory}")
    while(unpaired MATCHES "\\[[^][]*\\]")
        string(REGEX REPLACE "\\[[^][]*\\]" "" unpaired "${unpaired}")
    endwhile()
    if(unpaired MATCHES "[][]")
        string(CONCAT refusal "cannot embed a directory whose path holds an unpaired '[' or ']' "
            "(${directory}): CMake would join its file names. Rename it.")
        _webfront_embed_directory_refuse()
    endif()
    if(NOT IS_DIRECTORY "${directory}")
        string(CONCAT refusal "${directory} is not a directory")
        _webfront_embed_directory_refuse()
    endif()

    # The glob is a CMake list, which a ';' in a name splits into fragments: the first keeps the directory, the next ones
    # lose it (or are empty, or the first ends with '/'). They are recognized and refused before any other check, since
    # no fragment names a file and EXCLUDE could not match the whole name.
    # The directory's path is not a pattern: its [ ] * ? are put in brackets, which the glob reads as the character itself
    # (ui[1] would otherwise list a sibling ui1, or nothing).
    string(REGEX REPLACE "([][*?])" "[\\1]" pattern "${directory}")
    file(GLOB_RECURSE found LIST_DIRECTORIES false CONFIGURE_DEPENDS "${pattern}/*")
    string(LENGTH "${directory}/" prefix_length)
    set(paths "")
    set(previous "")
    foreach(file IN LISTS found)
        string(FIND "${file}" "${directory}/" at)
        if(NOT at EQUAL 0 OR file MATCHES "/$" OR file STREQUAL "${directory}/")
            string(CONCAT refusal "cannot serve a file whose path holds ';' (near '${previous};${file}'): "
                "CMake splits such a name, so neither the build nor EXCLUDE can name it. Rename it.")
            _webfront_embed_directory_refuse()
        endif()
        string(SUBSTRING "${file}" ${prefix_length} -1 path)
        list(APPEND paths "${path}")
        set(previous "${file}")
    endforeach()
    set(kept "")
    set(sources "")
    foreach(path IN LISTS paths)
        set(excluded OFF)
        foreach(pattern IN LISTS ARG_EXCLUDE)
            if(path MATCHES "${pattern}")
                set(excluded ON)
                break()
            endif()
        endforeach()
        if(excluded)
            continue()
        endif()
        # The characters a C++ string literal, a CMake list and file(WRITE) take as they are, and a URL path can name.
        if(NOT path MATCHES "^[A-Za-z0-9_.@+~ /-]+$" OR path MATCHES "(^|/)[.]?[.]?(/|$)")
            string(CONCAT refusal "cannot serve '${directory}/${path}': a path may only hold letters, "
                "digits and _ . - + @ ~ space, with no empty, '.' or '..' part. Rename the file or skip it with EXCLUDE.")
            _webfront_embed_directory_refuse()
        endif()
        list(APPEND kept "${path}")
        list(APPEND sources "${directory}/${path}")
    endforeach()
    if(NOT kept)
        string(CONCAT refusal "no file to embed in ${directory}: the directory is empty, or EXCLUDE "
            "drops every file, so the provider would serve nothing")
        _webfront_embed_directory_refuse()
    endif()
    # A package's line of the manifest names its file under the packages' directory after a '|', which no path may hold. The
    # licence is the same for all: it is embedded once.
    set(packaged "")
    foreach(package IN LISTS ARG_PACKAGES)
        if(NOT packaged)
            list(APPEND packaged "@webfront/LICENSE|${package}/LICENSE")
        endif()
        list(APPEND packaged "@webfront/${package}/index.mjs|${package}/index.mjs")
    endforeach()
    foreach(line IN LISTS packaged)
        string(REPLACE "|" ";" line_parts "${line}")
        list(GET line_parts 0 path)
        list(GET line_parts 1 file)
        if(path IN_LIST kept)
            string(CONCAT refusal "PACKAGES serves '${path}' from ${packages_root}/${file}, and ${directory}/${path} is "
                "there too. Remove that file, or the package.")
            _webfront_embed_directory_refuse()
        endif()
        list(APPEND sources "${packages_root}/${file}")
    endforeach()
    list(APPEND kept ${packaged})
    list(SORT kept)
    list(JOIN kept "\n" manifest)

    # The name of the target in file and target names; a target that MAKE_C_IDENTIFIER changes (my-app, beside a my_app)
    # keeps a digest of its own name, so that two targets never share a directory or a generator.
    string(MAKE_C_IDENTIFIER "${target}" name)
    if(NOT name STREQUAL target)
        string(SHA256 digest "${target}")
        string(SUBSTRING "${digest}" 0 8 digest)
        string(APPEND name "_${digest}")
    endif()
    set(include_dir "${CMAKE_CURRENT_BINARY_DIR}/webfront_embed/${name}")
    set(header "${include_dir}/${ARG_CLASS}.hpp")
    set(manifest_file "${CMAKE_CURRENT_BINARY_DIR}/webfront_embed/${name}.${ARG_CLASS}.files")
    # Rewritten only when the list changed: adding or removing a file regenerates the header, a new configure alone does not.
    # Compared by hand: file(CONFIGURE) would substitute an @name@ in a path.
    set(previous "")
    if(EXISTS "${manifest_file}")
        file(READ "${manifest_file}" previous)
    endif()
    if(NOT previous STREQUAL "${manifest}\n")
        file(WRITE "${manifest_file}" "${manifest}\n")
    endif()

    set(generator "webfront_embed_${name}_${ARG_CLASS}")
    if(TARGET "${generator}")
        string(CONCAT refusal "${target} already embeds a class named ${ARG_CLASS}")
        _webfront_embed_directory_refuse()
    endif()

    set(script "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/WebFrontEmbedDirectoryRender.cmake")
    set(render "${CMAKE_COMMAND}" "-DDIRECTORY=${directory}" "-DMANIFEST=${manifest_file}" "-DCLASS=${ARG_CLASS}" "-DNAMESPACE=${ARG_NAMESPACE}"
        "-DPACKAGES=${packages_root}")
    set(embedding "Embedding ${directory} as ${ARG_NAMESPACE}::${ARG_CLASS}")
    get_target_property(type "${target}" TYPE)
    if(type STREQUAL "INTERFACE_LIBRARY")
        add_custom_command(OUTPUT "${header}"
            COMMAND ${render} "-DOUTPUT=${header}" -P "${script}"
            DEPENDS ${sources} "${manifest_file}" "${script}"
            COMMENT "${embedding}"
            VERBATIM)
        add_custom_target("${generator}" DEPENDS "${header}")
        target_include_directories("${target}" INTERFACE "${include_dir}")
    else()
        # The header does not depend on the files: a new content leaves it, and the units that include it, as they are.
        set(contents "${include_dir}/${ARG_CLASS}.cpp")
        add_custom_command(OUTPUT "${header}"
            COMMAND ${render} "-DOUTPUT=${header}" -DPART=header -P "${script}"
            DEPENDS "${manifest_file}" "${script}"
            COMMENT "Listing ${directory} in ${ARG_NAMESPACE}::${ARG_CLASS}"
            VERBATIM)
        add_custom_command(OUTPUT "${contents}"
            COMMAND ${render} "-DOUTPUT=${contents}" -DPART=contents -P "${script}"
            DEPENDS ${sources} "${manifest_file}" "${script}"
            COMMENT "${embedding}"
            VERBATIM)
        add_custom_target("${generator}" DEPENDS "${header}" "${contents}")
        target_include_directories("${target}" PRIVATE "${include_dir}")
        target_sources("${target}" PRIVATE "${contents}")
        # The target may belong to another directory, which does not know the rule above. The unit stands alone: the headers
        # a target precompiles, or the units it joins, would bring back the cost it avoids.
        set_source_files_properties("${contents}" TARGET_DIRECTORY "${target}" PROPERTIES GENERATED TRUE
            SKIP_PRECOMPILE_HEADERS ON SKIP_UNITY_BUILD_INCLUSION ON CXX_SCAN_FOR_MODULES OFF)
    endif()
    add_dependencies("${target}" "${generator}")
endfunction()
