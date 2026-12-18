// The page of UIKitDirectView: loaded through the application's scheme, with no socket anywhere, it reaches the application through the
// channel its view was given (ADR-017) and reports through it.
window.addEventListener('error', event => fetch('/report/?' + encodeURIComponent('jserror=' + event.message)));
window.addEventListener('unhandledrejection', event => fetch('/report/?' + encodeURIComponent('rejection=' + event.reason)));
const seen = [];
const note = (name, value) => seen.push(`${name}=${value}`);
const poked = new Promise(resolve => { window.cppSaid = resolve; });

async function waitFor(ask) {
    for (let attempt = 0; attempt < 100; ++attempt) {
        const state = await ask();
        if (state) return await webFront.cppFunction('sceneState')();
        await new Promise(resolve => setTimeout(resolve, 100));
    }
    return 'timeout';
}

async function frameSees() {
    const frame = document.createElement('iframe');
    frame.src = '/uikit-frame.html';
    const answer = new Promise(resolve => window.addEventListener('message', event => resolve(event.data), {once: true}));
    document.body.append(frame);
    const seenByFrame = await answer;
    return `${seenByFrame.channel}/${seenByFrame.handlers}`;
}

async function observe() {
    note('taken', !('__webfrontChannel' in window));
    note('origin', location.origin);
    note('secure', window.isSecureContext);
    await webFront.ready;
    note('state', webFront.connectionState);
    note('websocket', webFront.socket instanceof WebSocket);
    note('twice', await webFront.cppFunction('twice')(21));
    const bytes = new Uint8Array(70000).map((_, index) => (index * 7) & 255);
    const echoed = await webFront.cppFunction('echoBytes')(bytes);
    note('bytes', `${echoed.length}:${echoed.every((value, index) => value === bytes[index])}`);
    note('text', await webFront.cppFunction('echoText')('h\u00e9llo \u2603'));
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
    note('scenes', await waitFor(async () => (await webFront.cppFunction('sceneState')()) !== 'waiting'));
    await webFront.cppFunction('closeSecond')();
    await new Promise(resolve => setTimeout(resolve, 300));
    note('afterScene', await webFront.cppFunction('twice')(6));
    note('alert', String(alert('hello')));
    note('confirm', String(confirm('sure?')));
    note('prompt', String(prompt('name?', 'def')));
    note('windowService', await webFront.cppFunction('webfront.services.window.minimize')().then(() => 'resolved', error => error.code));
    location.href = '/download/';  // refused: an application scheme cannot become a WKDownload
    await new Promise(resolve => setTimeout(resolve, 1500));
    // Reading the attachment's bytes with fetch right after the refused navigation fails now and then ("Load failed", seen on the iOS 26 runtimes of CI and once on 27.3): recorded, not required. The page staying alive (stillHere) is what is checked.
    note('saved', await fetch('/download/').then(answer => answer.blob()).then(blob => blob.size, error => `fetch-failed:${error}`));
    note('stillHere', await webFront.cppFunction('twice')(1));
    note('frame', await frameSees());
    note('fetchPost', await fetch('/echo/', {method: 'POST', body: 'posted'}).then(answer => answer.text()));
    note('head', await fetch('/uikit-direct.mjs', {method: 'HEAD'}).then(answer => `${answer.status}:${answer.headers.get('Content-Length') > 0}`));
    note('range', await fetch('/uikit-direct.mjs', {headers: {Range: 'bytes=0-9'}}).then(answer => `${answer.status}:${answer.headers.get('Content-Range')}`));
}

observe()
    .catch(error => note('error', String(error)))
    .finally(() => webFront.cppFunction('report')(seen.join(';')).catch(() => fetch('/report/?' + encodeURIComponent(seen.join(';')))));
