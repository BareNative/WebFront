# Completes the project of the store starter journey (#767): the entry, the provider and the spec in the manifest that
# wf init and wf install wrote, then the files the starter does not bring (tsconfig.json for wf check, the spec).
# Usage: cmake -DSOURCE=<test/fixtures/journey-store> -DPROJECT=<project directory> -P PrepareStoreStarter.cmake
set(manifest_path "${PROJECT}/webfront.project.json")
if(NOT EXISTS "${manifest_path}")
    message(FATAL_ERROR "wf init has not created ${manifest_path}")
endif()
file(READ "${manifest_path}" manifest)
# wf init declared the accessibility spec of the starter. It runs first: the module of the interface is evaluated once,
# and that spec needs it in its own root.
string(JSON declared GET "${manifest}" test specs 0)
if(NOT declared STREQUAL "ui/accessibility.spec.mjs")
    message(FATAL_ERROR "wf init must declare the accessibility spec of the store starter, not ${declared}")
endif()
string(JSON manifest SET "${manifest}" entries "{\"main\": \"ui/main.ts\"}")
string(JSON manifest SET "${manifest}" providers "{\"AppUI\": {\"entry\": \"main\", \"output\": \"generated/AppUI.hpp\"}}")
string(JSON manifest SET "${manifest}" test "{\"specs\": [\"ui/accessibility.spec.mjs\", \"tests/store.spec.js\"]}")
file(WRITE "${manifest_path}" "${manifest}\n")
file(COPY "${SOURCE}/" DESTINATION "${PROJECT}")
