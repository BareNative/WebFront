// The hot build of `wf dev`: from the metafile of the ordinary build, each project module becomes a factory of the hot
// registry (hot-runtime.mjs) and the packages one vendor script, so that an edit replaces only the modules it changed.
// What the registry cannot express keeps the ordinary bundle, which is reloaded as a whole.
import {virtualPluginWith} from './bundler.mjs';

const decoder = new TextDecoder(), encoder = new TextEncoder();
const scripts = /\.(tsx?|jsx?|mjs|cjs|json)$/;
const loaderOf = path => ({mjs: 'js', cjs: 'js'})[path.split('.').pop()] ?? path.split('.').pop();
const unsupported = reason => Object.assign(new Error(reason), {unsupported: true});

// What esbuild writes for an import() once dynamic imports are lowered (format cjs, `dynamic-import` unsupported), with and
// without its interop helper. A string literal specifier is a module of the build: it becomes the registry's __wfImport; any
// other is the browser's: __wfNative. Each keeps as many opening parentheses, so that the closing ones esbuild wrote after
// the specifier still balance: __wfImport((("./module"))).
const loweredImport = /Promise\.resolve\(\)\.then\(\(\) => (__toESM\()?require\((?=(["']?))/g;
const registryImports = code => code.replace(loweredImport, (match, helper, quote) =>
    (quote ? '__wfImport' : '__wfNative') + (helper ? '(((' : '(('));
const occurrences = text => text.match(loweredImport)?.length ?? 0;
/** The paths of the packages the project imports, as one script that declares each of them lazily. */
async function vendorScript(esbuild, {targets, lock, packages, readProject}) {
    const contents = targets.map(id => `__webfront_hmr__.vendor(${JSON.stringify(id)}, () => require(${JSON.stringify(`webfront-vendor:${id}`)}));`).join('\n');
    const entry = {name: 'webfront-vendor', setup(build) {
        build.onResolve({filter: /^webfront-vendor-entry$/}, () => ({path: 'entry', namespace: 'webfront-vendor'}));
        build.onLoad({filter: /.*/, namespace: 'webfront-vendor'}, () => ({contents, loader: 'js'}));
        build.onResolve({filter: /^webfront-vendor:/}, args => ({path: args.path.slice('webfront-vendor:npm:'.length), namespace: 'npm'}));
    }};
    const result = await esbuild.build({entryPoints: ['webfront-vendor-entry'], bundle: true, write: false,
        outdir: '/output', entryNames: 'vendor', assetNames: 'assets/[name]-[hash]', format: 'iife', platform: 'browser',
        target: 'es2020', jsx: 'automatic', minify: true, legalComments: 'inline',
        define: {'process.env.NODE_ENV': '"development"', 'import.meta.hot': 'undefined'},
        plugins: [entry, virtualPluginWith(lock, packages, readProject, new Map())]});
    return decoder.decode(result.outputFiles.find(file => file.path.endsWith('.js')).contents);
}

// The published copy of a file that is not a script: assets/<name>-<hash><extension> with the same bytes. The metafile
// cannot tell: files of the same name and content share one output, which lists only one of them.
function publishedAsset(files, id, bytes) {
    const file = id.split(/[/:]/).pop(), dot = file.lastIndexOf('.');
    const [name, extension] = dot > 0 ? [file.slice(0, dot), file.slice(dot)] : [file, ''];
    for (const [path, content] of files) {
        if (path.startsWith(`assets/${name}-`) && path.endsWith(extension) && /^[A-Z0-9]{8}$/.test(path.slice(`assets/${name}-`.length, path.length - extension.length))
            && content.length === bytes.length && content.every((byte, index) => byte === bytes[index])) return `./${path}`;
    }
    throw unsupported(`${id.slice(8)} has no published file`);
}

// The project modules reached from the entry, with the module id of each of their imports, and the packages they import.
function moduleGraph(metafile) {
    const entry = Object.values(metafile.outputs).find(output => output.entryPoint)?.entryPoint;
    if (!entry?.startsWith('project:')) throw unsupported('The entry is not a module of the project');
    const modules = new Map(), targets = new Set(), queue = [entry];
    for (let index = 0; index < queue.length; ++index) {
        const id = queue[index];
        if (modules.has(id)) continue;
        const deps = {};
        modules.set(id, deps);
        if (!scripts.test(id)) continue;
        for (const {path, original, external} of metafile.inputs[id].imports) {
            if (external || original === undefined) throw unsupported(`${id.slice(8)} imports ${path}, which a hot preview cannot link`);
            // A literal import() is a dependency like the others, loaded by the registry (see factory()). An import() of a
            // computed specifier names no module of the build: the registry leaves it to the browser, as in the bundle.
            if (path.startsWith('empty:') || path.endsWith('.css')) deps[original] = null;
            else {
                deps[original] = path;
                if (path.startsWith('npm:')) targets.add(path);
                else queue.push(path);
            }
        }
    }
    return {entry, modules, targets: [...targets].sort()};
}

/**
 * Whether a build is previewed hot: it uses React (Fast Refresh), or one of its modules uses import.meta.hot.
 */
export function wantsHot(metafile, sources) {
    return Object.keys(metafile.inputs).some(id => id.startsWith('npm:react-dom@'))
        || [...sources].some(([id, bytes]) => id.startsWith('project:') && scripts.test(id) && usesImportMetaHot(decoder.decode(bytes)));
}
// Also when TypeScript casts it, as in (import.meta as any).hot; a false positive only previews through the registry.
const usesImportMetaHot = source => /\bimport\.meta\b/.test(source) && /\.hot\b/.test(source);

/**
 * One hot builder per compiler context; it keeps what it transformed and the vendor script. build() answers
 * {files, hot: {base, modules}} where `files` is the build with app.js replaced, or {files, reason} when the preview
 * cannot be hot.
 */
export function hotBuilder(esbuild, {preamble, refresh}) {
    let transformed = new Map(), vendor = {key: undefined, inputs: new Map(), text: ''};
    // The package files a build read, by id: the vendor script is stale once one of them differs, whatever the lock says.
    const packageInputs = (metafile, sources) => new Map(Object.keys(metafile.inputs).filter(id => id.startsWith('npm:')).sort()
        .map(id => [id, sources.get(id)]));
    const sameInputs = (former, next) => former.size === next.size && [...next].every(([id, bytes]) => {
        const before = former.get(id);
        return before !== undefined && bytes !== undefined && before.length === bytes.length && before.every((byte, index) => byte === bytes[index]);
    });

    async function factory(id, source, react) {
        const path = id.slice('project:'.length);
        const register = react && /\.(tsx?|jsx?|mjs)$/.test(path) ? (await refresh()).registerComponents : undefined;
        let code = source;
        // A source Babel refuses is compiled as written: it is then not a refresh boundary, and the page reloads.
        try { code = register?.(source, path) ?? source; } catch { code = source; }
        let compiled;
        try {
            compiled = (await esbuild.transform(code, {loader: loaderOf(path), format: 'cjs', platform: 'browser', target: 'es2020',
                supported: {'dynamic-import': false}, jsx: 'automatic', sourcefile: path, legalComments: 'inline',
                define: {'process.env.NODE_ENV': '"development"', 'import.meta.hot': '__wfHot', 'import.meta.url': '__wfUrl'}})).code;
        } catch (error) {
            throw unsupported(`${path}: ${error.errors?.[0]?.text ?? error.message}`);
        }
        // The lowered text may also be in the module's own strings, comments or code: it is the same in a transform that
        // keeps import() as it is, so only then is a rewrite ambiguous, and the ordinary bundle is kept.
        if (occurrences(compiled)) {
            const kept = (await esbuild.transform(code, {loader: loaderOf(path), format: 'cjs', platform: 'browser', target: 'es2020',
                jsx: 'automatic', sourcefile: path, legalComments: 'inline',
                define: {'process.env.NODE_ENV': '"development"', 'import.meta.hot': '__wfHot', 'import.meta.url': '__wfUrl'}})).code;
            if (occurrences(kept)) throw unsupported(`${path} contains the text esbuild writes for import()`);
        }
        return registryImports(compiled);
    }

    return {
        // `graph()` gives the development build, whose files, metafile and sources a hot preview is made of.
        async build({files: ordinary, metafile: shipped, sources: read, graph, lock, packages, readProject}) {
            if (!wantsHot(shipped, read)) return {files: ordinary};
            const {files, metafile, sources} = graph ? await graph() : {files: ordinary, metafile: shipped, sources: read};
            try {
                const {entry, modules, targets} = moduleGraph(metafile);
                const react = Object.keys(metafile.inputs).some(id => id.startsWith('npm:react-dom@'));
                const key = JSON.stringify([targets, lock]), inputs = packageInputs(metafile, sources);
                if (vendor.key !== key || !sameInputs(vendor.inputs, inputs))
                    vendor = {key, inputs, text: targets.length ? await vendorScript(esbuild, {targets, lock, packages, readProject}) : ''};
                const definitions = {}, next = new Map();
                for (const [id, deps] of modules) {
                    let code;
                    const bytes = sources.get(id);
                    if (id.endsWith('.css')) code = '';  // a stylesheet as the entry
                    else if (!bytes) throw unsupported(`${id.slice(8)} was not read`);
                    else if (!scripts.test(id)) code = `module.exports = ${JSON.stringify(publishedAsset(files, id, bytes))};\n`;
                    else {
                        const source = decoder.decode(bytes), former = transformed.get(id);
                        code = former?.source === source && former.react === react ? former.code : await factory(id, source, react);
                        next.set(id, {source, react, code});
                    }
                    definitions[id] = `__webfront_hmr__.define(${JSON.stringify(id)}, ${JSON.stringify(deps)}, `
                        + `function (module, exports, require, __wfHot, __wfUrl, $RefreshReg$, $RefreshSig$, __wfImport, __wfNative) {\n${code}});\n`;
                }
                transformed = next;
                const base = `${preamble}\n;${vendor.text}\n`;
                const app = `${base}${Object.values(definitions).join('')}__webfront_hmr__.start(${JSON.stringify(entry)});\n`;
                return {files: new Map(files).set('app.js', encoder.encode(app)), hot: {base: `${entry}\n${base}`, modules: definitions}};
            } catch (error) {
                if (!error.unsupported) throw error;
                return {files: ordinary, reason: error.message};
            }
        },
    };
}
