import { mount } from '@webfront/pty';
import { Terminal } from '@xterm/xterm';
import '@xterm/xterm/css/xterm.css';
import { violationsOf } from './axe-check.mjs';

describe('Native PTY page adapter', () => {
    const call = operation => webFront.cppFunction('webfront.pty.' + operation);

    function completion() {
        let resolve, reject;
        const promise = new Promise((yes, no) => { resolve = yes; reject = no; });
        return {promise, resolve, reject};
    }

    function xtermProbe() {
        const decoder = new TextDecoder();
        return {
            text: '',
            cols: 87,
            rows: 29,
            loadAddon() {},
            open() {},
            onData(callback) {
                this.send = callback;
                return {dispose: () => { this.send = undefined; }};
            },
            onBinary() { return {dispose() {}}; },
            reset() { this.text = ''; },
            write(bytes, done) {
                this.text += decoder.decode(bytes, {stream: true});
                done();
            },
        };
    }

    it('reads one terminal byte stream across split UTF-8 sequences', async () => {
        const terminal = xtermProbe();
        const bridge = {
            ready: Promise.resolve(),
            cppFunction(name) {
                if (!name.endsWith('.read')) return async () => {};
                return async (_generation, offset) => [
                    [1, '4g==', false, false, 0],
                    [2, 'gg==', false, false, 0],
                    [3, 'rA==', false, true, 42],
                ][offset];
            },
        };
        const element = document.createElement('div');
        const exit = completion();
        const session = await mount(element, {terminal, fit: {fit() {}}, webFront: bridge, onExit: exit.resolve, onError: exit.reject});
        try {
            expect(await exit.promise).toBe(42);
            expect(terminal.text).toBe('€');
        } finally {
            session.dispose();
        }
    });

    // The page of examples/pty: xterm in screen reader mode, its input labelled, a button and a live region.
    it('gives the terminal of the example no accessibility violation', async () => {
        const page = document.createElement('div');
        const element = document.createElement('div');
        element.style.height = '200px';
        const close = document.createElement('button');
        close.textContent = 'Hang up';
        const status = document.createElement('output');
        status.setAttribute('aria-live', 'polite');
        page.append(element, close, status);
        document.body.append(page);
        const terminal = new Terminal({screenReaderMode: true});
        const bridge = {
            ready: Promise.resolve(),
            cppFunction(name) {
                if (!name.endsWith('.read')) return async () => {};
                return async (_generation, offset) => offset === 0 ? [1, btoa('ready\r\n$ '), false, false, 0] : new Promise(() => {});
            },
        };
        const session = await mount(element, {terminal, fit: {activate() {}, dispose() {}, fit() {}}, webFront: bridge, onExit() {}, onError() {}});
        try {
            terminal.textarea?.setAttribute('aria-label', 'Terminal input. Shift+Tab leaves the terminal.');
            await new Promise(resolve => terminal.write('', resolve));
            expect(await violationsOf(page)).toEqual([]);
        } finally {
            session.dispose();
            terminal.dispose();
            page.remove();
        }
    });

    it('drives a native shell, rejects an oversized input and replays after reattachment', async () => {
        const [generation, otherAttachment, reply] = await Promise.all([
            call('open')(false),
            call('open')(false),
            webFront.cppFunction('returnFromCpp')('pty startup'),
        ]);
        expect(otherAttachment).toBe(generation);
        expect(reply).toBe('cpp-result:pty startup');
        expect(await call('write')(generation, new Uint8Array(4 * 1024 * 1024))).toBeFalse();
        await expectAsync(call('open')(true)).toBeRejected();
        expect(await webFront.cppFunction('returnFromCpp')('pty')).toBe('cpp-result:pty');
        const element = document.createElement('div');
        const terminal = xtermProbe();
        const exit = completion();
        const session = await mount(element, {terminal, fit: {fit() {}}, onExit: exit.resolve, onError: exit.reject});
        try {
            // cmd expands the percent form and sh expands the dollar form. Neither
            // input echo contains the value, and the PTY may paint it with cursor moves.
            terminal.send('echo $WF_PTY_MARKER%WF_PTY_MARKER%\r');
            terminal.send('exit 42\r');
            expect(await exit.promise).toBe(42);
            expect(terminal.text).toContain('WEBFRONT_PTY_OK');
        } finally {
            session.dispose();
        }

        const replay = xtermProbe();
        const replayExit = completion();
        const reattached = await mount(element, {terminal: replay, fit: {fit() {}}, onExit: replayExit.resolve, onError: replayExit.reject});
        try {
            expect(await replayExit.promise).toBe(42);
            expect(replay.text).toBe(terminal.text);
            const restarted = await call('open')(true);
            expect(restarted).not.toBe(generation);
            await expectAsync(call('write')(generation, new Uint8Array([3]))).toBeRejected();
            await call('hangUp')(restarted);
        } finally {
            reattached.dispose();
        }
    });
});
