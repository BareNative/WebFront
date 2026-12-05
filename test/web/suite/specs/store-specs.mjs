// @webfront/store with libraries other than React, on the same C++ store as react-specs.mjs (reactBurst), each library
// resolved from the archive wf installed from the local registry.
import {createStore} from '@webfront/store';
import {createEffect, createRoot, from} from 'solid-js';
import {createElement, render} from 'preact';
import {useSyncExternalStore} from 'preact/compat';

const until = async predicate => {
    const deadline = performance.now() + 5000;
    while (!predicate()) {
        if (performance.now() > deadline) throw new Error('Store adapter condition timed out');
        await new Promise(resolve => setTimeout(resolve, 5));
    }
};
async function page() {
    const frame = document.createElement('iframe');
    frame.src = '/react.html';
    document.body.appendChild(frame);
    await until(() => frame.contentWindow?.dom);
    await frame.contentWindow.webFront.ready;
    return frame;
}
const burst = frame => frame.contentWindow.webFront.cppFunction('reactBurst')();

describe('Optional @webfront/store package', () => {
    it('gives a readable the value at once and after each change', () => {
        const store = createStore('readable', 1);
        try {
            const seen = [];
            const off = store.readable.subscribe(value => seen.push(value));
            globalThis.webfrontReactStores.readable(2);
            off();
            globalThis.webfrontReactStores.readable(3);
            expect(seen).toEqual([1, 2]);
            expect(store.get()).toBe(3);
        } finally { store.dispose(); }
        expect(() => store.readable.subscribe(() => {})).toThrow();
    });

    it('drives a Solid signal with one message for 1000 C++ updates', async () => {
        const frame = await page();
        const store = createStore('counter', [0, 'initial'], {target: frame.contentWindow});
        const seen = [];
        let messages = 0;
        const off = store.subscribe(() => ++messages);
        const dispose = createRoot(dispose => {
            const value = from(store.readable);
            createEffect(() => seen.push(value()?.join(' ')));
            return dispose;
        });
        try {
            await burst(frame);
            await until(() => seen.at(-1) === '999 été 🌍');
            expect(messages).toBe(1);
            expect(seen).toEqual(['0 initial', '999 été 🌍']);
        } finally {
            dispose(); off(); store.dispose(); frame.remove();
        }
    });

    it('drives a Preact component through useSyncExternalStore', async () => {
        const frame = await page();
        const store = createStore('counter', [0, 'initial'], {target: frame.contentWindow});
        const container = document.body.appendChild(document.createElement('div'));
        function View() {
            const [count, text] = useSyncExternalStore(store.subscribe, store.get);
            return createElement('output', null, `${count} ${text}`);
        }
        try {
            render(createElement(View), container);
            expect(container.textContent).toBe('0 initial');
            // Preact subscribes after its first paint.
            await new Promise(resolve => setTimeout(resolve, 100));
            await burst(frame);
            await until(() => container.textContent === '999 été 🌍');
        } finally {
            render(null, container); container.remove(); store.dispose(); frame.remove();
        }
    });
});
