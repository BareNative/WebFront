# @webfront/store

The browser side of `webfront::store::Store`, for any UI library. It has no dependency and is not an embedded resource.

```js
import {createStore} from '@webfront/store';
const statistics = createStore('statistics', [0, 'Waiting']);
```

`get()` reads the cached snapshot and `subscribe(listener)` calls `listener` after each change: the contract of React's
`useSyncExternalStore`. `readable.subscribe(run)` calls `run` with the value at once and after each change: the contract
of a Svelte store, also accepted by Solid's `from()`.

| Library | Adapter | Tested |
| --- | --- | --- |
| React 19.3.1 | `useStore` of `@webfront/react` | browser suite |
| Solid 1.9.9 (`wf install solid-js@1.9.9 seroval@1.3.2`) | `const value = from(statistics.readable);` | browser suite |
| Preact 10.27.2 | `useSyncExternalStore(statistics.subscribe, statistics.get)` from `preact/compat` | browser suite |
| Svelte | `$statistics` on `const statistics = createStore(...).readable;` | contract only, not run with Svelte |
| Vue | `const value = shallowRef(store.get()); onScopeDispose(store.subscribe(() => value.value = store.get()));` | not run |
| Lit | a reactive controller that calls `requestUpdate()` from `subscribe` and unsubscribes in `hostDisconnected` | not run |

A library marked "tested" is run at that version only; other versions and libraries are not qualified.

`wf run store-package` prepares the npm archive; it does not publish it. See [stores](https://github.com/ambroise-leclerc/WebFront/blob/develop/docs/STORE.md).
