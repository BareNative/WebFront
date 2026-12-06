// First script of a hot preview: React Fast Refresh hooks in before react-dom is evaluated, then the module registry is
// published to the update scripts of `wf dev`. Served by the developer environment only, never part of an application.
import RefreshRuntime from 'react-refresh/runtime';
import {createHotRuntime} from './hot-runtime.mjs';

RefreshRuntime.injectIntoGlobalHook(globalThis);
globalThis.$RefreshReg$ = () => {};
globalThis.$RefreshSig$ = () => type => type;
globalThis.__webfront_hmr__ = createHotRuntime({refresh: RefreshRuntime,
    url: new URL('./app.js', globalThis.document.baseURI).href, invalidate: () => globalThis.location.reload()});
