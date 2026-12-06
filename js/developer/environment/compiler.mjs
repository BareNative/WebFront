import * as esbuild from 'esbuild-wasm';
import {bundle, bundleScript, bundleTests, bundleContext} from './bundler.mjs';
import {hotBuilder} from './hot.mjs';

const pending = new Map();
let nextId = 0;
const readProject = path => new Promise((resolve, reject) => {
    const id = ++nextId;
    pending.set(id, {resolve, reject});
    self.postMessage({type: 'read', id, path});
});
const initialized = esbuild.initialize({wasmURL: new URL('./esbuild.wasm', import.meta.url).href, worker: false});
let context, contextKey;
// Both are files of the environment beside this Worker, read for hot previews only.
let preambleText, refreshModule;
async function hotOptions() {
    preambleText ??= await fetch(new URL('./hot-preamble.js', import.meta.url).href).then(response => {
        if (!response.ok) throw new Error('Cannot read hot-preamble.js of the environment');
        return response.text();
    });
    return hotBuilder(esbuild, {preamble: preambleText,
        refresh: () => refreshModule ??= import(new URL('./refresh.mjs', import.meta.url).href)});
}
const bundlers = {build: bundle, script: bundleScript, tests: bundleTests};
self.onmessage = async ({data}) => {
    if (data.type === 'read-result') {
        const request = pending.get(data.id);
        if (!request) return;
        pending.delete(data.id);
        if (data.error) request.reject(new Error(data.error));
        else request.resolve(data.bytes);
        return;
    }
    if (!Object.hasOwn(bundlers, data.type)) return;
    try {
        await initialized;
        let files, hot, reason;
        if (data.incremental) {
            const key = JSON.stringify([data.entry, data.lock, Boolean(data.hot)]);
            if (key !== contextKey) {
                await context?.dispose();
                contextKey = undefined;
                context = await bundleContext(esbuild, {entry: data.entry, lock: data.lock, readProject, hot: data.hot && await hotOptions()});
                contextKey = key;
            }
            ({files, hot, reason} = await context.rebuild());
        } else files = await bundlers[data.type](esbuild, {...data, readProject});
        self.postMessage({type: 'result', files, hot, reason});
    } catch (error) {
        self.postMessage({type: 'error', error: error.message, diagnostics: error.errors?.map(({text, location}) => ({text, location}))});
    }
};
