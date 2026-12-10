// Added by the test to the sandbox page of the reference host: the view it frames has the same origin, the host does not.
// It only reads and clicks the view; sandbox.ts relays the host's own messages.
(() => {
    "use strict";
    const hostOrigin = new URL(document.referrer).origin;
    window.addEventListener("message", event => {
        if (event.source !== window.parent || event.origin !== hostOrigin || !event.data?.webfrontProbe)
            return;
        const view = document.querySelector("iframe")?.contentDocument;
        if (event.data.webfrontProbe === "click")
            view?.getElementById("again")?.click();
        window.parent.postMessage({webfrontProbe: "reply", reading: view?.getElementById("reading")?.textContent ?? null,
            history: view?.getElementById("history")?.textContent ?? null}, hostOrigin);
    });
})();
