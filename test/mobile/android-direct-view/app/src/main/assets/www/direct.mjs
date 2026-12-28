// The page of the direct view test: loaded from the application's origin with no socket anywhere, it reaches the application through the
// message port its view was given (ADR-017) and reports through it.
window.addEventListener('error', event => fetch('/report/?' + encodeURIComponent('jserror=' + event.message)));
window.addEventListener('unhandledrejection', event => fetch('/report/?' + encodeURIComponent('rejection=' + event.reason)));
const seen = [];
const note = (name, value) => seen.push(`${name}=${value}`);
const poked = new Promise(resolve => { window.cppSaid = resolve; });

async function frameSees() {
    const frame = document.createElement('iframe');
    frame.src = '/frame.html';
    const answer = new Promise(resolve => window.addEventListener('message', event => resolve(event.data), {once: true}));
    document.body.append(frame);
    return (await answer).channel;
}

/** Ranges that do not start at the first byte: the engine applies the range too, to a body the application's server already cut. */
async function ranges() {
    const bytes = async (range, more = {}) => {
        const answer = await fetch('/direct.mjs', {headers: {Range: range, ...more}});
        return [answer.status, new Uint8Array(await answer.arrayBuffer())];
    };
    const whole = new Uint8Array(await (await fetch('/direct.mjs')).arrayBuffer());
    const same = ([status, got], wanted, from, to) => status === wanted && String(got) === String(whole.slice(from, to));
    return [
        same(await bytes('bytes=100-199'), 206, 100, 200),
        same(await bytes(`bytes=${whole.length - 10}-`), 206, whole.length - 10),
        same(await bytes('bytes=-50'), 206, whole.length - 50),
        same(await bytes('bytes=100-199', {'If-Range': '"stale"'}), 200, 0),
        same(await bytes('bytes=-50', {'If-Range': '"stale"'}), 200, 0),
        (await bytes(`bytes=${whole.length}-`))[0] === 416,
    ].join();
}

async function observe() {
    note('taken', !('__webfrontChannel' in window));
    note('origin', location.origin);
    note('secure', window.isSecureContext);
    note('portHidden', Object.getOwnPropertyNames(window).filter(name => /^wf[0-9a-f]{32}$/.test(name)).length === 0);
    await webFront.ready;
    note('state', webFront.connectionState);
    note('websocket', webFront.socket instanceof WebSocket);
    note('twice', await webFront.cppFunction('twice')(21));
    const bytes = new Uint8Array(70000).map((_, index) => (index * 7) & 255);
    const echoed = await webFront.cppFunction('echoBytes')(bytes);
    note('bytes', `${echoed.length}:${echoed.every((value, index) => value === bytes[index])}`);
    // A mebibyte of every byte value there is, both ways: where bytes cross as bytes this is the case that was slow as characters (ADR-017).
    const large = new Uint8Array(1 << 20).map((_, index) => (index * 31 + (index >> 8)) & 255);
    const before = performance.now();
    const back = await webFront.cppFunction('echoBytes')(large);
    note('bytes1m', `${back.length}:${back.every((value, index) => value === large[index])}`);
    note('bytes1mMs', Math.round(performance.now() - before));
    note('text', await webFront.cppFunction('echoText')('h\u00e9llo \u2603 \ud83d\ude00'));
    note('missing', await webFront.cppFunction('noSuchFunction')().then(() => 'resolved', error => error.code));
    note('thrown', await webFront.cppFunction('fails')().then(() => 'resolved', error => error.code));
    note('embedded', await webFront.cppFunction('isEmbedded')());
    await webFront.cppFunction('poke')();
    note('poked', await poked);
    const second = new WebFrontBridge();
    await second.ready;
    note('second', await second.cppFunction('twice')(4));
    const closed = new Promise(resolve => second.onDisconnect(resolve));
    second.socket.close();
    await closed;
    note('secondState', second.connectionState);
    note('firstAfter', await webFront.cppFunction('twice')(5));
    note('frame', await frameSees());
    note('head', await fetch('/direct.mjs', {method: 'HEAD'}).then(answer => `${answer.status}:${answer.headers.get('Content-Length')}:${answer.headers.get('Content-Type')}`));
    note('range', await fetch('/direct.mjs', {headers: {Range: 'bytes=0-9'}}).then(answer => `${answer.status}:${answer.headers.get('Content-Range')}`));
    note('ranges', await ranges());
    note('notFound', await fetch('/no-such-file').then(answer => answer.status));
}

observe()
    .catch(error => note('error', String(error)))
    .finally(() => webFront.cppFunction('report')(seen.join(';')).catch(() => fetch('/report/?' + encodeURIComponent(seen.join(';')))));
