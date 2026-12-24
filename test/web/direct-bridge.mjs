// The page of WebKitGTKDirectView in its bridge mode: loaded through the scheme of the direct origin, with no socket
// anywhere, it reaches the application through the channel its window was given (ADR-017) and reports through it.
const seen = [];
const note = (name, value) => seen.push(`${name}=${value}`);

const poked = new Promise(resolve => { window.cppSaid = resolve; });

async function observe() {
    note('taken', !('__webfrontChannel' in window));  // WebFront.js took the channel and removed it from the window
    await webFront.ready;
    note('state', webFront.connectionState);
    note('websocket', webFront.socket instanceof WebSocket);
    note('twice', await webFront.cppFunction('twice')(21));

    const bytes = new Uint8Array(70000).map((_, index) => (index * 7) & 255);  // every byte value, zero and above 127 included
    const echoed = await webFront.cppFunction('echoBytes')(bytes);
    note('bytes', `${echoed.length}:${echoed.every((value, index) => value === bytes[index])}`);
    note('text', await webFront.cppFunction('echoText')('h\u00e9llo \u2603'));
    note('missing', await webFront.cppFunction('noSuchFunction')().then(() => 'resolved', error => error.code));
    note('embedded', await webFront.cppFunction('isEmbedded')());

    await webFront.cppFunction('poke')();
    note('poked', await poked);

    // A second bridge of the page is a second connection over the same channel.
    const second = new WebFrontBridge();
    await second.ready;
    note('second', await second.cppFunction('twice')(4));
    const closed = new Promise(resolve => second.onDisconnect(resolve));
    second.socket.close();
    await closed;
    note('secondState', second.connectionState);
    note('firstAfter', await webFront.cppFunction('twice')(5));
}

observe()
    .catch(error => note('error', String(error)))
    .finally(() => webFront.cppFunction('report')(seen.join(';')).catch(() => fetch('/report/?' + encodeURIComponent(seen.join(';')))));
