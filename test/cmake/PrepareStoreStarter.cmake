# Completes the project of the store starter journey (#767): the entry, the provider and the spec in the manifest that
# wf init and wf install wrote, then the files the starter does not bring (tsconfig.json for wf check, the spec).
# Usage: cmake -DSOURCE=<test/fixtures/journey-store> -DPROJECT=<project directory> -P PrepareStoreStarter.cmake
set(manifest_path "${PROJECT}/webfront.project.json")
if(NOT EXISTS "${manifest_path}")
    message(FATAL_ERROR "wf init has not created ${manifest_path}")
endif()
file(READ "${manifest_path}" manifest)
string(JSON manifest SET "${manifest}" entries "{\"main\": \"ui/main.ts\"}")
string(JSON manifest SET "${manifest}" providers "{\"AppUI\": {\"entry\": \"main\", \"output\": \"generated/AppUI.hpp\"}}")
string(JSON manifest SET "${manifest}" test "{\"specs\": [\"tests/store.spec.js\"]}")
file(WRITE "${manifest_path}" "${manifest}\n")
file(COPY "${SOURCE}/" DESTINATION "${PROJECT}")
