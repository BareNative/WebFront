// The specs of webtest_tls (test/web/TlsBrowserTest.cpp): what depends on the transport, over HTTPS and WSS. Everything
// else runs once, in webfront-specs.mjs over HTTP.
import {conditionMs} from './limits.mjs';
import './content-policy-specs.mjs';

let resolveCallerCall;
const callerCall = new Promise(resolve => { resolveCallerCall = resolve; });
let resolveBroadcast;
const broadcastCall = new Promise(resolve => { resolveBroadcast = resolve; });
let resolveCppResult;
const cppResultCall = new Promise(resolve => { resolveCppResult = resolve; });

globalThis.tlsTests = {
    receiveFromCaller(token) { resolveCallerCall(token); },
    receiveBroadcast(token) { resolveBroadcast(token); },
    returnToCpp(value) {
        const result = `js-result:${value}`;
        resolveCppResult(result);
        return result;
    }
};

describe('HTTPS transport', () => {
    it('serves the page over https and links the bridge over wss', async () => {
        expect(location.protocol).toBe('https:');
        await expectAsync(webFront.ready).toBeResolved();
        expect(webFront.socket.url.startsWith('wss://')).toBeTrue();
        const script = await fetch('/WebFront.js');
        expect(script.ok).toBeTrue();
        expect(script.headers.get('content-type')).toContain('javascript');
    });

    it('carries messages larger than a TLS record in both directions', async () => {
        const longStringFromCpp = webFront.cppFunction('longStringFromCpp');
        for (const size of [255, 16384, 16385, 65535, 65536, 1 << 20]) {
            const text = await longStringFromCpp(size);
            expect(text === 'x'.repeat(size)).withContext(`${size} bytes from C++`).toBeTrue();
        }
        const echoString = webFront.cppFunction('echoString');
        const euros = '€'.repeat(40000);  // 120000 UTF-8 bytes
        expect(await echoString(euros) === euros).toBeTrue();
        const sent = Uint8Array.from({length: 3 << 20}, (_, index) => index % 251);
        const received = await webFront.cppFunction('bytesEcho')(sent);
        expect(received.length).toBe(sent.length);
        expect(received.every((byte, index) => byte === sent[index])).toBeTrue();
    });

    it('delivers calls of C++ in order with their return values, from another thread too', async () => {
        await expectAsync(webFront.cppFunction('callBackCaller')('caller-token')).toBeResolvedTo('cpp-result:caller-token');
        await expectAsync(callerCall).toBeResolvedTo('caller-token');
        await webFront.cppFunction('broadcastFromThread')('broadcast-token');
        await expectAsync(broadcastCall).toBeResolvedTo('broadcast-token');
        await expectAsync(cppResultCall).toBeResolvedTo('js-result:from-cpp');
    });

    // Over TLS the reply to a close frame is queued behind the writes and followed by close_notify.
    it('answers a close of the page with its own close', async () => {
        const socket = new WebSocket(webFront.socket.url, 'WebFront_0.1');
        const within = (event, what) => new Promise((resolve, reject) => {
            const timeout = setTimeout(() => reject(new Error(`${what} timed out`)), conditionMs);
            socket['on' + event] = value => { clearTimeout(timeout); resolve(value); };
        });
        await within('open', 'The second socket');
        const closed = within('close', 'The close');
        socket.close(1000);
        expect((await closed).wasClean).toBeTrue();
    });

    it('streams a reply produced by C++ over several records', async () => {
        const size = 100000;
        const response = await fetch(`/webfront/services/test-stream/pattern.bin?size=${size}`);
        expect(response.status).toBe(200);
        const bytes = new Uint8Array(await response.arrayBuffer());
        expect(bytes.length).toBe(size);
        expect(bytes.every((byte, index) => byte === (index * 7 + 3) % 251)).toBeTrue();
    });

    // The binding cookie is Secure here: the browser keeps it only because the exchange ran over https.
    it('binds this browser and reads a granted URL with its cookie, and not without it', async () => {
        await webFront.bound;
        const url = await webFront.cppFunction('readUrl')('hello.txt');
        expect(new URL(url, location.href).protocol).toBe('https:');
        const response = await fetch(url);
        expect(response.status).toBe(200);
        expect(await response.text()).toBe('hello');
        expect((await fetch(url, {credentials: 'omit'})).status).toBe(403);
    });
});

afterAll(async () => { await webFront.cppFunction('specsFinished')(); });

// The page calls C++ as soon as the frame is linked.
await webFront.ready;
await webFront.cppFunction('browserReady')();
