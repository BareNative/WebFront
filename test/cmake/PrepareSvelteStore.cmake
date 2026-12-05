# Lists the spec of the Svelte adapter of @webfront/store (#767) in the manifest that wf init and wf install wrote, and
# copies it. Usage: cmake -DSOURCE=<test/fixtures/journey-svelte> -DPROJECT=<project directory> -P PrepareSvelteStore.cmake
set(manifest_path "${PROJECT}/webfront.project.json")
if(NOT EXISTS "${manifest_path}")
    message(FATAL_ERROR "wf init has not created ${manifest_path}")
endif()
file(READ "${manifest_path}" manifest)
string(JSON manifest SET "${manifest}" test "{\"specs\": [\"tests/svelte.spec.js\"]}")
file(WRITE "${manifest_path}" "${manifest}\n")
file(COPY "${SOURCE}/" DESTINATION "${PROJECT}")
