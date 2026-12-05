// The Svelte adapter of @webfront/store (#767): its readable is a store for svelte/store. The receiver is called as a
// C++ webfront::store::Store does; coalescing is the C++ side, covered by the browser suite.
import {createStore} from '@webfront/store';
import {derived, get} from 'svelte/store';

describe('@webfront/store with svelte/store', () => {
    it('gives each snapshot to a derived store and releases it', () => {
        const store = createStore('counter', [0, 'initial']);
        let listeners = 0;
        const readable = {subscribe: run => {
            const off = store.readable.subscribe(run);
            ++listeners;
            return () => { --listeners; off(); };
        }};
        try {
            expect(get(readable)).toEqual([0, 'initial']);
            expect(listeners).toBe(0);
            const seen = [];
            const off = derived(readable, value => value.join(' ')).subscribe(value => seen.push(value));
            globalThis.webfrontReactStores.counter([999, 'été']);
            off();
            expect(seen).toEqual(['0 initial', '999 été']);
            expect(listeners).toBe(0);
        } finally { store.dispose(); }
    });
});
