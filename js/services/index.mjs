// Browser side of the optional WebFront system services (ADR-020). The package is installed with wf and bundled into
// the application; none of it belongs to the core's embedded resources. Each service has its C++ counterpart under
// include/webfront/services/, which the application registers; the other services are added here as they are delivered.

// What the page side expects of the C++ side of each service: the number that service answers to `contract`, raised on both
// sides when a function is added or changed.
const windowContract = 1;
const preferencesContract = 2;

// The calls of one service. The first one also asks the C++ side for its contract, once per page and service, and says on the
// console when the two do not go together: the page and the library then come from two versions of WebFront.
const compared = new WeakMap();
function caller(bridge, service, expected) {
    const compare = () => {
        const known = compared.get(bridge) ?? new Set();
        if (known.has(service)) return;
        compared.set(bridge, known.add(service));
        const warn = found => console.warn(`@webfront/services: the page expects contract ${expected} of webfront.services.${service}, `
            + `${found}. Take the package and the library from the same version of WebFront.`);
        bridge.cppFunction(`webfront.services.${service}.contract`)().then(found => {
            if (found !== expected) warn(`the application answers ${found}`);
        }, error => {
            if (error?.code === 'webfront.notFound') warn('the application has none: it does not construct this service, or its library is older');
        });
    };
    return (name, ...values) => {
        const answer = bridge.cppFunction(`webfront.services.${service}.${name}`)(...values);
        compare();
        return answer;
    };
}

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
    const call = caller(bridge, 'window', windowContract);
    const list = entries => bridge.list ? bridge.list(entries) : entries;
    // The handlers of each menu source, by generation. A generation is the number of the setMenu/setTray call that made the
    // menu; C++ gives it back with every selection, so a selection reaches the handler of the menu it was made in, whatever
    // calls are still unanswered. States of a generation: pending (sent, not answered), installed (its call was accepted:
    // the newest of them is the menu on the screen) or gone (refused, or superseded by a newer accepted call; its late
    // selections are dropped).
    const generations = {application: new Map(), tray: new Map(), global: new Map()};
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
        if (source === 'window') {
            // Each handler apart: one that throws is reported as an uncaught error (reportError) and the others are still told.
            for (const registration of [...closedHandlers]) {
                try {
                    registration.handler(id);
                } catch (error) {
                    if (typeof target.reportError === 'function') target.reportError(error);
                    else Promise.reject(error);
                }
            }
            return;
        }
        generations[source]?.get(number)?.(id);
    };
    // One registration per call of onWindowClosed, so that the same function given twice is told twice and stopped apart.
    const closedHandlers = new Set();
    let watching = null;
    // A reconnection is a new UI for C++, which knows nothing of the watch: it is asked again.
    // `watching` is the request of the current connection: the failure of an older one changes nothing.
    const watch = () => {
        const request = call('watchWindows');
        watching = request;
        request.catch(() => {
            if (watching === request) watching = null;
        });
        return request;
    };
    const forgetWatch = bridge.onReconnect?.(() => {
        watching = null;
        if (closedHandlers.size > 0 && !disposed) watch();
    });
    target[windowEvents] = receive;

    // The generation is registered before the call, which a selection may precede the answer of. A refused call forgets its
    // own generation only; an accepted one supersedes every older generation of its source.
    const install = async (source, handler, send) => {
        live();
        const known = generations[source], generation = nextRequest();
        known.set(generation, handler ?? (() => {}));
        try {
            await send(generation);
        } catch (error) {
            known.delete(generation);
            throw error;
        }
        for (const older of [...known.keys()]) if (older < generation) known.delete(older);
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
        /** The part of each screen windows may use, in the units of placement() and move(). */
        screens: async () => [...await guarded('screens')].map(([x, y, width, height]) => ({x, y, width, height})),
        title: async () => String(await guarded('title')),
        setTitle: title => guarded('setTitle', String(title)),
        /** Opens a page of the application in a window of its own, or brings the window already showing it to the front. */
        openWindow: (page, {title = '', width = 0, height = 0, rememberAs = '', satellite = false} = {}) =>
            guarded(satellite ? 'openSatellite' : 'openWindow', String(page), String(title), Math.round(width), Math.round(height), String(rememberAs)),
        /** Closes the window showing `page`; resolves with false when none is open. */
        closeWindow: async page => Boolean(await guarded('closeWindow', String(page))),
        /**
         * Calls `handler` with the page of each window opened with openWindow() or openSecondaryWindow() that closes from
         * now on, whoever closed it. Resolves with the function that stops it.
         */
        async onWindowClosed(handler) {
            live();
            const registration = {handler};
            closedHandlers.add(registration);
            // A request that fails because its connection was lost is followed by the one the reconnection made.
            for (;;) {
                const request = watching ?? watch();
                try {
                    await request;
                    break;
                } catch (error) {
                    if (watching && watching !== request) continue;
                    closedHandlers.delete(registration);
                    throw error;
                }
            }
            return () => void closedHandlers.delete(registration);
        },
        setMenu: (items, onSelect) => install('application', onSelect, generation => call('setMenu', list(menuEntries(items)), generation)),
        setTray: ({title = '', tooltip = '', menu = []}, onSelect) =>
            install('tray', onSelect, generation => call('setTray', title, tooltip, list(menuEntries(menu)), generation)),
        removeTray: () => install('tray', null, () => call('removeTray')),
        /** Replaces the shortcuts the system delivers whichever program has the keyboard; [] removes them. */
        setGlobalShortcuts: (shortcuts, onPress) =>
            install('global', onPress, generation => call('setGlobalShortcuts', list(shortcuts.map(({id, shortcut}) => [id, shortcut])), generation)),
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
        /** Chooses an item of a native menu ('application', 'context' or 'tray'), or presses a global shortcut ('global'). */
        activate: (source, id) => guarded('activate', source, id),
        dispose() {
            disposed = true;
            for (const settle of pending.values()) settle(null);
            pending.clear();
            for (const known of Object.values(generations)) known.clear();
            closedHandlers.clear();
            forgetWatch?.();
            if (target[windowEvents] === receive) delete target[windowEvents];
        },
    });
}

