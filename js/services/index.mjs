// Browser side of the optional WebFront system services (ADR-020). The package is installed with wf and bundled into
// the application; none of it belongs to the core's embedded resources. Each service has its C++ counterpart under
// include/webfront/services/, which the application registers; the other services are added here as they are delivered.

const windowPrefix = 'webfront.services.window.';
const windowEvents = 'webfrontWindowEvents';  // the function C++ calls, one per page

// A menu tree as the flat list of [depth, id, label, shortcut, flags] the bridge carries.
function menuEntries(items, depth = 0, entries = []) {
    if (!Array.isArray(items)) throw new TypeError('A menu is an array of items');
    for (const item of items) {
        const flags = (item.enabled === false ? 1 : 0) | (item.checkable || item.checked ? 2 : 0)
            | (item.checked ? 4 : 0) | (item.separator ? 8 : 0);
        entries.push([depth, String(item.id ?? ''), String(item.label ?? ''), String(item.shortcut ?? ''), flags]);
        if (item.items !== undefined) menuEntries(item.items, depth + 1, entries);
    }
    return entries;
}

/**
 * The window of the embedded view, served by webfront::services::Window. A page opened in another browser is rejected with
 * the code `window.notEmbedded`; what the toolkit cannot do, with `window.unsupported`. One instance per page.
 */
export function windowService({bridge = globalThis.webFront, target = globalThis} = {}) {
    if (!bridge) throw new TypeError('The WebFront bridge is not loaded');
    if (target[windowEvents]) throw new Error('The window service is already in use in this page');
    const call = (name, ...values) => bridge.cppFunction(windowPrefix + name)(...values);
    const list = entries => bridge.list ? bridge.list(entries) : entries;
    // For each source, the handler of the last accepted call followed by those of the calls not answered yet, in call
    // order: the last one is in force.
    const handlers = {application: [{handler: null}], tray: [{handler: null}]};
    let disposed = false;
    const live = () => {
        if (disposed) throw new Error('The window service is disposed');
    };
    const pending = new Map();
    // Numbered across the instances of a page: a late answer for a disposed one must not settle a call of the next.
    const nextRequest = () => (target.webfrontWindowRequests = ((target.webfrontWindowRequests ?? 0) % 0x7fffffff) + 1);
    const receive = (source, id, number) => {
        if (source === 'context') {
            const settle = pending.get(number);
            pending.delete(number);
            settle?.(id === '' ? null : id);
            return;
        }
        handlers[source]?.at(-1).handler?.(id);
    };
    target[windowEvents] = receive;

    // The handler is installed before the call, which a selection may precede the answer of. A refused call takes back its
    // own handler only, whatever other calls were made meanwhile.
    const install = async (source, handler, send) => {
        live();
        const calls = handlers[source], entry = {handler};
        calls.push(entry);
        try {
            await send();
        } catch (error) {
            const index = calls.indexOf(entry);
            if (index >= 0) calls.splice(index, 1);
            throw error;
        }
        const index = calls.indexOf(entry);
        if (index > 0) calls.splice(0, index);
    };

    // Every call of the page goes through the live check: after dispose() it rejects instead of reaching the window.
    const guarded = (...parts) => {
        try {
            live();
        } catch (error) {
            return Promise.reject(error);
        }
        return call(...parts);
    };

    return Object.freeze({
        features: async () => [...await guarded('features')],
        async placement() {
            const [positioned, x, y, width, height, maximized, fullscreen, minimized] = await guarded('placement');
            return {...(positioned ? {x, y} : {}), width, height, maximized, fullscreen, minimized};
        },
        move: (x, y) => guarded('move', x, y),
        resize: (width, height) => guarded('resize', width, height),
        maximize: (on = true) => guarded('maximize', on),
        fullscreen: (on = true) => guarded('fullscreen', on),
        minimize: () => guarded('minimize'),
        setAlwaysOnTop: (on = true) => guarded('alwaysOnTop', on),
        setMinimumSize: (width, height) => guarded('minimumSize', width, height),
        setMenu: (items, onSelect) => install('application', onSelect ?? null, () => call('setMenu', list(menuEntries(items)))),
        setTray: ({title = '', tooltip = '', menu = []}, onSelect) =>
            install('tray', onSelect ?? null, () => call('setTray', title, tooltip, list(menuEntries(menu)))),
        removeTray: () => install('tray', null, () => call('removeTray')),
        /** Resolves with the id of the chosen item, or null when the menu was dismissed. */
        contextMenu(items, x, y) {
            const number = nextRequest();
            return new Promise((resolve, reject) => {
                live();
                pending.set(number, resolve);
                Promise.resolve()
                    // Disposed before it was sent: already answered, and no menu must appear.
                    .then(() => disposed ? null : call('contextMenu', list(menuEntries(items)), Math.round(x), Math.round(y), number))
                    .catch(error => {
                        pending.delete(number);
                        reject(error);
                    });
            });
        },
        /** Chooses an item of a native menu ('application', 'context' or 'tray') as the user would. */
        activate: (source, id) => guarded('activate', source, id),
        dispose() {
            disposed = true;
            for (const settle of pending.values()) settle(null);
            pending.clear();
            for (const calls of Object.values(handlers)) calls.splice(0, calls.length, {handler: null});
            if (target[windowEvents] === receive) delete target[windowEvents];
        },
    });
}

/** The services of this package, by name. */
export const services = Object.freeze({window: windowService});

/** Proves that the package was installed, resolved and bundled: returns its own name. */
export function selfTest() {
    return '@webfront/services';
}
