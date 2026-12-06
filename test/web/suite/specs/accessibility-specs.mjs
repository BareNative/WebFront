// Automated WCAG 2.1 A and AA checks (axe-core, locked and installed from the local registry) of the interfaces WebFront
// provides. An automated check finds only part of what WCAG asks: see docs/ACCESSIBILITY.md.
import axe from 'axe-core';

async function until(predicate) {
    const deadline = performance.now() + 5000;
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
/** The violations of the frame's document, one line each: rule and offending elements. */
async function violations(frame) {
    const page = frame.contentWindow;
    if (!page.axe) page.eval(axe.source);
    const report = await page.axe.run(page.document, {runOnly: {type: 'tag', values: ['wcag2a', 'wcag2aa', 'wcag21a', 'wcag21aa']}});
    return report.violations.map(rule => `${rule.id}: ${rule.nodes.map(node => node.target.join(' ')).join(', ')}`);
}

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
});