const preferenceEvents = 'webfrontPreferenceEvents';  // the function C++ calls, one per page
const everyKey = Symbol('every key');

// What this page knows of the changes, shared by every preferences() of its connection. C++ tells a page each change with its
// number, the page's own included, and answers a change with its number too: what is numbered up to it was replaced by it.
const preferenceChanges = new WeakMap();
function changesOf(bridge, call, target) {
    const known = preferenceChanges.get(bridge);
    if (known) return known;
    const registrations = new Set();
    const changing = new Map();  // the page's own changes that are not answered, by key
    let own = new Map(), cleared = 0;  // the number of the page's last change, by key and of all of them
    let told = [], connection = 0, watching = null, installed = false;

    // In the order of the changes: one of a key the page is changing waits for the answer, which says which came last.
    const tell = () => {
        while (told.length > 0) {
            const [key, kept, text, revision] = told[0];
            if (changing.has(key) || changing.has(everyKey)) return;
            told.shift();
            if (revision <= Math.max(cleared, own.get(key) ?? 0)) continue;
            // Each handler apart, with a value of its own: one that throws is reported, and the others are still told.
            for (const registration of [...registrations]) {
                if (!registrations.has(registration)) continue;
                try {
                    registration.handler(key, kept ? parsed(text) : undefined);
                } catch (error) {
                    if (typeof target.reportError === 'function') target.reportError(error);
                    else Promise.reject(error);
                }
            }
        }
    };
    const count = (key, by) => {
        const left = (changing.get(key) ?? 0) + by;
        if (left > 0) changing.set(key, left);
        else changing.delete(key);
    };
    const ask = () => {
        if (!installed) {
            const earlier = target[preferenceEvents];  // of another copy of this package in the page
            target[preferenceEvents] = (...change) => {
                earlier?.(...change);
                if (registrations.size === 0) return;
                told.push(change);
                tell();
            };
            installed = true;
        }
        const request = Promise.resolve(bridge.ready).then(() => call('watch'));
        watching = request;
        request.catch(() => {
            if (watching === request) watching = null;
        });
        return request;
    };
    // A new connection may be to another run of the application, which numbers its changes anew.
    bridge.onReconnect?.(() => {
        ++connection;
        own = new Map();
        cleared = 0;
        told = [];
        watching = null;
        if (registrations.size > 0) ask();
    });
    const changes = {
        /** Sends a change of the page's own to `key`, or to every key. */
        async make(key, ...message) {
            const asked = connection;
            count(key, 1);
            try {
                const revision = await call(...message);
                if (typeof revision !== 'number' || asked !== connection) return;
                if (key === everyKey) cleared = Math.max(cleared, revision);
                else own.set(key, Math.max(own.get(key) ?? 0, revision));
            } finally {
                count(key, -1);
                tell();
            }
        },
        add(handler) {
            const registration = {handler};
            registrations.add(registration);
            return () => void registrations.delete(registration);
        },
        /** Settles when C++ tells this page the changes; one that fails because its connection was lost is followed by another. */
        async watched() {
            for (;;) {
                const request = watching ?? ask();
                try {
                    await request;
                    return;
                } catch (error) {
                    if (!watching || watching === request) throw error;
                }
            }
        },
    };
    preferenceChanges.set(bridge, changes);
    return changes;
}

