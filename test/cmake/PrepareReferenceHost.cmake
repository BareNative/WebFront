# Gives wf a copy of the reference host of the MCP Apps SDK (test/web/reference-host-sources.json, downloaded at configure
# time) to build, with the few changes the recipe needs. Each change must apply to the pinned sources exactly as counted.
# Usage: cmake -DSOURCE=<test/web/reference-host> -DUPSTREAM=<downloaded sources> -DPROJECT=<directory> -P PrepareReferenceHost.cmake
cmake_minimum_required(VERSION 3.31)
if(NOT SOURCE OR NOT UPSTREAM OR NOT PROJECT)
    message(FATAL_ERROR "SOURCE, UPSTREAM and PROJECT are required")
endif()
file(REMOVE_RECURSE "${PROJECT}")
file(COPY "${SOURCE}/webfront.project.json" DESTINATION "${PROJECT}")

# replace(<variable> <count> <text> <replacement>): fails unless <text> occurs <count> times.
function(replace variable count text replacement)
    set(remaining "${${variable}}")
    set(found 0)
    string(LENGTH "${text}" length)
    while(TRUE)
        string(FIND "${remaining}" "${text}" position)
        if(position EQUAL -1)
            break()
        endif()
        math(EXPR found "${found} + 1")
        math(EXPR position "${position} + ${length}")
        string(SUBSTRING "${remaining}" ${position} -1 remaining)
    endwhile()
    if(NOT found EQUAL count)
        message(FATAL_ERROR "The reference host changed: expected ${count} of '${text}', found ${found}")
    endif()
    string(REPLACE "${text}" "${replacement}" result "${${variable}}")
    set(${variable} "${result}" PARENT_SCOPE)
endfunction()

foreach(name IN ITEMS theme.ts host-styles.ts global.css index.module.css sandbox.ts)
    file(COPY "${UPSTREAM}/${name}" DESTINATION "${PROJECT}/host")
endforeach()

# wf build reads a style sheet as global CSS: the class names stay as written.
file(READ "${UPSTREAM}/index.tsx" index)
replace(index 1 "import styles from \"./index.module.css\";"
    "import \"./global.css\";\nimport \"./index.module.css\";\nconst styles = new Proxy({} as Record<string, string>, {get: (_, name) => String(name)});")
file(WRITE "${PROJECT}/host/index.tsx" "${index}")

file(READ "${UPSTREAM}/implementation.ts" implementation)
# The sandbox must be another origin than the host: the other loopback name of the same listener.
replace(implementation 1 "\"http://localhost:8081/sandbox.html\""
    "`http://\${window.location.hostname === \"localhost\" ? \"127.0.0.1\" : \"localhost\"}:\${window.location.port}/sandbox/index.html`")
# The reference host does not declare the MCP Apps extension, without which WebFront announces no view (ADR-030, section 5).
replace(implementation 2 "new Client(IMPLEMENTATION)"
    "new Client(IMPLEMENTATION, {capabilities: {extensions: {\"io.modelcontextprotocol/ui\": {mimeTypes: [RESOURCE_MIME_TYPE]}}}})")
file(WRITE "${PROJECT}/host/implementation.ts" "${implementation}")

file(READ "${UPSTREAM}/index.html" page)
replace(page 1 "<link rel=\"stylesheet\" href=\"/src/global.css\">" "<link rel=\"stylesheet\" href=\"app.css\">")
replace(page 1 "<script src=\"/src/index.tsx\" type=\"module\"></script>"
    "<script src=\"/WebFront.js\"></script>\n    <script src=\"app.js\" type=\"module\"></script>\n    <script src=\"/test/driver.js\" type=\"module\"></script>")
file(WRITE "${PROJECT}/pages/host.html" "${page}")

file(READ "${UPSTREAM}/sandbox.html" page)
replace(page 1 "<script type=\"module\" src=\"/src/sandbox.ts\"></script>"
    "<script src=\"/test/probe.js\"></script>\n    <script type=\"module\" src=\"app.js\"></script>")
file(WRITE "${PROJECT}/pages/sandbox.html" "${page}")
