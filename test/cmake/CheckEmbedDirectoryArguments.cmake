# webfront_embed_directory() without a compiler (#675): the list of files it embeds (sorted, EXCLUDE applied), the header
# its renderer writes (routes, sizes and words), and the configuration errors it reports for a wrong name, class,
# namespace, directory or target.
#   cmake -DROOT=<checkout> -DWORK_DIR=<scratch> -P CheckEmbedDirectoryArguments.cmake
cmake_minimum_required(VERSION 3.31)
if(NOT ROOT OR NOT WORK_DIR)
    message(FATAL_ERROR "ROOT and WORK_DIR are required")
endif()
file(REMOVE_RECURSE "${WORK_DIR}")

# Every case is a block of one project with no language, configured once (26 configurations took 48 s under Windows, #966):
# a refusal does not stop that configuration (WEBFRONT_EMBED_DIRECTORY_COLLECT_REFUSALS), so each block checks its own.
# The blocks report their failures with SEND_ERROR, which fails the configuration after all of them ran.
set(body "")
function(add_case code)
    string(APPEND body "${code}\n")
    set(body "${body}" PARENT_SCOPE)
endfunction()

# `call` must be refused with a message that matches `pattern`.
function(expect_refusal name call pattern)
    string(APPEND body "set_property(GLOBAL PROPERTY WEBFRONT_EMBED_DIRECTORY_REFUSAL \"\")
${call}
get_property(refusal GLOBAL PROPERTY WEBFRONT_EMBED_DIRECTORY_REFUSAL)
if(refusal MATCHES [==[${pattern}]==])
    message(STATUS [==[${name}: refused as expected]==])
else()
    message(SEND_ERROR [==[${name}: expected ']==] [==[${pattern}]==] \"', got '\${refusal}'\")
endif()
")
    set(body "${body}" PARENT_SCOPE)
endfunction()

# `call` must be accepted; `name` labels the failure.
function(expect_success name call)
    string(APPEND body "set_property(GLOBAL PROPERTY WEBFRONT_EMBED_DIRECTORY_REFUSAL \"\")
${call}
get_property(refusal GLOBAL PROPERTY WEBFRONT_EMBED_DIRECTORY_REFUSAL)
if(refusal)
    message(SEND_ERROR \"${name}: refused: \${refusal}\")
endif()
")
    set(body "${body}" PARENT_SCOPE)
endfunction()

set(ui "${WORK_DIR}/ui")
file(MAKE_DIRECTORY "${ui}/sub/deeper" "${ui}/.git")
file(WRITE "${ui}/index.html" "<!doctype html>\n")
file(WRITE "${ui}/sub/hello.js" "hello")
file(WRITE "${ui}/sub/deeper/forty-one.txt" "01234567890123456789012345678901234567890")
file(WRITE "${ui}/empty.css" "")
file(WRITE "${ui}/.DS_Store" "x")
file(WRITE "${ui}/.git/HEAD" "x")
file(WRITE "${ui}/notes.md" "skipped by its extension")
file(WRITE "${ui}/@a@ b+~.svg" "<svg/>")

set(project "${WORK_DIR}/project")
set(build "${project}/build")

# The accepted case: an alias target, EXCLUDE, the default class and namespace.
expect_success(accepted "webfront_embed_directory(other::app \"${ui}/\" EXCLUDE \"(^|/)[.]\" \"[.]md$\")")
add_case("get_target_property(includes app INTERFACE_INCLUDE_DIRECTORIES)
message(STATUS \"includes=\${includes}\")
get_target_property(dependencies app MANUALLY_ADDED_DEPENDENCIES)
message(STATUS \"dependencies=\${dependencies}\")")

set(bad "${WORK_DIR}/bad")
file(MAKE_DIRECTORY "${bad}")
file(WRITE "${bad}/bad#name.txt" "x")
file(WRITE "${bad}/index.html" "x")
expect_refusal(name "webfront_embed_directory(app \"${bad}\")" "cannot serve '.*/bad#name[.]txt'.*EXCLUDE")
add_case("add_library(excluded INTERFACE)")
expect_success(excluded_name "webfront_embed_directory(excluded \"${bad}\" EXCLUDE \"#\")")
expect_refusal(class "webfront_embed_directory(app \"${ui}\" CLASS 1UI)" "CLASS must be a C[+][+] identifier")
expect_refusal(namespace "webfront_embed_directory(app \"${ui}\" NAMESPACE app::)" "NAMESPACE must be a C[+][+] namespace")
expect_refusal(directory "webfront_embed_directory(app \"${WORK_DIR}/missing\")" "missing is not a directory")
expect_refusal(target "webfront_embed_directory(nothing \"${ui}\")" "nothing is not a target")
expect_refusal(keyword "webfront_embed_directory(app \"${ui}\" CLASS)" "keywords without a value: CLASS")
# `app` already embeds EmbeddedDirectory, through its alias.
expect_refusal(twice "webfront_embed_directory(other::app \"${ui}\" EXCLUDE \"(^|/)[.]\" \"[.]md$\")"
    "app already embeds a class named EmbeddedDirectory")

# The packages of WebFront a page imports as they are (#1229): the others need a bundler, and a file of the directory at the
# path of one would hide it, or be hidden by it.
expect_refusal(unknown_package "webfront_embed_directory(app \"${ui}\" PACKAGES regions chart)"
    "PACKAGES cannot take 'chart'.*regions, services, store")
expect_refusal(bare_import_package "webfront_embed_directory(app \"${ui}\" PACKAGES react)" "PACKAGES cannot take 'react'")
expect_refusal(no_package "webfront_embed_directory(app \"${ui}\" PACKAGES)" "keywords without a value: PACKAGES")
file(MAKE_DIRECTORY "${WORK_DIR}/copied/@webfront/store")
file(WRITE "${WORK_DIR}/copied/@webfront/store/index.mjs" "x")
file(WRITE "${WORK_DIR}/copied/index.html" "x")
expect_refusal(copied_package "webfront_embed_directory(app \"${WORK_DIR}/copied\" PACKAGES store)"
    "serves '@webfront/store/index.mjs' from .*js/store/index.mjs, and .*/copied/@webfront/store/index.mjs is there too")
add_case("add_library(copied INTERFACE)
add_library(packaged INTERFACE)")
expect_success(copied_excluded "webfront_embed_directory(copied \"${WORK_DIR}/copied\" EXCLUDE \"^@webfront/store/\" PACKAGES store)")
expect_success(packaged "webfront_embed_directory(packaged \"${ui}\" EXCLUDE \"(^|/)[.]\" PACKAGES store regions store)")

# A ';' in a name would split the list of the glob into paths that do not exist, which the build would then miss: each
# position of the semicolon (inside, at either end, in a folder name) and the directory itself are refused at configure.
foreach(case "inside|a;b.txt" "end|sub/end;" "start|sub/;start.txt" "folder|x;y/z.txt")
    string(REPLACE "|" ";" case "${case}")
    list(GET case 0 label)
    list(SUBLIST case 1 -1 parts)
    list(JOIN parts ";" relative)
    set(semicolon "${WORK_DIR}/semicolon-${label}")
    get_filename_component(parent "${semicolon}/${relative}" DIRECTORY)
    file(MAKE_DIRECTORY "${parent}")
    file(WRITE "${semicolon}/index.html" "x")
    file(WRITE "${semicolon}/${relative}" "x")
    expect_refusal(semicolon_${label} "webfront_embed_directory(app \"${semicolon}\")" "cannot serve a file whose path holds ';'.*EXCLUDE")
endforeach()
set(semicolon_directory "${WORK_DIR}/semi;colon")
file(MAKE_DIRECTORY "${semicolon_directory}")
file(WRITE "${semicolon_directory}/index.html" "x")
expect_refusal(semicolon_directory "webfront_embed_directory(app \"${semicolon_directory}\")" "cannot embed a directory whose path holds ';'")

# A C++ keyword or a reserved identifier would configure, then the generated header would not compile.
foreach(class class final Asset0 Asset12 A__b open)
    expect_refusal(class_${class} "webfront_embed_directory(app \"${ui}\" CLASS ${class})" "CLASS cannot be '${class}'")
endforeach()
foreach(namespace and app::int std::module app::__detail _App::ui)
    string(MAKE_C_IDENTIFIER "${namespace}" label)
    expect_refusal(namespace_${label} "webfront_embed_directory(app \"${ui}\" NAMESPACE ${namespace})" "NAMESPACE cannot hold '")
endforeach()

# A name WebFront declares under webfront (fs::File, fs::Multi, the fs::detail namespace) would be defined twice; in the
# application's own namespace it is free.
expect_refusal(webfront_file "webfront_embed_directory(app \"${ui}\" CLASS File)" "webfront::fs::File meets a name WebFront declares")
expect_refusal(webfront_multi "webfront_embed_directory(app \"${ui}\" CLASS Multi NAMESPACE webfront::fs)" "meets a name WebFront declares")
expect_refusal(webfront_detail "webfront_embed_directory(app \"${ui}\" CLASS detail)" "meets a name WebFront declares")
expect_refusal(webfront_namespace "webfront_embed_directory(app \"${ui}\" CLASS UI NAMESPACE webfront::fs::File)" "meets a name WebFront declares")
add_case("add_library(own_namespace INTERFACE)")
expect_success(own_namespace "webfront_embed_directory(own_namespace \"${ui}\" CLASS File NAMESPACE app)")

# Two targets whose names MAKE_C_IDENTIFIER makes equal (my-app, my_app) embed the same class side by side, each in a
# directory and with a generator of its own.
add_case("add_library(my-app INTERFACE)
add_library(my_app INTERFACE)")
expect_success(similar_dashed "webfront_embed_directory(my-app \"${ui}\" CLASS UI NAMESPACE app)")
expect_success(similar_underscored "webfront_embed_directory(my_app \"${ui}\" CLASS UI NAMESPACE app)")
add_case("foreach(target my-app my_app)
    get_target_property(includes \${target} INTERFACE_INCLUDE_DIRECTORIES)
    get_target_property(dependencies \${target} MANUALLY_ADDED_DEPENDENCIES)
    message(STATUS \"\${target}: \${includes} \${dependencies}\")
endforeach()")

# The directory's path is not a glob pattern: ui[1] must not embed nothing, nor the sibling ui1 that [1] matches, and a
# parent with * and ? must not widen the search. Every case lists the files of the directory it names.
# Windows forbids * and ? in a name: there the parent keeps its brackets only.
set(parent_case "parent|pa[r]e*n?t/ui")
if(CMAKE_HOST_WIN32)
    set(parent_case "parent|pa[r]ent/ui")
endif()
set(patterned_cases "")
foreach(case "brackets|ui[1]" "${parent_case}" "nested|ui[[a]b]")
    string(REPLACE "|" ";" case "${case}")
    list(GET case 0 label)
    list(GET case 1 relative)
    set(patterned "${WORK_DIR}/glob-${label}/${relative}")
    file(MAKE_DIRECTORY "${patterned}/sub")
    file(WRITE "${patterned}/index.html" "x")
    file(WRITE "${patterned}/sub/app.js" "x")
    # Decoys that the path, read as a pattern, would match.
    file(MAKE_DIRECTORY "${WORK_DIR}/glob-${label}/ui1" "${WORK_DIR}/glob-${label}/parent/ui")
    file(WRITE "${WORK_DIR}/glob-${label}/ui1/decoy.txt" "x")
    file(WRITE "${WORK_DIR}/glob-${label}/parent/ui/decoy.txt" "x")
    add_case("add_library(glob_${label} INTERFACE)")
    expect_success(glob_${label} "webfront_embed_directory(glob_${label} \"${patterned}\")")
    list(APPEND patterned_cases ${label})
endforeach()

# An unpaired bracket in the directory's path would make CMake join the paths of its files into one.
foreach(case "closing|ui]x" "opening|ui[x" "parent|p[a/ui")
    string(REPLACE "|" ";" case "${case}")
    list(GET case 0 label)
    list(GET case 1 relative)
    set(unpaired "${WORK_DIR}/unpaired-${label}/${relative}")
    file(MAKE_DIRECTORY "${unpaired}/sub")
    file(WRITE "${unpaired}/index.html" "x")
    file(WRITE "${unpaired}/sub/app.js" "x")
    expect_refusal(unpaired_${label} "webfront_embed_directory(app \"${unpaired}\")" "unpaired '\\[' or '\\]'")
endforeach()

# A directory with nothing to embed (empty, or every file excluded) is a mistake: the provider would serve nothing.
file(MAKE_DIRECTORY "${WORK_DIR}/nothing")
expect_refusal(empty_directory "webfront_embed_directory(app \"${WORK_DIR}/nothing\")" "no file to embed in .*/nothing")
expect_refusal(all_excluded "webfront_embed_directory(app \"${ui}\" EXCLUDE \".\")" "no file to embed in .*/ui")

# The project has one target of each case that embeds; `app` is an INTERFACE library, also reachable as other::app.
file(WRITE "${project}/CMakeLists.txt" "cmake_minimum_required(VERSION 3.31)
project(EmbedDirectoryArguments LANGUAGES NONE)
# Loaded in a scope of its own, as add_subdirectory(WebFront) does: the function must not need a variable of that scope.
function(load_webfront)
    include(\"${ROOT}/cmake/WebFrontEmbedDirectory.cmake\")
endfunction()
load_webfront()
set_property(GLOBAL PROPERTY WEBFRONT_EMBED_DIRECTORY_COLLECT_REFUSALS ON)
add_library(app INTERFACE)
add_library(other::app ALIAS app)
${body}")
# The collection is the test's: one refused call, outside it, must stop a configuration.
file(WRITE "${WORK_DIR}/fatal/CMakeLists.txt" "cmake_minimum_required(VERSION 3.31)
project(EmbedDirectoryRefusal LANGUAGES NONE)
include(\"${ROOT}/cmake/WebFrontEmbedDirectory.cmake\")
webfront_embed_directory(nothing \"${ui}\")
message(STATUS \"still configuring\")
")

# The projects have no language: a generator that does not look for a compiler or a Visual Studio instance configures them
# faster. Ninja is a requirement of the tests; without it the default generator stays.
find_program(ninja NAMES ninja)
set(generator)
if(ninja)
    set(generator -G Ninja)
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" ${generator} -S "${WORK_DIR}/fatal" -B "${WORK_DIR}/fatal/build"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(result EQUAL 0 OR output MATCHES "still configuring" OR NOT error MATCHES "nothing is not a target")
    message(FATAL_ERROR "A refused call must stop the configuration:\n${output}${error}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" ${generator} -S "${project}" -B "${build}"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "The configuration of the cases failed:\n${output}${error}")
endif()
set(configured "${output}")
message("${configured}")

if(NOT output MATCHES "includes=${build}/webfront_embed/app\n" OR NOT output MATCHES "dependencies=webfront_embed_app_EmbeddedDirectory\n")
    message(FATAL_ERROR "accepted: the target must include the generated directory and depend on its generation:\n${output}")
endif()
set(manifest "${build}/webfront_embed/app.EmbeddedDirectory.files")
file(READ "${manifest}" listed)
set(expected "@a@ b+~.svg\nempty.css\nindex.html\nsub/deeper/forty-one.txt\nsub/hello.js\n")
if(NOT listed STREQUAL expected)
    message(FATAL_ERROR "accepted: the manifest must list the kept files, sorted:\n${listed}\nexpected:\n${expected}")
endif()
# The renderer, as the build runs it.
set(header "${build}/webfront_embed/app/EmbeddedDirectory.hpp")
execute_process(COMMAND "${CMAKE_COMMAND}" "-DDIRECTORY=${ui}" "-DMANIFEST=${manifest}" -DCLASS=EmbeddedDirectory
    -DNAMESPACE=webfront::fs "-DOUTPUT=${header}" -P "${ROOT}/cmake/WebFrontEmbedDirectoryRender.cmake"
    RESULT_VARIABLE result OUTPUT_VARIABLE output ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "The renderer failed:\n${output}${error}")
endif()
file(READ "${header}" rendered)
foreach(fragment
        "namespace webfront::fs {"
        "class EmbeddedDirectory {"
        "explicit EmbeddedDirectory(::std::filesystem::path) { }"
        "if (name == \"@a@ b+~.svg\")\n            return ::webfront::fs::File{Asset0{}};"
        "if (name == \"sub/hello.js\")\n            return ::webfront::fs::File{Asset4{}};"
        "struct Asset1 {  // empty.css\n        static constexpr ::std::size_t dataSize{0};\n        static constexpr ::std::array<::std::uint64_t, 0> data{};"
        "struct Asset4 {  // sub/hello.js\n        static constexpr ::std::size_t dataSize{5};\n        static constexpr ::std::array<::std::uint64_t, 1> data{\n            0x68656c6c6f000000\n        };"
        "dataSize{41};\n        static constexpr ::std::array<::std::uint64_t, 6> data{\n            0x3031323334353637, 0x3839303132333435, 0x3637383930313233, 0x3435363738393031, 0x3233343536373839,\n            0x3000000000000000\n        };")
    string(FIND "${rendered}" "${fragment}" at)
    if(at EQUAL -1)
        message(FATAL_ERROR "The header lacks:\n${fragment}\n--- header ---\n${rendered}")
    endif()
endforeach()
if(rendered MATCHES "DS_Store|HEAD|notes[.]md|Asset5")
    message(FATAL_ERROR "The header embeds an excluded file:\n${rendered}")
endif()
string(FIND "${rendered}" "${WORK_DIR}" at)
if(NOT at EQUAL -1)
    message(FATAL_ERROR "The header names the directory by its absolute path:\n${rendered}")
endif()
message(STATUS "accepted: manifest and header as expected")

# With packages: their lines name the files of js/, the licence once, and the renderer reads them there.
file(READ "${build}/webfront_embed/packaged.EmbeddedDirectory.files" listed)
set(expected "@a@ b+~.svg\n@webfront/LICENSE|store/LICENSE\n@webfront/regions/index.mjs|regions/index.mjs\n@webfront/store/index.mjs|store/index.mjs\nempty.css\n")
string(FIND "${listed}" "${expected}" at)
if(NOT at EQUAL 0)
    message(FATAL_ERROR "packaged: the manifest must list each package once, beside the files:\n${listed}\nexpected first:\n${expected}")
endif()
execute_process(COMMAND "${CMAKE_COMMAND}" "-DDIRECTORY=${ui}" "-DMANIFEST=${build}/webfront_embed/packaged.EmbeddedDirectory.files"
    -DCLASS=UI -DNAMESPACE=app "-DPACKAGES=${ROOT}/js" "-DOUTPUT=${WORK_DIR}/packaged.hpp" -P "${ROOT}/cmake/WebFrontEmbedDirectoryRender.cmake"
    RESULT_VARIABLE result ERROR_VARIABLE error)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "The renderer failed with packages:\n${error}")
endif()
file(READ "${WORK_DIR}/packaged.hpp" rendered)
file(SIZE "${ROOT}/js/regions/index.mjs" size)
if(NOT rendered MATCHES "name == \"@webfront/regions/index.mjs\"" OR NOT rendered MATCHES "// @webfront/regions/index.mjs\n        static constexpr ::std::size_t dataSize{${size}};" OR rendered MATCHES "[|]")
    message(FATAL_ERROR "packaged: the header must serve the file of the package")
endif()
message(STATUS "packaged: the files of WebFront beside those of the directory")

# The two parts a compiled target takes (#1227): the header names the files and never changes with what they hold; the bytes
# are in a source file that includes nothing of WebFront; the same directory elsewhere renders the same two files.
function(render_part part from out)
    set(output "${WORK_DIR}/parts/${part}.${out}")
    execute_process(COMMAND "${CMAKE_COMMAND}" "-DDIRECTORY=${from}" "-DMANIFEST=${manifest}" -DCLASS=UI -DNAMESPACE=app::ui
        "-DOUTPUT=${output}" -DPART=${part} -P "${ROOT}/cmake/WebFrontEmbedDirectoryRender.cmake"
        RESULT_VARIABLE result ERROR_VARIABLE error)
    if(NOT result EQUAL 0)
        message(FATAL_ERROR "The renderer failed (${part}):\n${error}")
    endif()
    file(READ "${output}" text)
    string(FIND "${text}" "${WORK_DIR}" at)
    if(NOT at EQUAL -1)
        message(FATAL_ERROR "The ${part} names the directory by its absolute path:\n${text}")
    endif()
    set(${out} "${text}" PARENT_SCOPE)
endfunction()
file(MAKE_DIRECTORY "${WORK_DIR}/parts" "${WORK_DIR}/elsewhere")
file(COPY "${ui}" DESTINATION "${WORK_DIR}/elsewhere")
foreach(part header contents)
    render_part(${part} "${ui}" here)
    render_part(${part} "${WORK_DIR}/elsewhere/ui" there)
    if(NOT here STREQUAL there)
        message(FATAL_ERROR "The ${part} differs from one checkout to the other:\n${here}\n---\n${there}")
    endif()
    file(WRITE "${WORK_DIR}/elsewhere/ui/sub/hello.js" "goodbye")
    render_part(${part} "${WORK_DIR}/elsewhere/ui" changed)
    file(WRITE "${WORK_DIR}/elsewhere/ui/sub/hello.js" "hello")
    if((part STREQUAL "header" AND NOT here STREQUAL changed) OR (part STREQUAL "contents" AND here STREQUAL changed))
        message(FATAL_ERROR "Only the contents may follow what a file holds (${part}):\n${changed}")
    endif()
endforeach()
file(READ "${WORK_DIR}/parts/header.here" rendered)
if(rendered MATCHES "0x" OR NOT rendered MATCHES "if \\(name == \"sub/hello.js\"\\)\n            return file\\(4\\);")
    message(FATAL_ERROR "The header must name each file and hold no byte:\n${rendered}")
endif()
file(READ "${WORK_DIR}/parts/contents.here" rendered)
if(rendered MATCHES "webfront/" OR NOT rendered MATCHES "0x68656c6c6f000000" OR NOT rendered MATCHES "{asset4, 1, 5}," OR NOT rendered MATCHES "{nullptr, 0, 0},  // empty.css")
    message(FATAL_ERROR "The contents must hold the bytes and include nothing of WebFront:\n${rendered}")
endif()
message(STATUS "parts: the same in two checkouts, and only the contents follow the files")


string(REGEX MATCH "my-app: ([^ ]+) ([^\n]+)\n" dashed "${configured}")
set(dashed_dirs "${CMAKE_MATCH_1}")
set(dashed_generator "${CMAKE_MATCH_2}")
string(REGEX MATCH "my_app: ([^ ]+) ([^\n]+)\n" underscored "${configured}")
set(underscored_dirs "${CMAKE_MATCH_1}")
set(underscored_generator "${CMAKE_MATCH_2}")
if(NOT dashed OR NOT underscored OR dashed_dirs STREQUAL underscored_dirs OR dashed_generator STREQUAL underscored_generator
        OR NOT underscored_dirs MATCHES "/webfront_embed/my_app$" OR NOT dashed_dirs MATCHES "/webfront_embed/my_app_[0-9a-f]+$")
    message(FATAL_ERROR "similar_targets: each target needs its own directory and generator:\n${configured}")
endif()
message(STATUS "similar_targets: ${dashed_generator} and ${underscored_generator}")

foreach(label IN LISTS patterned_cases)
    # The directory of a target that is a C identifier keeps its name.
    file(READ "${build}/webfront_embed/glob_${label}.EmbeddedDirectory.files" listed)
    if(NOT listed STREQUAL "index.html\nsub/app.js\n")
        message(FATAL_ERROR "glob_${label}: must embed its own two files, not:\n${listed}")
    endif()
    message(STATUS "glob_${label}: its own files")
endforeach()
