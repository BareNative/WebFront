# @webfront/store

The browser side of `webfront::store::Store`, for any UI library. It has no dependency and is not an embedded resource.

```js
import {createStore} from '@webfront/store';
const statistics = createStore('statistics', [0, 'Waiting']);
```

`get()` reads the cached snapshot and `subscribe(listener)` calls `listener` after each change: the contract of React's
`useSyncExternalStore`. `readable.subscribe(run)` calls `run` with the value at once and after each change: the contract
of a Svelte store, also accepted by Solid's `from()`.

| Library | Adapter | Tested in a real browser with |
| --- | --- | --- |
| React | `useStore` of `@webfront/react` | `react` and `react-dom` 19.3.1 |
| Solid | `const value = from(statistics.readable);` | `solid-js` 1.9.9 (with `seroval` 1.3.2) |
| Preact | `useSyncExternalStore(statistics.subscribe, statistics.get)` from `preact/compat` | `preact` 10.27.2 |
| Svelte | `statistics.readable` is a Svelte store: `$value` on `const value = statistics.readable;` | `svelte/store` (`get`, `derived`) of `svelte` 5.60.2 (`wf install svelte@5.60.2 acorn@8.19.0`: its compiler has `acorn` as a peer) |
| Vue | `const value = shallowRef(store.get()); onScopeDispose(store.subscribe(() => value.value = store.get()));` | `@vue/runtime-dom` 3.5.45, which `vue` re-exports |
| Lit | the reactive controller below | `lit` 3.3.3 |

```js
class StoreController {
    constructor(host, store) { this.host = host; this.store = store; host.addController(this); }
    hostConnected() {
        this.off = this.store.subscribe(() => this.host.requestUpdate());
        this.host.requestUpdate();   // the value may have changed while the element was disconnected
    }
    hostDisconnected() { this.off(); }
    get value() { return this.store.get(); }
}
```

## Support policy

Each library is supported at the version of its row, which the tests lock. The browser suite runs React, Solid, Preact, Vue and Lit
against the same C++ store: 1000 `set` give the page one message. Another version, and any other library, is not qualified; an adapter that fails at
another version is not a defect of `@webfront/store` unless the contract above is broken. WebFront moves a locked version
in a change that runs the suite with it.

- **Svelte**: Svelte 5 uses `#` subpath imports, which `wf` resolves from environment 1.3.2, not yet published; an earlier
  environment fails to build it. Its case runs `wf test` in the environment built from the sources and calls the page
  receiver itself, not a C++ store. `wf` has no Svelte compiler step, so it does not build `.svelte` components. What is tested is the store
  contract with `svelte/store`; a component compiled by your own toolchain, with its `$` syntax, is not run here.
- **Vue**: `wf` does not compile `.vue` single-file components: write components with `h` or render functions. The `vue`
  package itself is not installed by the suite, only `@vue/runtime-dom`.
- The adapters of Solid, Preact, Svelte, Vue and Lit are a few lines to copy, not packages of WebFront.

## Without a UI library

`wf create store` writes a TypeScript interface that renders `readable` itself. The starter carries a copy of this
package's two files (`webfront-store.mjs`, `webfront-store.d.mts`), because the package is not published: it needs no
`wf install`. Your copy does not follow later versions.

`wf run store-package` prepares the npm archive; it does not publish it. See [stores](https://github.com/ambroise-leclerc/WebFront/blob/develop/docs/STORE.md).
