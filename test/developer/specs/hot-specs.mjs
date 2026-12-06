// Specs of the hot replacement of wf dev: the module registry of a preview and what the loop decides to send it. The
// real browser case, with Life React, is the `hot` part of test/web/developer-specs.mjs.
import {createHotRuntime} from '../../../js/developer/environment/hot-runtime.mjs';
import {planUpdate, updateScript} from '../../../js/developer/environment/development.mjs';
import {wantsHot, hotBuilder} from '../../../js/developer/environment/hot.mjs';
import {bundleContext} from '../../../js/developer/environment/bundler.mjs';
import {packageRoot} from '../../../js/developer/environment/paths.mjs';
import {esbuild} from '../support.mjs';

const encode = text => new TextEncoder().encode(text);

describe('The hot module registry', () => {
    // main imports view imports helper; each factory counts its runs.
    const application = ({accept = () => {}, refresh} = {}) => {
        const runs = {main: 0, view: 0, helper: 0}, seen = [];
        const runtime = createHotRuntime({refresh});
        const helper = value => runtime.define('helper', {}, (module, exports) => { ++runs.helper; exports.value = value; });
        const view = () => runtime.define('view', {'./helper': 'helper', './style.css': null, react: 'npm:react'},
            (module, exports, imports, hot) => {
                ++runs.view;
                imports('./style.css');
                seen.push([imports('react').name, imports('./helper').value, hot.data.kept]);
                hot.dispose(data => { data.kept = runs.view; });
                accept(hot);
            });
        runtime.vendor('npm:react', () => ({name: 'react'}));
        helper(1);
        view();
        runtime.define('main', {'./view': 'view'}, (module, exports, imports) => { ++runs.main; imports('./view'); });
        runtime.start('main');
        return {runtime, runs, seen, helper, view};
    };

    it('runs the changed module again up to the one that accepts, with what dispose kept', () => {
        const {runtime, runs, seen, helper} = application({accept: hot => hot.accept()});
        helper(2);
        expect(runtime.update(['helper'], 1)).toEqual({revision: 1, applied: true});
        expect(runs).toEqual({main: 1, view: 2, helper: 2});
        expect(seen).toEqual([['react', 1, undefined], ['react', 2, 1]]);
        helper(3);
        expect(runtime.update(['helper'], 2).applied).toBe(true);
        expect(seen[2]).toEqual(['react', 3, 2]);
    });

    it('asks for a reload when no module accepts, without disposing anything', () => {
        const {runtime, runs, helper} = application();
        helper(2);
        expect(runtime.update(['helper'], 1)).toEqual({revision: 1, applied: false, reason: 'main does not accept updates'});
        expect(runs).toEqual({main: 1, view: 1, helper: 1});
    });

    // Modules given with their imports, the first one the entry; each factory imports them all.
    const graph = (modules, accepting = []) => {
        const runtime = createHotRuntime(), runs = {};
        const define = id => runtime.define(id, Object.fromEntries(modules[id].map(other => [other, other])), (module, exports, imports, hot) => {
            runs[id] = (runs[id] ?? 0) + 1;
            if (accepting.includes(id)) hot.accept();
            modules[id].forEach(imports);
        });
        Object.keys(modules).forEach(define);
        runtime.start(Object.keys(modules)[0]);
        return {runtime, runs, define};
    };

    it('reloads for an import cycle that reaches no module accepting', () => {
        for (const [modules, accepting, changed] of [
            [{main: ['a'], a: ['main']}, [], 'a'],
            [{main: ['a'], a: ['main']}, [], 'main'],
            [{main: ['a'], a: ['b'], b: ['a']}, [], 'b'],
            [{main: ['a', 'view'], a: ['main'], view: ['a']}, ['view'], 'a'],
        ]) {
            const {runtime, runs, define} = graph(modules, accepting), before = {...runs};
            define(changed);
            expect(runtime.update([changed], 1).applied).withContext(JSON.stringify(modules)).toBeFalse();
            expect(runs).toEqual(before);
        }
    });

    it('reloads for a cycle that an update detached, and replaces a cycle under a module accepting', () => {
        const modules = {main: ['view'], view: ['a'], a: ['b'], b: ['a']};
        const {runtime, runs, define} = graph(modules, ['view']);
        define('b');
        expect(runtime.update(['b'], 1).applied).toBeTrue();
        expect(runs).toEqual({main: 1, view: 2, a: 2, b: 2});
        modules.view = [];
        define('view');
        expect(runtime.update(['view'], 2).applied).toBeTrue();
        define('b');
        expect(runtime.update(['b'], 3).applied).toBeFalse();
    });

    it('disposes every affected module before any runs again', () => {
        const runtime = createHotRuntime(), log = [];
        const define = (id, other, accepts) => runtime.define(id, other ? {[other]: other} : {}, (module, exports, imports, hot) => {
            log.push(`run ${id}`);
            hot.dispose(() => log.push(`dispose ${id}`));
            if (accepts) hot.accept();
            if (other) imports(other);
        });
        define('main', 'view');
        define('view', 'helper', true);
        define('helper');
        runtime.start('main');
        log.length = 0;
        expect(runtime.update(['helper'], 1).applied).toBeTrue();
        expect(log).toEqual(['dispose helper', 'dispose view', 'run view', 'run helper']);
    });

    it('asks for a reload when the new version fails or refuses', () => {
        const failing = application({accept: hot => hot.accept()});
        failing.runtime.define('helper', {}, () => { throw new Error('boom'); });
        expect(failing.runtime.update(['helper'], 1).reason).toBe('boom');
        let runs = 0;
        const refusing = application({accept: hot => { hot.accept(); if (++runs > 1) hot.invalidate(); }});
        refusing.view();
        expect(refusing.runtime.update(['view'], 1).reason).toBe('view refused the update');
    });

    it('replaces a module of components only, and reloads when it exports anything else', () => {
        let refreshes = 0;
        const refresh = {register() {}, createSignatureFunctionForTransform: () => type => type,
            isLikelyComponentType: value => typeof value === 'function', performReactRefresh: () => ++refreshes};
        const runtime = createHotRuntime({refresh});
        const component = extra => runtime.define('view', {}, (module, exports, imports, hot, url, register) => {
            exports.View = () => 1;
            register(exports.View, 'View');
            Object.assign(exports, extra);
        });
        component({});
        runtime.define('main', {'./view': 'view'}, (module, exports, imports) => { imports('./view'); });
        runtime.start('main');
        component({});
        expect(runtime.update(['view'], 1).applied).toBe(true);
        expect(refreshes).toBe(1);
        component({limit: 3});
        expect(runtime.update(['view'], 2).reason).toBe('view no longer exports the same components only');
    });
});

