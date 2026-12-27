# The units that .github/scripts/msvc-analysis-units.cmake analyzes: those that include what a pull request changed, compiled
# with the warnings of the project, each written as an analysis that generates no code (#1273). Nothing is compiled.
#   cmake -DROOT=<checkout> -DWORK_DIR=<scratch directory> -P test/cmake/CheckMsvcAnalysisUnits.cmake
cmake_minimum_required(VERSION 3.31)

if(NOT ROOT OR NOT WORK_DIR)
    message(FATAL_ERROR "ROOT and WORK_DIR are required")
endif()
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

set(database "[]")
set(dependencies "")
set(index 0)
# A unit of the fake build: its name, its warnings, then the files of the repository it includes.
macro(add_unit name warnings)
    # CMake quotes the object of a path with spaces: one unit is written that way, escaped for the JSON below.
    set(quote "")
    if("${name}" STREQUAL "Pty")
        set(quote "\\\"")
    endif()
    set(command "cl.exe /nologo /TP ${warnings} /WX /Fo${quote}obj/${name}.obj${quote} /Fdobj/ /FS -c ${ROOT}/test/web/${name}.cpp")
    set(entry "{}")
    string(JSON entry SET "${entry}" directory "\"${WORK_DIR}\"")
    string(JSON entry SET "${entry}" command "\"${command}\"")
    string(JSON entry SET "${entry}" file "\"${ROOT}/test/web/${name}.cpp\"")
    string(JSON database SET "${database}" ${index} "${entry}")
    math(EXPR index "${index} + 1")
    string(APPEND dependencies "obj/${name}.obj: #deps 1, deps mtime 1 (VALID)\n")
    foreach(included ${ARGN})
        string(APPEND dependencies "    ${ROOT}/${included}\n")
    endforeach()
    string(APPEND dependencies "\n")
endmacro()

add_unit(Surface /w14242 include/webfront/frontend/WebView2Surface.hpp include/webfront/WebFront.hpp)
add_unit(Pty /w14242 include/webfront/components/pty/Unix.hpp)
add_unit(Plain /w14242 include/webfront/WebFront.hpp)
add_unit(Dependency /W0 include/webfront/frontend/WebView2Surface.hpp)
file(WRITE "${WORK_DIR}/compile_commands.json" "${database}")
file(WRITE "${WORK_DIR}/deps.txt" "${dependencies}")

# Expects the analysis of these units, and of no other, for this list of changed files.
function(expect_units expected)
    list(JOIN ARGN "\n" content)
    file(WRITE "${WORK_DIR}/changed.txt" "${content}\n")
    execute_process(COMMAND "${CMAKE_COMMAND}" -DBUILD_DIR=${WORK_DIR} -DCHANGED_FILES=${WORK_DIR}/changed.txt
            -DDEPENDENCIES=${WORK_DIR}/deps.txt -DPLAN_ONLY=ON -P "${ROOT}/.github/scripts/msvc-analysis-units.cmake"
        RESULT_VARIABLE status OUTPUT_VARIABLE output ERROR_VARIABLE errors)
    if(NOT status EQUAL 0)
        message(FATAL_ERROR "${ARGN}: the script failed (${status})\n${output}${errors}")
    endif()
    file(READ "${WORK_DIR}/msvc-analysis/build.ninja" plan)
    foreach(name Surface Pty Plain Dependency)
        set(planned FALSE)
        if(plan MATCHES "/test/web/${name}\\.cpp")
            set(planned TRUE)
        endif()
        set(wanted FALSE)
        if(name IN_LIST expected)
            set(wanted TRUE)
        endif()
        if(NOT planned STREQUAL wanted)
            message(FATAL_ERROR "${ARGN}: unit ${name}, planned ${planned}, wanted ${wanted}\n${plan}")
        endif()
    endforeach()
    if(expected AND NOT plan MATCHES "/analyze:only")
        message(FATAL_ERROR "${ARGN}: the units are compiled, not only analyzed\n${plan}")
    endif()
    set(last_output "${output}${errors}" PARENT_SCOPE)
endfunction()

expect_units("Surface" include/webfront/frontend/WebView2Surface.hpp)
# Only the Windows code counts: a changed central header beside it does not bring its units.
expect_units("Surface" include/webfront/WebFront.hpp include/webfront/frontend/WebView2Surface.hpp)
expect_units("Pty" include/webfront/components/pty/Unix.hpp)
# What is not C++ brings every unit that includes Windows code.
expect_units("Surface;Pty" cmake/CompilerWarnings.cmake)
expect_units("Surface;Pty" include/webfront/frontend/WebView2Surface.hpp cmake/CompilerWarnings.cmake)
# A changed source is its own unit, whatever Ninja recorded as its dependencies.
expect_units("" test/web/WindowsNothing.cpp)
if(NOT last_output MATCHES "no unit of this build compiles test/web/windowsnothing\\.cpp")
    message(FATAL_ERROR "A changed file that no unit compiles is not named:\n${last_output}")
endif()
