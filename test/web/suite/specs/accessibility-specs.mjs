// Automated WCAG 2.1 A and AA checks (axe-core, locked and installed from the local registry) of the interfaces WebFront
// provides. An automated check finds only part of what WCAG asks: see docs/ACCESSIBILITY.md.
import {conditionMs} from './limits.mjs';
import {violationsOf} from './axe-check.mjs';


async function until(predicate) {
    const deadline = performance.now() + conditionMs;
    while (!await predicate()) {
        if (performance.now() > deadline) throw new Error('accessibility condition timed out');
        await new Promise(resolve => setTimeout(resolve, 5));
    }
}
async function frameOf(source) {
    const frame = document.createElement('iframe');
    const loaded = new Promise((resolve, reject) => { frame.onload = resolve; frame.onerror = reject; });
    if (source.startsWith('/')) frame.src = source;
    else frame.srcdoc = source;
    document.body.appendChild(frame);
    await loaded;
    return frame;
}
const violations = frame => violationsOf(frame.contentDocument);


describe('Accessibility of the provided interfaces', () => {
    it('reports a button without an accessible name', async () => {
        const frame = await frameOf('<!doctype html><html lang="en"><title>probe</title><main><button></button></main></html>');
        try {
            expect(await violations(frame)).toEqual(['button-name: button']);
        } finally { frame.remove(); }
    }, 20000);

    it('finds no violation in the forms and tables generated from C++ descriptions', async () => {
        const frame = await frameOf('/dom-document.html');
        try {
            await until(() => !!frame.contentWindow.documentConnected);
            await frame.contentWindow.documentConnected;
            await frame.contentWindow.webFront.cppFunction('formsBuild')();
            const root = frame.contentDocument.getElementById('root');
            await until(() => root.querySelector('form') && root.querySelector('table'));
            // The fixture page itself has no title or language: only what C++ generated is judged.
            frame.contentDocument.documentElement.lang = 'en';
            frame.contentDocument.title = 'forms';
            expect(await violations(frame)).toEqual([]);
        } finally { frame.remove(); }
    }, 20000);

    it('finds no violation in the embedded fallback page', async () => {
        const frame = await frameOf('/embedded-fallback.html');
        try {
            await frame.contentWindow.webFront.ready;
            expect(await violations(frame)).toEqual([]);
            // The page is still importing its DOM module and lending its root when `ready` resolves. Removing its frame
            // then leaves WebKit (WKWebView, WebKitGTK) spinning, and no timer of the suite fires again: wait until a
            // node made by C++ shows that the page has finished.
            await frame.contentWindow.webFront.cppFunction('domDocumentBuild')();
            await until(() => !!frame.contentDocument.querySelector('#webfront-root input'));
        } finally { frame.remove(); }
    }, 20000);

    // What an island holds is the application's: the check reaches the nodes C++ made, and finds the button it left unnamed.
    it('checks the nodes of a DOM island that C++ built', async () => {
        const frame = await frameOf('/dom-document.html');
        try {
            await until(() => !!frame.contentWindow.documentConnected);
            await frame.contentWindow.documentConnected;
            frame.contentDocument.documentElement.lang = 'en';
            frame.contentDocument.title = 'island';
            const build = named => frame.contentWindow.webFront.cppFunction('accessibilityIsland')(named);
            const root = frame.contentDocument.getElementById('root');
            await build(true);
            await until(() => root.querySelector('button[aria-label="Start the simulation"]') && root.querySelector('[role="status"]'));
            expect(await violations(frame)).toEqual([]);
            await build(false);
            await until(() => root.querySelector('button:not([aria-label])'));
            expect(await violations(frame)).toEqual([jasmine.stringMatching(/^button-name: /)]);
        } finally { frame.remove(); }
    }, 20000);
});
