# Copies files, or a directory, of CEF beside an executable, one build step at a time per destination: two targets that build into
# one directory otherwise copy there together, and one of them fails ("Error copying directory ... locales", #1073). Windows.
#   cmake -DSOURCE=<dir> -DDESTINATION=<dir> -DLOCKS=<dir> [-DFILES=<name>,<name>] -P CEFCopy.cmake
# Without FILES, the content of SOURCE is copied. No "|" between the names: the nested cmd of a link step takes it for a pipe. The
# locks are kept out of DESTINATION, which an application may ship.
cmake_minimum_required(VERSION 3.31)
foreach(argument SOURCE DESTINATION LOCKS)
    if(NOT ${argument})
        message(FATAL_ERROR "${argument} must be supplied")
    endif()
endforeach()
string(MD5 key "${DESTINATION}")
file(LOCK "${LOCKS}/webfront-cef-${key}.lock" GUARD PROCESS TIMEOUT 300)
file(MAKE_DIRECTORY "${DESTINATION}")
if(FILES)
    string(REPLACE "," ";" FILES "${FILES}")
    foreach(name IN LISTS FILES)
        file(COPY_FILE "${SOURCE}/${name}" "${DESTINATION}/${name}" ONLY_IF_DIFFERENT)
    endforeach()
else()
    file(COPY "${SOURCE}/" DESTINATION "${DESTINATION}")
endif()
