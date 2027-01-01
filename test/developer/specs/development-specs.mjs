// Specs of wf dev's host side, which supplement the real-WASM browser regression in test/web/developer-specs.mjs.
import {bundleContext} from '../../../js/developer/environment/bundler.mjs';
import {observedRead, inputsChanged, compilerSession, reusedCompiler, idleCompiler, waitForPoll, buildEntries, diagnosticsText, dev, previewPage, previewHook} from '../../../js/developer/environment/development.mjs';
import {applicationPage} from '../../../js/developer/environment/embed.mjs';
import {memoryBridge} from '../memory-bridge.mjs';
import {rejects, throws, esbuild} from '../support.mjs';
import {withTimers} from '../timers.mjs';

describe('wf dev', () => {
    // Compiling the wasm of esbuild takes a while on a machine without a GPU.
    beforeAll(esbuild, 120000);

    const encode = text => new TextEncoder().encode(text);

    const lock = {format: 1, roots: {}, packages: {}};
    for (const [label, manifest, message] of [
        ['without a project', null, /No webfront.project.json: run wf init/],
        ['without an entry', {format: 1, name: 'empty', version: '0.1.0'}, /Usage: wf dev <entry.tsx>/],
    ]) it(`rejects ${label} without waiting for an interruption or starting a compiler`, async () => {
        const {bridge} = memoryBridge(new Map(manifest ? [['webfront.project.json', encode(JSON.stringify(manifest))]] : []));
        const controller = new AbortController();
        // Bound the regression: the broken command stays in its polling loop until this aborts it.
        const timer = setTimeout(() => controller.abort(), 1000);
        const states = [], output = [];
        const frame = new EventTarget();
        frame.addEventListener('webfront-dev-status', event => states.push(event.detail.state));
        const worker = spyOn(globalThis, 'Worker').and.throwError('The compiler must not start');
        try {
            await rejects(dev([], {bridge, signal: controller.signal, preview: frame, write: text => output.push(text)}), message);
            expect(controller.signal.aborted).toBe(false);
            expect(worker).not.toHaveBeenCalled();
            expect(states.at(-1)).toBe('stopped');
            expect(output).toEqual([]);
        } finally { clearTimeout(timer); controller.abort(); }
    });

    it('keeps watching when the manifest is malformed at startup', async () => {
        const {bridge} = memoryBridge(new Map([['webfront.project.json', encode('{not json')]]));
        const controller = new AbortController();
        const states = [], output = [];
        const frame = new EventTarget();
        frame.addEventListener('webfront-dev-status', event => {
            states.push(event.detail.state);
            if (event.detail.state === 'failed') controller.abort();
        });
        const worker = spyOn(globalThis, 'Worker').and.throwError('The compiler must not start');
        const timer = setTimeout(() => controller.abort(), 5000);
        try {
            await dev([], {bridge, signal: controller.signal, preview: frame, write: text => output.push(text)}).then(
                () => fail('dev must not resolve'), () => {});
            expect(states).toContain('failed');
            expect(output.join('')).not.toBe('');
            expect(worker).not.toHaveBeenCalled();
        } finally { clearTimeout(timer); controller.abort(); }
    });

    it('one esbuild context reads changed imports, reports syntax errors and recovers', async () => {
        const files = new Map([['main.ts', encode("import {value} from './value'; console.log(value)")], ['value.ts', encode('export const value = 1')]]);
        const context = await bundleContext(await esbuild(), {entry: 'main.ts', lock, readProject: async path => {
            if (!files.has(path)) throw new Error('missing');
            return files.get(path);
        }});
        try {
            const text = async () => new TextDecoder().decode((await context.rebuild()).files.get('app.js'));
            expect(await text()).toMatch(/console.log\(1\)/);
            files.set('value.ts', encode('export const value = 2'));
            expect(await text()).toMatch(/console.log\(2\)/);
            files.set('value.ts', encode('export const value = ;'));
            await rejects(text(), error => diagnosticsText(error).includes('value.ts:1:'));
            files.set('value.ts', encode('export const value = 3'));
            expect(await text()).toMatch(/console.log\(3\)/);
        } finally { await context.dispose(); }
    }, 60000);

    it('polling compares read-time bytes and missing probes and ignores unrelated writes', async () => {
        const {bridge, storage: files} = memoryBridge(new Map([['ui/main.ts', encode('one')]]));
        const observed = new Map(), budget = {bytes: 0};
        await observedRead(bridge, 'ui/main.ts', observed, budget);
        await rejects(observedRead(bridge, 'ui/new.ts', observed, budget), /Cannot read project file/);
        expect(await inputsChanged(bridge, observed)).toBe(false);
        files.set('unrelated.ts', encode('ignored'));
        expect(await inputsChanged(bridge, observed)).toBe(false);
        files.set('ui/main.ts', encode('two'));
        expect(await inputsChanged(bridge, observed)).toBe(true);
        await observedRead(bridge, 'ui/main.ts', observed, {bytes: 0});
        files.set('ui/new.ts', encode('created'));
        expect(await inputsChanged(bridge, observed)).toBe(true);
        await observedRead(bridge, 'ui/new.ts', observed, {bytes: 0});
        files.delete('ui/main.ts');
        expect(await inputsChanged(bridge, observed)).withContext('deletion is a change').toBe(true);
    });

    it('a polling pass bounds bytes and paths, reports non-missing failures', async () => {
        const {bridge} = memoryBridge(new Map([['main.ts', encode('file')]]));
        await rejects(observedRead(bridge, 'main.ts', new Map(), {bytes: 32 * 1024 * 1024}), /32 MiB/);
        const paths = new Map(Array.from({length: 1024}, (_, n) => [`file-${n}`, 'missing']));
        await rejects(observedRead(bridge, 'extra', paths, {bytes: 0}), /1024 input paths/);
        const broken = {cppFunction: () => async () => { throw new Error('Connection closed'); }};
        await rejects(inputsChanged(broken, new Map([['file', 'old']])), /Connection closed/);
    });

    it('an interruption terminates an active compiler, rejects once, and drops late read answers', async () => {
        let callback, terminated = 0;
        const messages = [];
        const worker = {postMessage: message => messages.push(message), terminate: () => ++terminated,
            set onmessage(value) { callback = value; }};
        const controller = new AbortController();
        const session = compilerSession({cppFunction: () => () => new Promise(() => {})}, controller.signal, () => worker);
        const pending = session.rebuild({entry: 'main.ts', lock});
        callback({data: {type: 'read', id: 1, path: 'main.ts'}});
        controller.abort();
        await rejects(pending, error => error.exitCode === 130);
        callback({data: {type: 'result', files: new Map()}});
        session.close();
        expect(terminated).toBe(1);
        expect(messages.length).toBe(1);
        await rejects(session.rebuild({entry: 'main.ts', lock}), error => error.exitCode === 130);
        await rejects(waitForPoll(controller.signal), error => error.exitCode === 130);
    });

    it('a compiler session reuses its Worker and serializes rebuilds', async () => {
        let callback;
        const worker = {postMessage() {}, terminate() {}, set onmessage(value) { callback = value; }};
        const session = compilerSession({}, undefined, () => worker);
        try {
            const first = session.rebuild({entry: 'one', lock});
            await rejects(session.rebuild({entry: 'two', lock}), /already running/);
            callback({data: {type: 'result', files: new Map([['app.js', encode('one')]])}});
            expect((await first).size).toBe(1);
            const second = session.rebuild({entry: 'two', lock});
            callback({data: {type: 'error', error: 'syntax', diagnostics: [{text: 'bad', location: {file: 'project:two.ts', line: 4, column: 2}}]}});
            await rejects(second, error => diagnosticsText(error).startsWith('two.ts:4:3: bad'));
        } finally { session.close(); }
    });

    // A Worker that the spec answers for; `workers` holds each one created.
    const compilerWorkers = () => {
        const workers = [];
        return {workers, create() {
            const worker = {messages: [], terminated: 0, postMessage: message => worker.messages.push(message), terminate: () => ++worker.terminated,
                answer: data => worker.onmessage({data})};
            workers.push(worker);
            return worker;
        }};
    };
    const built = {type: 'result', files: new Map([['app.js', encode('built')]])};

    it('builds that follow each other share one compiler Worker, also after a build with diagnostics', async () => {
        const {workers, create} = compilerWorkers();
        const compile = reusedCompiler(create);
        await withTimers([idleCompiler], async clock => {
            const first = compile({}, {type: 'build', entry: 'one'});
            workers[0].answer(built);
            expect((await first).size).toBe(1);
            const second = compile({}, {type: 'tests', specs: []});
            workers[0].answer({type: 'error', error: 'syntax', diagnostics: [{text: 'bad'}]});
            await rejects(second, error => error.diagnostics[0].text === 'bad');
            const third = compile({}, {type: 'script', entry: 'three'});
            workers[0].answer(built);
            await third;
            expect(workers.length).toBe(1);
            expect(workers[0].messages.map(message => message.type)).toEqual(['build', 'tests', 'script']);
            expect(workers[0].terminated).toBe(0);
            expect(clock.pending()).toBe(1);
            clock.fire(idleCompiler);
            expect(workers[0].terminated).toBe(1);
        });
    });

    it('a compiler Worker that did not answer, or failed without diagnostics, never serves again', async () => {
        const {workers, create} = compilerWorkers();
        const compile = reusedCompiler(create);
        const controller = new AbortController();
        const interrupted = compile({}, {type: 'build'}, controller.signal);
        controller.abort(new Error('Interrupted here'));
        await rejects(interrupted, /Interrupted here/);
        const crashed = compile({}, {type: 'build'});
        workers[1].onerror({message: 'out of memory'});
        await rejects(crashed, /out of memory/);
        const broken = compile({}, {type: 'build'});
        workers[2].answer({type: 'error', error: 'The service was stopped'});
        await rejects(broken, /service was stopped/);
        await withTimers([120000], async clock => {
            const late = compile({}, {type: 'build'});
            clock.fire(120000);
            await rejects(late, /timed out/);
        });
        expect(workers.map(worker => worker.terminated)).toEqual([1, 1, 1, 1]);
        await rejects(compile({}, {type: 'build'}, controller.signal), /Interrupted here/);
        expect(workers.length).toBe(4);
    });

    it('two builds at the same time have a compiler Worker each, and one of them is kept', async () => {
        const {workers, create} = compilerWorkers();
        const compile = reusedCompiler(create);
        await withTimers([idleCompiler], async clock => {
            const both = [compile({}, {type: 'build'}), compile({}, {type: 'build'})];
            workers[0].answer(built);
            workers[1].answer(built);
            await Promise.all(both);
            expect(workers.map(worker => worker.terminated)).toEqual([0, 1]);
            clock.fire(idleCompiler);
            expect(workers.map(worker => worker.terminated)).toEqual([1, 1]);
        });
    });

    it('only the page of a preview announces its window, before the application\'s scripts', () => {
        const decode = bytes => new TextDecoder().decode(bytes);
        const files = new Map([['app.js', encode('')], ['app.css', encode('')]]);
        const page = decode(previewPage(files));
        expect(page.indexOf(previewHook)).toBeGreaterThan(0);
        expect(page.indexOf(previewHook)).toBeLessThan(page.indexOf('<script src="/WebFront.js">'));
        expect(page.indexOf(previewHook)).toBeLessThan(page.indexOf('<link rel="stylesheet"'));
        expect(page.replace(previewHook, '')).toBe(decode(applicationPage(files)));
        expect(decode(applicationPage(files))).not.toContain('webfront-preview-window');
    });

    it('build selects one explicit entry or every declared entry', () => {
        expect(buildEntries({entries: {main: 'ui/main.ts'}})).toEqual([['', 'ui/main.ts']]);
        expect(buildEntries({entries: {one: 'one.ts', two: 'two.ts'}})).toEqual([['one', 'one.ts'], ['two', 'two.ts']]);
        expect(buildEntries({entries: {one: 'one.ts', two: 'two.ts'}}, 'two')).toEqual([['', 'two.ts']]);
        expect(buildEntries({entries: {'app:one': 'one.ts', 'app..two': 'two.ts', CON: 'three.ts'}})).toEqual([['app%3Aone', 'one.ts'], ['app%2E%2Etwo', 'two.ts'], ['%43ON', 'three.ts']]);
        throws(() => buildEntries(null), /Usage: wf build/);
    });


    it('an interruption during commit still displays the committed preview before stopping dev', async () => {
        const project = memoryBridge(new Map([['webfront.project.json', encode(JSON.stringify({
            format: 1, name: 'commit-race', version: '0.1.0', entries: {main: 'main.ts'},
        }))]]));
        const controller = new AbortController();
        const bridge = {cppFunction: name => async (...args) => {
            const result = await project.bridge.cppFunction(name)(...args);
            // The native commit has completed, but its acknowledgement has not reached dev yet.
            if (name === 'webfront.developer.commit') controller.abort();
            return result;
        }};
        let terminated = 0;
        const previousWorker = globalThis.Worker;
        globalThis.Worker = class {
            postMessage(message) {
                if (message.type === 'build') queueMicrotask(() => this.onmessage({data: {
                    type: 'result', files: new Map([['app.js', encode('console.log("committed")')]]),
                }}));
            }
            terminate() { ++terminated; }
        };
        const navigations = [];
        const frame = {hidden: true, contentDocument: null, contentWindow: {location: {replace: url => navigations.push(url)}},
            addEventListener() {}, removeEventListener() {}};
        try {
            await rejects(dev([], {bridge, signal: controller.signal, preview: frame}), error => error.exitCode === 130);
            expect(project.storage.get('.webfront/developer/preview/app.js')).toEqual(encode('console.log("committed")'));
            expect(navigations.length).withContext('a completed publication must be displayed even when an interruption arrived during commit').toBe(1);
            expect(navigations[0]).toMatch(/^\/webfront\/developer\/preview\/index.html\?build=/);
            expect(frame.hidden).toBe(false);
            expect(project.pending()).toBe(0);
            expect(terminated).toBe(1);
        } finally {
            if (previousWorker === undefined) delete globalThis.Worker;
            else globalThis.Worker = previousWorker;
        }
    });
});