describe('A module of components Fast Refresh did not register', () => {
    const refresh = {register() {}, createSignatureFunctionForTransform: () => type => type,
        isLikelyComponentType: value => typeof value === 'function', performReactRefresh() {}};
    // view registers its export as `family`, or not at all; main imports it.
    const application = family => {
        const runtime = createHotRuntime({refresh});
        const view = name => runtime.define('view', {}, (module, exports, imports, hot, url, register) => {
            exports.View = () => 1;
            if (name) register(exports.View, name);
        });
        view(family);
        runtime.define('main', {'./view': 'view'}, (module, exports, imports) => { imports('./view'); });
        runtime.start('main');
        return {runtime, view};
    };

    it('accepts no update, whichever version lacks the registration', () => {
        for (const [before, after, reason] of [
            [null, null, 'main does not accept updates'],
            [null, 'View', 'main does not accept updates'],
            ['View', null, 'view no longer exports the same components only'],
            ['View', 'Other', 'view no longer exports the same components only'],
        ]) {
            const {runtime, view} = application(before);
            view(after);
            expect(runtime.update(['view'], 1)).withContext(`${before} -> ${after}`).toEqual({revision: 1, applied: false, reason});
        }
    });
});

describe('The update channel of wf dev', () => {
    beforeAll(esbuild, 120000);
    const build = (modules, {base = 'vendor', css = 'a', asset = 'x'} = {}) => Object.assign(new Map([
        ['app.js', encode(Object.values(modules).join(''))], ['app.css', encode(css)], ['assets/a.png', encode(asset)],
    ]), {hot: {base, modules}});

    it('sends the changed modules of a hot preview with the same packages', () => {
        const before = build({'project:a': 'a1', 'project:b': 'b1'});
        const after = build({'project:a': 'a1', 'project:b': 'b2', 'project:c': 'c1'});
        expect(planUpdate(before, after)).toEqual({changed: ['project:b', 'project:c'], stylesheet: false});
        expect(planUpdate(before, build({'project:a': 'a2'}, {css: 'b'}))).toEqual({changed: ['project:a'], stylesheet: true});
        expect(new TextDecoder().decode(updateScript(after, ['project:b'], 7)))
            .toBe('b2__webfront_hmr__.update(["project:b"], 7);\n');
    });

    it('reloads for new packages, a changed asset, an ordinary build or nothing to send', () => {
        const before = build({'project:a': 'a1'});
        const changed = {'project:a': 'a2'};
        expect(planUpdate(undefined, before)).toBeNull();
        expect(planUpdate(before, build(changed, {base: 'other'}))).toBeNull();
        expect(planUpdate(before, build(changed, {asset: 'y'}))).toBeNull();
        expect(planUpdate(before, new Map(before))).toBeNull();
        expect(planUpdate(before, build({'project:a': 'a1'}))).toBeNull();
    });

    it('links what is imported only under import.meta.hot or in development', async () => {
        const files = new Map(Object.entries({
            'main.ts': "import {tool} from './tool'; import {check} from './check';\n"
                + "if ((import.meta as any).hot) { document.title = tool; (import.meta as any).hot.accept(); }\n"
                + "if (process.env.NODE_ENV !== 'production') document.title = check;\n",
            'tool.ts': "export const tool = 'tool';\n", 'check.ts': "export const check = 'check';\n",
        }).map(([path, text]) => [path, encode(text)]));
        const compiler = await esbuild(), reads = [];
        const context = await bundleContext(compiler, {entry: 'main.ts', lock: {format: 1, roots: {}, packages: {}},
            hot: hotBuilder(compiler, {preamble: ''}), readProject: async path => {
                if (!files.has(path)) throw new Error('missing');
                reads.push(path);
                return files.get(path);
            }});
        try {
            const result = await context.rebuild();
            expect(result.reason).toBeUndefined();
            expect(Object.keys(result.hot.modules).sort()).toEqual(['project:check.ts', 'project:main.ts', 'project:tool.ts']);
            expect(result.hot.modules['project:main.ts']).toContain('"./tool":"project:tool.ts"');
            expect(reads.sort()).toEqual(['check.ts', 'main.ts', 'tool.ts']);
        } finally { await context.dispose(); }
    }, 60000);

    it('gives every import of a file that is not a script the value the ordinary bundle gives', async () => {
        // A stylesheet, also one named as a CSS module, exports an empty object: there are no CSS Modules. Two files of the
        // same name and content share one published asset.
        const files = new Map(Object.entries({
            'main.ts': "import first from './x/icon.bin'; import second from './y/icon.bin'; import bare from './x/bare';\n"
                + "import styles from './a.module.css'; import * as sheet from './b.css';\n"
                + "import data, {word} from './data.json'; import text from './note.txt';\n"
                + "(globalThis as any).hotValues = JSON.stringify([first, second, bare, styles, sheet.default, data, word, text]);\n"
                + "(import.meta as any).hot?.accept();\n",
            'x/icon.bin': 'same', 'y/icon.bin': 'same', 'x/bare': 'bare', 'a.module.css': '.title { color: red; }',
            'b.css': '.other { color: blue; }', 'data.json': '{"word": "json"}', 'note.txt': 'note',
        }).map(([path, content]) => [path, encode(content)]));
        const compiler = await esbuild();
        const options = {entry: 'main.ts', lock: {format: 1, roots: {}, packages: {}}, readProject: async path => {
            if (!files.has(path)) throw new Error('missing');
            return files.get(path);
        }};
        const run = async hot => {
            const context = await bundleContext(compiler, {...options, hot});
            try {
                const result = await context.rebuild();
                expect(result.reason).toBeUndefined();
                const code = new TextDecoder().decode(result.files.get('app.js'));
                new Function('__webfront_hmr__', code)(hot && createHotRuntime());
                return globalThis.hotValues;
            } finally { delete globalThis.hotValues; await context.dispose(); }
        };
        const shipped = await run();
        expect(shipped).toContain('./assets/icon-');
        expect(await run(hotBuilder(compiler, {preamble: ''}))).toBe(shipped);
    }, 60000);

    it('rebuilds the packages when one of their files changes under the same lock', async () => {
        const lock = {format: 1, roots: {lib: {requested: '1.0.0', id: 'lib@1.0.0'}}, packages: {'lib@1.0.0': {name: 'lib', version: '1.0.0',
            key: 'lib-key', manifest: {name: 'lib', main: 'index.js'}, files: ['index.js', 'word.js'], dependencies: {}}}};
        const files = new Map(Object.entries({
            'main.ts': "import {word} from 'lib'; document.title = word; (import.meta as any).hot?.accept();\n",
            [`${packageRoot}/lib-key/index.js`]: "export {word} from './word.js';\n",
            [`${packageRoot}/lib-key/word.js`]: "export const word = 'former';\n",
        }).map(([path, content]) => [path, encode(content)]));
        const compiler = await esbuild();
        const context = await bundleContext(compiler, {entry: 'main.ts', lock, hot: hotBuilder(compiler, {preamble: ''}), readProject: async path => {
            if (!files.has(path)) throw new Error('missing');
            return files.get(path);
        }});
        try {
            const former = await context.rebuild();
            expect(former.reason).toBeUndefined();
            expect((await context.rebuild()).hot.base).toBe(former.hot.base);
            // A file the project does not import itself.
            files.set(`${packageRoot}/lib-key/word.js`, encode("export const word = 'edited';\n"));
            const edited = await context.rebuild();
            expect(new TextDecoder().decode(edited.files.get('app.js'))).toContain('edited');
            expect(planUpdate(Object.assign(former.files, {hot: former.hot}), Object.assign(edited.files, {hot: edited.hot}))).toBeNull();
        } finally { await context.dispose(); }
    }, 60000);

    it('previews hot only with React or import.meta.hot, and says why it cannot', async () => {
        const inputs = {'project:main.ts': {imports: []}};
        const sources = text => new Map([['project:main.ts', encode(text)]]);
        expect(wantsHot({inputs}, sources('const a = 1;'))).toBeFalse();
        expect(wantsHot({inputs}, sources('import.meta.hot?.accept();'))).toBeTrue();
        expect(wantsHot({inputs}, sources('(import.meta as any).hot?.accept();'))).toBeTrue();
        expect(wantsHot({inputs: {'npm:react-dom@19.3.1/index.js': {}}}, new Map())).toBeTrue();
        const metafile = {inputs: {'project:main.ts': {imports: [{path: 'https://example.com/x.js', external: true}]}},
            outputs: {'output/app.js': {entryPoint: 'project:main.ts', inputs: {}}}};
        const files = new Map([['app.js', encode('bundle')]]);
        const result = await hotBuilder({}, {preamble: ''}).build({files, metafile, sources: sources('import.meta.hot'), lock: {packages: {}}});
        expect(result.reason).toBe('main.ts imports https://example.com/x.js, which a hot preview cannot link');
        expect(result.files).toBe(files);
    });

    // The project's files as a hot preview: its result, and what running its app.js in a registry gave.
    const preview = async (sources, entry = 'main.ts') => {
        const files = new Map(Object.entries(sources).map(([path, text]) => [path, encode(text)]));
        const compiler = await esbuild();
        const context = await bundleContext(compiler, {entry, lock: {format: 1, roots: {}, packages: {}},
            hot: hotBuilder(compiler, {preamble: ''}), readProject: async path => {
                if (!files.has(path)) throw new Error('missing');
                return files.get(path);
            }});
        try {
            const result = await context.rebuild();
            if (result.reason !== undefined) return {result};
            const runtime = createHotRuntime();
            new Function('__webfront_hmr__', new TextDecoder().decode(result.files.get('app.js')))(runtime);
            return {result, runtime};
        } finally { await context.dispose(); }
    };

    it('links a literal dynamic import and replaces the module it loads', async () => {
        const {result, runtime} = await preview({
            'main.ts': "(import.meta as any).hot?.accept();\n"
                + "(globalThis as any).hotLater = import('./later').then(later => later.word);\n",
            'later.ts': "export const word = 'later';\n",
        });
        try {
            expect(result.reason).toBeUndefined();
            expect(result.hot.modules['project:main.ts']).toContain('"./later":"project:later.ts"');
            expect(await globalThis.hotLater).toBe('later');
            // The module loaded by import() is replaced, and its importer, which accepts, imports it again.
            runtime.define('project:later.ts', {}, (module, exports) => { exports.word = 'edited'; });
            expect(runtime.update(['project:later.ts'], 1).applied).toBeTrue();
            expect(await globalThis.hotLater).toBe('edited');
        } finally { delete globalThis.hotLater; }
    }, 60000);

    it('reloads when a module that an update loads with import() fails unhandled, not when its importer handles it', async () => {
        // The window's unhandledrejection, which a spec cannot let happen for real: an event target stands in for it.
        const rejections = new EventTarget();
        let reloads = 0, loading;
        const runtime = createHotRuntime({invalidate: () => ++reloads, rejections});
        runtime.define('later', {}, () => {});
        runtime.define('main', {'./later': 'later'}, (module, exports, require, hot, url, register, signature, load) => {
            hot.accept();
            loading = load('./later');
        });
        runtime.start('main');
        await loading;
        runtime.define('later', {}, () => { throw new Error('broken'); });
        expect(runtime.update(['later'], 1).applied).toBeTrue();
        const error = await loading.then(() => null, failure => failure);  // handled here, by the spec
        expect(error?.message).toBe('broken');
        expect(reloads).toBe(0);
        // What the window tells of a promise derived from it that nobody handled: the same error.
        const unhandled = Object.assign(new Event('unhandledrejection'), {promise: loading, reason: error});
        rejections.dispatchEvent(unhandled);
        expect(reloads).toBe(1);
    });
    it('gives the namespace of a callable CommonJS module loaded by import() its properties', async () => {
        const runtime = createHotRuntime();
        const lib = Object.defineProperty(Object.assign(() => 'called', {helper: 'helper'}), 'hidden', {value: 'hidden', enumerable: false});
        runtime.vendor('npm:lib', () => lib);
        let loaded;
        runtime.define('main', {lib: 'npm:lib'}, (module, exports, require, hot, url, register, signature, load) => { loaded = load('lib'); });
        runtime.start('main');
        const namespace = await loaded;
        expect(namespace.helper).toBe('helper');
        expect(namespace.hidden).toBe('hidden');
        lib.helper = 'changed';  // a live binding, as in the bundle
        expect(namespace.helper).toBe('changed');
        expect(namespace.default()).toBe('called');
    });
    it('leaves an import of a computed specifier to the browser, as the bundle does, whatever its value', async () => {
        // The computed specifier names a module of the build: still the browser's, which cannot find the source file.
        const {result, runtime} = await preview({
            'main.ts': "(import.meta as any).hot?.accept();\nconst name = './later';\n"
                + "(globalThis as any).hotComputed = import(name).then(module => module.word, error => String(error));\n"
                + "(globalThis as any).hotText = `import('./later')` + ' / ' + {} / 2;\n"
                + "(globalThis as any).hotLiteral = import('./later').then(later => later.word);\n",
            'later.ts': "export const word = 'later';\n",
        });
        try {
            expect(result.reason).toBeUndefined();
            expect(runtime).toBeDefined();
            expect(await globalThis.hotComputed).not.toBe('later');
            expect(await globalThis.hotComputed).not.toContain('hot preview');
            expect(await globalThis.hotLiteral).toBe('later');
            expect(globalThis.hotText).toBe("import('./later') / NaN");
        } finally { delete globalThis.hotComputed; delete globalThis.hotLiteral; delete globalThis.hotText; }
    }, 60000);

    it('keeps the ordinary bundle for a module whose text looks like a lowered import()', async () => {
        const {result} = await preview({
            'main.ts': "(import.meta as any).hot?.accept();\nconst text = 'Promise.resolve().then(() => ' + 'req' + 'uire(';\n"
                + "void import('./later');\n(globalThis as any).hotText = text;\n",
            'later.ts': "export const word = 'later';\n",
        });
        delete globalThis.hotText;
        expect(result.reason).toBe('main.ts contains the text esbuild writes for import()');
    }, 60000);
});