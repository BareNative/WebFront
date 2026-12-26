/// @brief Native module for WebFront's embedded fallback page. Proves the browser-to-C++ bridge
/// connected by awaiting webFront.ready (defined by the classic script WebFront.js, loaded before
/// this module) and reflecting the outcome in the page's status element.

const status = document.getElementById("status");

async function connect() {
    let bridgeConnected = false;
    try {
        await webFront.ready;
        bridgeConnected = true;
        status.textContent = "Connected to WebFront";
        status.dataset.state = "connected";
        const { installDomInterpreter } = await import('./webfront-dom.mjs');
        const dom = installDomInterpreter(webFront);
        dom.island('root', document.getElementById('webfront-root'));
        await dom.connect();
    } catch (error) {
        status.textContent = bridgeConnected
            ? `Connected to WebFront; DOM unavailable: ${error.message}`
            : `Connection failed: ${error.message}`;
        status.dataset.state = bridgeConnected ? "dom-error" : "error";
    }
}

// Not awaited at the top level: when its view closes meanwhile, WebKitGTK 2.52 evaluates such a module again without end,
// until its watchdog aborts the web process ten seconds later (docs/WEBKITGTK.md, "A module that waits when its view closes").
connect();
