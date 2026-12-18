// The same calls from the window and from an MCP Apps view (ADR-030 section 6). The view is the document that
// webfront_mcp_view built, read with resources/read; its host is this page, which speaks to a real MCP session in C++.
const send = webFront.cppFunction('mcpView.send');
const rpc = async message => {
    const answer = await send(JSON.stringify({jsonrpc: '2.0', ...message}));
    return answer ? JSON.parse(answer) : null;
};
let documentOfView;

async function viewDocument() {
    if (documentOfView)
        return documentOfView;
    await rpc({id: 1, method: 'initialize', params: {protocolVersion: '2025-11-25', clientInfo: {name: 'specs', version: '1'},
        capabilities: {extensions: {'io.modelcontextprotocol/ui': {mimeTypes: ['text/html;profile=mcp-app']}}}}});
    await rpc({method: 'notifications/initialized'});
    const read = await rpc({id: 2, method: 'resources/read', params: {uri: 'ui://webtest/probe'}});
    documentOfView = read.result.contents[0].text;
    return documentOfView;
}

// A host that frames the view. `options.silent` lists methods it never answers; `received` holds what the view sent.
async function openView(options = {}) {
    const frame = document.createElement('iframe');
    const received = [];
    const silent = new Set(options.silent ?? []);
    let number = 100, initialized;
    const linked = new Promise(resolve => { initialized = resolve; });
    const post = message => frame.contentWindow.postMessage({jsonrpc: '2.0', ...message}, '*');
    const listener = async event => {
        const message = event.data;
        if (event.source !== frame.contentWindow || message?.jsonrpc !== '2.0')
            return;
        received.push(message);
        if (message.method === 'ui/notifications/initialized')
            initialized();
        if (silent.has(message.method) || message.id === undefined || !message.method)
            return;
        if (message.method === 'ui/initialize')
            post({id: message.id, result: {protocolVersion: '2026-01-26', hostInfo: {name: 'specs', version: '1'},
                hostCapabilities: options.capabilities ?? {serverTools: {}}, hostContext: {theme: 'dark'}}});
        else if (message.method === 'tools/call')
            post({id: message.id, result: (await rpc({id: ++number, method: 'tools/call', params: message.params})).result});
        else
            post({id: message.id, result: {}});
    };
    window.addEventListener('message', listener);
    const html = await viewDocument();
    frame.srcdoc = options.timeout ? html.replace('<head>', `<head><script>webFrontViewTimeout = ${options.timeout}</script>`) : html;
    const loaded = new Promise(resolve => frame.addEventListener('load', resolve, {once: true}));
    document.body.append(frame);
    await loaded;
    return {
        frame, received, post, linked,
        bridge: frame.contentWindow.webFront,
        close() {
            window.removeEventListener('message', listener);
            frame.remove();
        },
    };
}

const code = expected => jasmine.objectContaining({code: expected});
const probe = bridge => [7, 'p<7>', null, new Int32Array([1, -2]), false, [1.5, bridge.list(['a', 'b'])]];

function sameAssertions(bridgeOf) {
    it('echoes a nested structure with its tuple, typed vector, absent value and false', async () => {
        const echoed = await bridgeOf().cppFunction('view.echo')(probe(bridgeOf()));
        const [pin, label, note, samples, enabled, [gain, names]] = echoed;
        expect([pin, label, note, enabled, gain]).toEqual([7, 'p<7>', null, false, 1.5]);
        expect(samples.constructor.name).toBe('Int32Array');
        expect(Array.from(samples)).toEqual([1, -2]);
        expect(Array.from(names)).toEqual(['a', 'b']);
    });
    it('carries a dictionary with text keys and a variant as the window does', async () => {
        const bridge = bridgeOf();
        const [counts, choice] = await bridge.cppFunction('view.bag')([bridge.list([['b', 2], ['a', 1]]), [1, 'x']]);
        expect(Array.from(counts).sort()).toEqual([['a', 1], ['b', 2]]);
        expect(Array.from(choice)).toEqual([1, 'x']);
        const [, number] = await bridge.cppFunction('view.bag')([bridge.list([]), [0, 41]]);
        expect(Array.from(number)).toEqual([0, 41]);
        await expectAsync(bridge.cppFunction('view.bag')([bridge.list([['a', 1], ['a', 2]]), [0, 1]])).toBeRejected();
        await expectAsync(bridge.cppFunction('view.bag')([bridge.list([]), [2, 1]])).toBeRejected();
    });
    it('keeps false, "false", nothing and an optional value apart', async () => {
        const bridge = bridgeOf();
        expect(await bridge.cppFunction('view.no')()).toBe(false);
        expect(await bridge.cppFunction('view.word')()).toBe('false');
        expect(await bridge.cppFunction('view.nothing')()).toBeUndefined();
        expect(await bridge.cppFunction('view.maybe')([true])).toBe(0.5);
        expect(await bridge.cppFunction('view.maybe')([false])).toBeNull();
    });
    it('rejects with the code of a business error and of a missing function', async () => {
        await expectAsync(bridgeOf().cppFunction('view.fail')([true])).toBeRejectedWith(code('probe:shorted'));
        await expectAsync(bridgeOf().cppFunction('view.absent')()).toBeRejectedWith(code('webfront.notFound'));
    });
}