// What was kept by something else than set() is not JSON: it reads as absent.
function parsed(text, fallback) {
    try {
        return JSON.parse(text);
    } catch {
        return fallback;
    }
}

/**
 * What the page keeps between sessions, served by webfront::services::Preferences: C++ keeps it in a file of the
 * application, so that it is the same in every frontend and at every port, which `localStorage` is not. A value is
 * anything JSON carries. Calls reject with a `preferences.*` code: `preferences.notEmbedded` for a page opened in another
 * browser (unless the application admits it), `preferences.invalid`, `preferences.full`, `preferences.unavailable`,
 * `preferences.failed`. The file is no place for a secret.
 */
export function preferences({bridge = globalThis.webFront, target = globalThis} = {}) {
    if (!bridge) throw new TypeError('The WebFront bridge is not loaded');
    const call = caller(bridge, 'preferences', preferencesContract);
    const changes = changesOf(bridge, call, target);
    const absent = Symbol('absent');
    return Object.freeze({
        /** The value kept under `key`, or `fallback` when none is. */
        async get(key, fallback = undefined) {
            const [found, text] = await call('get', String(key));
            return found ? parsed(text, fallback) : fallback;
        },
        /** Keeps `value` under `key` (one line of at most 128 bytes); a value JSON cannot carry is refused. */
        async set(key, value) {
            const text = JSON.stringify(value);
            if (typeof text !== 'string') throw new TypeError('A preference is a value that JSON carries');
            await changes.make(String(key), 'set', String(key), text);
        },
        remove: key => changes.make(String(key), 'remove', String(key)),
        clear: () => changes.make(everyKey, 'clear'),
        /**
         * Calls `handler(key, value)` for each change this page did not make: another page, another window or C++. `value` is
         * undefined when the key was removed. Returns the function that stops it, whose `ready` settles once the page is
         * told: what is read after it misses no change.
         */
        watch(handler) {
            if (typeof handler !== 'function') throw new TypeError('A preferences handler is a function');
            const stop = changes.add(handler);
            const ready = changes.watched().catch(error => {
                stop();
                throw error;
            });
            return Object.assign(stop, {ready});
        },
        /** Every key with its value. */
        async all() {
            const entries = [...await call('all')].map(([key, text]) => [key, parsed(text, absent)]);
            return Object.fromEntries(entries.filter(([, value]) => value !== absent));
        },
    });
}

/** The services of this package, by name. */
export const services = Object.freeze({window: windowService, preferences});

/** Proves that the package was installed, resolved and bundled: returns its own name. */
export function selfTest() {
    return '@webfront/services';
}
