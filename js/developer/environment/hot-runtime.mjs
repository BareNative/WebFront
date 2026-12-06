// Module registry of a preview that `wf dev` updates in place (import.meta.hot and React Fast Refresh); never embedded.
// A project module is a factory; a package is a lazy value of the vendor bundle. An update re-runs the changed modules up
// to those that accept it, and answers {applied: false, reason} when none does: the page is then reloaded.

/**
 * `refresh` is react-refresh/runtime (or absent), `url` what import.meta.url gives and `invalidate` what
 * import.meta.hot.invalidate() does outside an update.
 */
export function createHotRuntime({refresh, url = '', invalidate = () => {}} = {}) {
    const definitions = new Map(), cache = new Map(), vendors = new Map(), loadedVendors = new Map();
    const left = new Map();  // what dispose() kept for the next version of a module
    let entry;
    let updating = null;  // the reason to reload that an invalidate() gave during an update

    function vendorValue(id) {
        if (!loadedVendors.has(id)) loadedVendors.set(id, vendors.get(id)());
        return loadedVendors.get(id);
    }
    function requireFrom(importer, specifier) {
        const deps = definitions.get(importer).deps;
        if (!Object.hasOwn(deps, specifier)) throw new Error(`${importer} cannot import ${specifier} in a hot preview`);
        const id = deps[specifier];
        if (id === null) return {};  // a stylesheet, or what the "browser" field hides
        if (vendors.has(id)) return vendorValue(id);
        const record = load(id);
        record.importers.add(importer);
        return record.module.exports;
    }
    function load(id) {
        let record = cache.get(id);
        if (record) return record;
        const definition = definitions.get(id);
        if (!definition) throw new Error(`Unknown module ${id}`);
        record = {module: {exports: {}}, importers: new Set(), disposers: [], accepted: false, callbacks: [], data: left.get(id) ?? {}};
        left.delete(id);
        const own = record;
        const hot = Object.freeze({
            get data() { return own.data; },
            // Only a module accepting itself: accept() or accept(newExports => {}).
            accept(callback) {
                if (callback !== undefined && typeof callback !== 'function') return;
                own.accepted = true;
                if (callback) own.callbacks.push(callback);
            },
            dispose(callback) { own.disposers.push(callback); },
            invalidate() {
                if (updating) updating.reason ??= `${id} refused the update`;
                else invalidate();
            },
        });
        cache.set(id, record);
        const register = (type, name) => refresh?.register(type, `${id} ${name}`);
        const signature = refresh ? refresh.createSignatureFunctionForTransform : () => type => type;
        try {
            definition.factory.call(record.module.exports, record.module, record.module.exports,
                specifier => requireFrom(id, specifier), hot, url, register, signature);
        } catch (error) {
            cache.delete(id);
            throw error;
        }
        return record;
    }
    // The export names of a module whose exports are all React components, which Fast Refresh can replace; else null.
    function componentExports(exports) {
        if (!refresh || exports === null || typeof exports !== 'object') return null;
        const names = Object.keys(exports).filter(name => name !== '__esModule').sort();
        return names.length && names.every(name => refresh.isLikelyComponentType(exports[name])) ? names.join() : null;
    }

    function plan(changed) {
        const affected = new Set(), boundaries = new Map(), queue = changed.filter(id => cache.has(id));
        for (let index = 0; index < queue.length; ++index) {
            const id = queue[index];
            if (affected.has(id)) continue;
            affected.add(id);
            const record = cache.get(id);
            const components = componentExports(record.module.exports);
            if (record.accepted || components !== null) boundaries.set(id, {record, components});
            // The entry is also run by the page itself: whatever imports it back, nothing can run it again.
            else if (id === entry || !record.importers.size) return {reason: `${id} does not accept updates`};
            else queue.push(...record.importers);
        }
        // Every affected module must be run again by a boundary: a cycle that reaches none would change nothing.
        const reached = new Set(boundaries.keys());
        for (let size = -1; size !== reached.size;) {
            size = reached.size;
            for (const id of affected) if ([...cache.get(id).importers].some(importer => reached.has(importer))) reached.add(id);
        }
        const lost = [...affected].find(id => !reached.has(id));
        return lost === undefined ? {affected, boundaries} : {reason: `${lost} is in an import cycle that accepts no update`};
    }

    function apply(changed) {
        const {affected, boundaries, reason} = plan(changed);
        if (reason) return {applied: false, reason};
        const kept = new Map();
        for (const id of affected) {
            const record = cache.get(id), data = {};
            for (const dispose of record.disposers) dispose(data);
            left.set(id, data);
            kept.set(id, [...record.importers].filter(importer => !affected.has(importer)));
            cache.delete(id);
        }
        for (const record of cache.values()) for (const id of affected) record.importers.delete(id);
        for (const [id, {record: former, components}] of boundaries) {
            const record = load(id);
            for (const importer of kept.get(id)) record.importers.add(importer);
            if (former.accepted) for (const callback of former.callbacks) callback(record.module.exports);
            else if (componentExports(record.module.exports) !== components)
                return {applied: false, reason: `${id} no longer exports the same components only`};
        }
        // A module that only the former versions imported is loaded again by whoever imports it next.
        refresh?.performReactRefresh();
        return {applied: true};
    }

    return {
        /** Declares or replaces a project module; `deps` gives the module id of each specifier it imports. */
        define(id, deps, factory) { definitions.set(id, {deps, factory}); },
        /** Declares a package entry the project imports. */
        vendor(id, load) { vendors.set(id, load); },
        start(id) {
            entry = id;
            load(id);
        },
        /** Applies the new definitions of `changed`; the result is also kept in `last`, with its revision. */
        update(changed, revision) {
            updating = {};
            let result;
            try { result = apply(changed); }
            catch (error) { result = {applied: false, reason: String(error?.message ?? error)}; }
            if (updating.reason) result = {applied: false, reason: updating.reason};
            updating = null;
            this.last = {revision, ...result};
            return this.last;
        },
        last: null,
    };
}