describe('The tools of a view, called from the window', () => {
    sameAssertions(() => webFront);
});

describe('The tools of a view, called from an MCP Apps view', () => {
    let view;
    beforeAll(async () => {
        view = await openView();
        await view.bridge.ready;
        await view.linked;
    });
    afterAll(() => view.close());
    sameAssertions(() => view.bridge);
});

describe('An MCP Apps view and its host', () => {
    let view;
    afterEach(() => view.close());

    it('gives the context and the events of the host, and answers its requests', async () => {
        view = await openView();
        await view.bridge.ready;
        await view.linked;
        const host = view.bridge.host;
        expect(host.context.theme).toBe('dark');
        const next = event => new Promise(resolve => {
            const stop = host.on(event, value => { setTimeout(() => stop()); resolve(value); });
        });
        const changed = next('context'), input = next('input'), cancelled = next('cancel');
        view.post({method: 'ui/notifications/host-context-changed', params: {theme: 'light'}});
        view.post({method: 'ui/notifications/tool-input', params: {arguments: {pin: 3}}});
        view.post({method: 'ui/notifications/tool-cancelled', params: {reason: 'user action'}});
        expect((await changed).theme).toBe('light');
        expect((await input).pin).toBe(3);
        expect((await cancelled).reason).toBe('user action');
        expect((await next('input')).pin).toBe(3);  // given again to a late subscriber
        expect(host.value('view.no', {content: [], structuredContent: {value: false}})).toBe(false);
    });

    it('rejects the commands the host did not offer, and sends those it did', async () => {
        view = await openView({capabilities: {openLinks: {}}});
        await view.bridge.ready;
        await expectAsync(view.bridge.host.sendMessage('hello')).toBeRejectedWith(code('webfront.unsupported'));
        await expectAsync(view.bridge.host.requestDisplayMode('fullscreen')).toBeRejectedWith(code('webfront.unsupported'));
        await view.bridge.host.openLink('https://example.com/');
        expect(view.received.some(message => message.method === 'ui/open-link')).toBeTrue();
        expect(view.received.some(message => message.method === 'ui/message')).toBeFalse();
        await expectAsync(view.bridge.cppStream('view.no')().next()).toBeRejectedWith(code('webfront.unsupported'));
    });

    it('stops waiting for a silent host, says so, and drops a late or foreign answer', async () => {
        view = await openView({silent: ['tools/call']});
        await view.bridge.ready;
        const late = view.bridge.cppFunction('view.no', {timeout: 50})();
        await expectAsync(late).toBeRejectedWith(code('webfront.timeout'));
        const call = view.received.find(message => message.method === 'tools/call');
        view.post({id: call.id, result: {content: [], structuredContent: {value: true}}});

        let settled = false;
        const waiting = view.bridge.cppFunction('view.no')().finally(() => { settled = true; });
        await new Promise(resolve => setTimeout(resolve, 20));
        const id = view.received.filter(message => message.method === 'tools/call')[1].id;
        const target = view.frame.contentWindow;
        const answer = {jsonrpc: '2.0', id, result: {content: [], structuredContent: {value: true}}};
        target.dispatchEvent(new target.MessageEvent('message', {data: answer, source: target}));  // not from the host
        await new Promise(resolve => setTimeout(resolve, 20));
        expect(settled).toBeFalse();
        view.post({id, result: {content: [], structuredContent: {value: false}}});
        expect(await waiting).toBeFalse();
        expect(view.received.some(message => message.method === 'notifications/cancelled' && message.params.requestId === call.id)).toBeTrue();
    });

    it('rejects what is pending, then answers, when the host closes it', async () => {
        view = await openView({silent: ['tools/call']});
        await view.bridge.ready;
        const order = [];
        const pending = view.bridge.cppFunction('view.no')().catch(error => { order.push(error.code); });
        window.addEventListener('message', function answered(event) {
            if (event.source === view.frame.contentWindow && event.data?.id === 'teardown') {
                window.removeEventListener('message', answered);
                order.push('answered');
            }
        });
        view.post({id: 'teardown', method: 'ui/resource-teardown', params: {}});
        await pending;
        await new Promise(resolve => setTimeout(resolve, 20));
        expect(order).toEqual(['webfront.disconnected', 'answered']);
        await expectAsync(view.bridge.cppFunction('view.no')()).toBeRejectedWith(code('webfront.disconnected'));
    });

    it('does not become ready when the host stays silent', async () => {
        view = await openView({silent: ['ui/initialize'], timeout: 100});
        await expectAsync(view.bridge.ready).toBeRejectedWith(code('webfront.timeout'));
    });
});
