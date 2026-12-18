// The browser packages the environment itself provides to a project that has not locked them: the page side of a WebFront
// feature that no registry serves, in the version that goes with this environment. scripts/build.mjs puts their files here
// as the define __WEBFRONT_BUILTINS__ ({name: {file: text}}); without it, as in the specs that load these sources, none.
const sources = typeof __WEBFRONT_BUILTINS__ === 'object' ? __WEBFRONT_BUILTINS__ : {};
const prefix = 'webfront-builtin:';
const encoder = new TextEncoder();

/** The lock with a root for each built-in package the project has not locked; a locked one of that name wins. */
export function withBuiltins(lock, provided = sources) {
    const missing = Object.keys(provided).filter(name => !Object.hasOwn(lock?.roots ?? {}, name));
    if (!missing.length) return lock;
    const roots = {...lock?.roots}, packages = {...lock?.packages}, builtins = {...lock?.builtins};
    for (const name of missing) {
        const id = prefix + name.replace('/', '+');  // an id is the first segment of a package path (resolve.mjs)
        const manifest = JSON.parse(provided[name]['package.json']);
        packages[id] = {name, version: manifest.version, manifest, files: Object.keys(provided[name]), dependencies: {}, key: id};
        roots[name] = {id};
        builtins[id] = provided[name];
    }
    return {...lock, roots, packages, builtins};
}

/** The bytes of a file of a built-in package of a lock from withBuiltins; undefined for any other package. */
export function builtinFile(lock, id, path) {
    const files = lock?.builtins?.[id];
    return files && Object.hasOwn(files, path) ? encoder.encode(files[path]) : undefined;
}
