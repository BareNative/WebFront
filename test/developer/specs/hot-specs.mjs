// Specs of the hot replacement of wf dev: the module registry of a preview and what the loop decides to send it. The
// real browser case, with Life React, is the `hot` part of test/web/developer-specs.mjs.
import {createHotRuntime} from '../../../js/developer/environment/hot-runtime.mjs';
import {planUpdate, updateScript} from '../../../js/developer/environment/development.mjs';
import {wantsHot, hotBuilder} from '../../../js/developer/environment/hot.mjs';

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
        const component = extra => runtime.define('view', {}, (module, exports) => { exports.View = () => 1; Object.assign(exports, extra); });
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

describe('The update channel of wf dev', () => {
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

    it('previews hot only with React or import.meta.hot, and says why it cannot', async () => {
        const inputs = {'project:main.ts': {imports: []}};
        const sources = text => new Map([['project:main.ts', encode(text)]]);
        expect(wantsHot({inputs}, sources('const a = 1;'))).toBeFalse();
        expect(wantsHot({inputs}, sources('import.meta.hot?.accept();'))).toBeTrue();
        expect(wantsHot({inputs}, sources('(import.meta as any).hot?.accept();'))).toBeTrue();
        expect(wantsHot({inputs: {'npm:react-dom@19.3.1/index.js': {}}}, new Map())).toBeTrue();
        const metafile = {inputs: {'project:main.ts': {imports: [{path: 'project:later.ts', original: './later', kind: 'dynamic-import'}]}},
            outputs: {'output/app.js': {entryPoint: 'project:main.ts', inputs: {}}}};
        const files = new Map([['app.js', encode('bundle')]]);
        const result = await hotBuilder({}, {preamble: ''}).build({files, metafile, sources: sources('import.meta.hot'), lock: {packages: {}}});
        expect(result.reason).toBe('main.ts imports ./later dynamically');
        expect(result.files).toBe(files);
    });
});
