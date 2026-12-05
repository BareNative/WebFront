// The browser side of webfront::store::Store, independent of any UI library.

function reportFailure(message, error) {
    try { console.error(message, error); }
    catch { /* Diagnostics must not interrupt another consumer. */ }
}

/** A cached snapshot, replaced once per C++ message. Treat bridge arrays as immutable values. */
export function createStore(name, initialSnapshot, {target = globalThis} = {}) {
    if (!/^[A-Za-z0-9_-]+$/.test(name)) throw new TypeError('Invalid store name');
    // The namespace keeps the name it had when React was the only consumer: it is the one C++ sends to.
    const registry = target.webfrontReactStores ??= Object.create(null);
    if (Object.hasOwn(registry, name)) throw new Error('Store name already installed');
    let snapshot = initialSnapshot, disposed = false;
    const listeners = new Set();
    const receive = value => {
        if (Object.is(snapshot, value)) return;
        snapshot = value;
        for (const listener of [...listeners]) {
            try { listener(); }
            catch (error) { reportFailure('WebFront store subscriber failed', error); }
        }
    };
    registry[name] = receive;
    const get = () => snapshot;
    const subscribe = listener => {
        if (disposed) throw new Error('Store disposed');
        listeners.add(listener);
        return () => listeners.delete(listener);
    };
    return {
        get,
        getSnapshot: get,
        subscribe,
        // The contract of a Svelte store and of an observable (Solid's from()): the value at once, then each change.
        readable: Object.freeze({
            subscribe(run) {
                const off = subscribe(() => run(snapshot));
                try { run(snapshot); }
                catch (error) { off(); throw error; }
                return off;
            },
        }),
        dispose() {
            disposed = true;
            listeners.clear();
            if (registry[name] === receive) delete registry[name];
        },
    };
}
