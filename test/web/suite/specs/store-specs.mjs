// @webfront/store with libraries other than React, on the same C++ store as react-specs.mjs (reactBurst), each library
// resolved from the archive wf installed from the local registry.
import {conditionMs} from './limits.mjs';
import {createStore} from '@webfront/store';
import {createEffect, createRoot, from} from 'solid-js';
import {createElement, render} from 'preact';
import {useSyncExternalStore} from 'preact/compat';
import {createApp, h, onScopeDispose, shallowRef} from '@vue/runtime-dom';
import {LitElement, html} from 'lit';
import {derived, get} from 'svelte/store';

const until = async predicate => {
    const deadline = performance.now() + conditionMs;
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

// The store of a case, with the number of listeners an adapter holds on it.
function counted(frame) {
    const store = createStore('counter', [0, 'initial'], {target: frame.contentWindow});
    const counter = {listeners: 0, messages: 0};
    const subscribe = listener => {
        const off = store.subscribe(listener);
        ++counter.listeners;
        return () => { --counter.listeners; off(); };
    };
    const watch = store.subscribe(() => ++counter.messages);
    return {counter, store: {...store, subscribe}, dispose() { watch(); store.dispose(); }};
}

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

    it('drives a Vue component and is released when it unmounts', async () => {
        const frame = await page();
        const {counter, store, dispose} = counted(frame);
        const container = document.body.appendChild(document.createElement('div'));
        const app = createApp({setup() {
            const value = shallowRef(store.get());
            onScopeDispose(store.subscribe(() => value.value = store.get()));
            return () => h('output', value.value.join(' '));
        }});
        try {
            app.mount(container);
            expect(container.textContent).toBe('0 initial');
            await burst(frame);
            await until(() => container.textContent === '999 été 🌍');
            app.unmount();
            expect(counter.messages).toBe(1);
            expect(counter.listeners).toBe(0);
        } finally { container.remove(); dispose(); frame.remove(); }
    });

    it('drives a Lit element through a reactive controller', async () => {
        class StoreController {
            constructor(host, store) { this.host = host; this.store = store; host.addController(this); }
            hostConnected() {
                this.off = this.store.subscribe(() => this.host.requestUpdate());
                this.host.requestUpdate();  // the value may have changed while the element was disconnected
            }
            hostDisconnected() { this.off(); }
            get value() { return this.store.get(); }
        }
        const frame = await page();
        const {counter, store, dispose} = counted(frame);
        if (!customElements.get('webfront-store-view'))
            customElements.define('webfront-store-view', class extends LitElement {
                set source(source) { this.state = new StoreController(this, source); }
                render() { return html`<output>${this.state?.value.join(' ')}</output>`; }
            });
        const view = document.createElement('webfront-store-view');
        const text = () => view.shadowRoot?.querySelector('output')?.textContent;
        try {
            view.source = store;
            document.body.appendChild(view);
            await view.updateComplete;
            expect(text()).toBe('0 initial');
            await burst(frame);
            await until(() => text() === '999 été 🌍');
            expect(counter.messages).toBe(1);
            view.remove();
            expect(counter.listeners).toBe(0);
        } finally { view.remove(); dispose(); frame.remove(); }
    });

    it('drives a derived Svelte store with one message for 1000 C++ updates', async () => {
        const frame = await page();
        const {counter, store, dispose} = counted(frame);
        // The readable's subscribe is the contract of svelte/store: the value at once, then each change; a derived store
        // subscribes to it while it has a subscriber.
        const readable = {subscribe: run => store.readable.subscribe(run)};
        const seen = [];
        try {
            expect(get(readable)).toEqual([0, 'initial']);
            const off = derived(readable, value => value.join(' ')).subscribe(value => seen.push(value));
            await burst(frame);
            await until(() => seen.at(-1) === '999 été 🌍');
            off();
            expect(seen).toEqual(['0 initial', '999 été 🌍']);
            expect(counter.messages).toBe(1);
        } finally { dispose(); frame.remove(); }
    });
});
