// The shared specs that do not run over a direct view, and why. A name is a suite or a spec, by its full name; the runner
// fails when one matches nothing.
const framed = 'a framed page has no bridge in a direct view (docs/FRONTENDS.md)';
const developer = 'needs the developer environment, whose pages are framed and served over HTTP';
const address = 'reads the address of a page served over HTTP';
const server = 'needs a WebSocket, which a view with a channel never opens';
const media = 'WebKitGTK plays media from its own list of protocols, which a direct origin is not in (docs/WEBKITGTK.md)';
const cookie = 'the engine keeps no cookie for the origin of a direct view: bound reads need the HTML path (docs/FRONTENDS.md)';

const process = 'an application of a phone starts no process';
const zoomed = 'Chromium before version 128 measures an element under CSS zoom in its own zoomed units';

const everywhere = new Map([
    [framed, [
        ...['unmounts a real island after its bridge disconnects without an unhandled error',
            'receives one snapshot and one React commit for 1000 C++ updates',
            'keeps the store of each browser independent and revokes the store of a closed one',
            'preserves C++ children through StrictMode effect replay and parent renders; revokes on real unmount',
            'ignores canvas clicks until the maintained example has acknowledged C++ startup',
            'finds no accessibility violation in the maintained example once it runs',
            'gives the maintained example its state back after its connection was lost',
            'empties an island revoked while the connection is lost, so that it can be lent again',
            'empties an island revoked after the connection was lost for good',
            'reports a bounded startup failure when the maintained example cannot observe its island',
            'runs the maintained Game of Life C++ panel inside React and reads its coalesced store',
        ].map(name => `Optional wf React adapter ${name}`),
        ...['drives a Solid signal with one message for 1000 C++ updates',
            'drives a Preact component through useSyncExternalStore',
            'drives a Vue component and is released when it unmounts',
            'drives a Lit element through a reactive controller',
            'drives a derived Svelte store with one message for 1000 C++ updates',
        ].map(name => `Optional @webfront/store package ${name}`),
        ...['finds no violation in the forms and tables generated from C++ descriptions',
            'finds no violation in the embedded fallback page',
            'checks the nodes of a DOM island that C++ built',
        ].map(name => `Accessibility of the provided interfaces ${name}`),
        ...['/embedded-fallback.html', '/nested-fallback/index.html'].map(path =>
            `Fallback readiness diagnostics loads the fallback and lays out its C++ root below the welcome text at ${path}`),
        'C++ DOM document API',
        'C++ forms writes the object from real controls, marks refused values and shows C++ changes',
        'Application spaces connects a page of a subdirectory of a space to that space, and only to it',
    ]],
    [developer, [
        "The inspectors' registry",
        "The inspectors' watches",
        'The state of the bridge in the page relayed by C++ for a detached panel',
        'Frontend page URL runs in the frame of the test runner, served from the origin of the application',
    ]],
    [address, [
        'Frontend page URL serves a filename containing a literal plus through the C++ URL builder',
        'Server bridge origin authorization',
        'WebFront browser integration resolves webFront.ready once the bridge has linked',
    ]],
    [server, [
        'WebFront browser integration rejects a call on a bridge that is not connected with the disconnected code',
        'WebFront browser integration rejects a bridge whose initial connection fails',
        'WebFront browser integration does not report an unhandled rejection when ready is never consumed',
        'Bridge over a channel links, calls C++ and receives its answers through the channel',
        'Bridge over a channel keeps the contracts of a call: a missing function rejects, an abandoned call is cancelled',
        'Bridge over a channel rejects the pending calls with the disconnected code when the channel closes',
        'Bridge over a channel uses a WebSocket when it is given no channel',
        'Reconnection of the bridge',
    ]],
]);

const boundReads = new Map([
    [cookie, [
        'binds this browser: the cookie exchange completes',
        'reads a granted URL with the cookie and neutralizing headers',
        'refuses the same URL without the cookie, as another client would',
        'announces HTML as an octet-stream download and keeps an SVG type',
        'displays a granted SVG by <img> without running its script',
        'does not execute hostile HTML opened in a frame',
        'does not execute a hostile SVG opened in a frame',
        'does not run a read announced with a legacy JavaScript type as a script',
    ].map(name => `Bound HTTP reads ${name}`)],
]);

const webKitGTK = new Map([
    [media, ['HTTP byte ranges lets a <video> seek into the middle of the resource and resume']],
    ...boundReads,
]);

const phone = new Map([
    ...boundReads,
    [process, ['Native PTY page adapter drives a native shell, rejects an oversized input and replays after reattachment']],
]);

const oldChromium = new Map([[zoomed, ['Optional @webfront/regions package measures in the visual viewport, whatever the zoom']]]);

const onIos = /iPhone|iPad/.test(navigator.userAgent) || (/Macintosh/.test(navigator.userAgent) && navigator.maxTouchPoints > 0);
const chromium = Number(/Android.*Chrome\/(\d+)/.exec(navigator.userAgent)?.[1] ?? 0);  // 0 elsewhere than in an Android WebView
const engine = chromium ? [phone, ...(chromium < 128 ? [oldChromium] : [])] : [onIos ? phone : webKitGTK];
export const skipped = Object.fromEntries([everywhere, ...engine].flatMap(
    reasons => [...reasons].flatMap(([reason, names]) => names.map(name => [name, reason]))));
