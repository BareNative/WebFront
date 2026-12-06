// The hot build of `wf dev`: from the metafile of the ordinary build, each project module becomes a factory of the hot
// registry (hot-runtime.mjs) and the packages one vendor script, so that an edit replaces only the modules it changed.
// What the registry cannot express keeps the ordinary bundle, which is reloaded as a whole.
import {virtualPluginWith} from './bundler.mjs';

const decoder = new TextDecoder(), encoder = new TextEncoder();
const scripts = /\.(tsx?|jsx?|mjs|cjs|json)$/;
const loaderOf = path => ({mjs: 'js', cjs: 'js'})[path.split('.').pop()] ?? path.split('.').pop();
const unsupported = reason => Object.assign(new Error(reason), {unsupported: true});

/**
 * `code` (esbuild's output) with each `import("<specifier>")` of `specifiers` written `__wfImport("<specifier>")`. Only
 * code is rewritten: strings, template texts, comments and regular expressions are copied as they are.
 */
export function rewriteImports(code, specifiers) {
    const wanted = new Set(specifiers);
    if (!wanted.size) return code;
    // previous: the last significant character of code. A slash after it starts a regular expression, except after ), ] and
    // } (taken as the end of an expression, as in `{} / 2`; a regular expression right after a block is then not recognized).
    let out = '', index = 0, previous = '';
    const braces = [];  // for each open `${` of a template, the depth of braces within it
    // After these words a slash starts a regular expression, not a division.
    const keywordBefore = at => /(?:^|[^\w$.])(?:return|typeof|case|do|else|in|of|new|delete|void|throw|yield|await)\s*$/.test(code.slice(Math.max(0, at - 16), at));
    const copyQuoted = quote => {
        const start = index++;
        while (index < code.length && code[index] !== quote) index += code[index] === '\\' ? 2 : 1;
        out += code.slice(start, ++index);
    };
    // A template's text up to its end or to `${`.
    const copyTemplate = () => {
        const start = index;
        while (index < code.length && code[index] !== '`' && !(code[index] === '$' && code[index + 1] === '{'))
            index += code[index] === '\\' ? 2 : 1;
        if (code[index] === '`') { out += code.slice(start, ++index); return; }
        out += code.slice(start, index += 2);
        braces.push(0);
    };
    while (index < code.length) {
        const c = code[index], next = code[index + 1];
        if (c === '/' && next === '/') { const end = code.indexOf('\n', index); const stop = end < 0 ? code.length : end; out += code.slice(index, stop); index = stop; continue; }
        if (c === '/' && next === '*') { const end = code.indexOf('*/', index + 2); const stop = end < 0 ? code.length : end + 2; out += code.slice(index, stop); index = stop; continue; }
        if (c === '"' || c === "'") { copyQuoted(c); previous = c; continue; }
        if (c === '`') { out += c; ++index; copyTemplate(); previous = '`'; continue; }
        if (c === '/' && (previous === '' || /[(,=:[!&|?{;+\-*%<>~^]/.test(previous) || keywordBefore(index))) {
            // A regular expression literal: to its closing slash, outside a character class.
            const start = index++;
            for (let inClass = false; index < code.length && (inClass || code[index] !== '/'); ++index) {
                if (code[index] === '\\') ++index;
                else if (code[index] === '[') inClass = true;
                else if (code[index] === ']') inClass = false;
            }
            out += code.slice(start, ++index);
            previous = '/';
            continue;
        }
        if (braces.length && (c === '{' || c === '}')) {
            if (c === '{') ++braces[braces.length - 1];
            else if (braces[braces.length - 1]-- === 0) { braces.pop(); out += c; ++index; copyTemplate(); previous = '`'; continue; }
        }
        if (c === 'i' && code.startsWith('import', index) && !/[\w$.]/.test(code[index - 1] ?? '')) {
            const call = /^import\(\s*("(?:[^"\\\n]|\\.)*")\s*\)/.exec(code.slice(index, index + 4096));
            let specifier;
            try { specifier = call && JSON.parse(call[1]); } catch { specifier = undefined; }
            if (call && wanted.has(specifier)) {
                out += `__wfImport(${call[1]})`;
                index += call[0].length;
                previous = ')';
                continue;
            }
        }
        out += c;
        ++index;
        if (!/\s/.test(c)) previous = c;
    }
    return out;
}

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
    const modules = new Map(), dynamic = new Map(), targets = new Set(), queue = [entry];
    for (let index = 0; index < queue.length; ++index) {
        const id = queue[index];
        if (modules.has(id)) continue;
        const deps = {}, literal = new Set();
        modules.set(id, deps);
        dynamic.set(id, literal);
        if (!scripts.test(id)) continue;
        for (const {path, original, external, kind} of metafile.inputs[id].imports) {
            if (external || original === undefined) throw unsupported(`${id.slice(8)} imports ${path}, which a hot preview cannot link`);
            // A literal import() is a dependency like the others, loaded by the registry (see factory()). An import() of a
            // computed specifier names no module of the build: it stays the browser's, as in the bundle.
            if (kind === 'dynamic-import') literal.add(original);
            if (path.startsWith('empty:') || path.endsWith('.css')) deps[original] = null;
            else {
                deps[original] = path;
                if (path.startsWith('npm:')) targets.add(path);
                else queue.push(path);
            }
        }
    }
    return {entry, modules, dynamic, targets: [...targets].sort()};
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

    async function factory(id, source, react, literal) {
        const path = id.slice('project:'.length);
        const register = react && /\.(tsx?|jsx?|mjs)$/.test(path) ? (await refresh()).registerComponents : undefined;
        let code = source;
        // A source Babel refuses is compiled as written: it is then not a refresh boundary, and the page reloads.
        try { code = register?.(source, path) ?? source; } catch { code = source; }
        let compiled;
        try {
            compiled = (await esbuild.transform(code, {loader: loaderOf(path), format: 'cjs', platform: 'browser', target: 'es2020',
                jsx: 'automatic', sourcefile: path, legalComments: 'inline',
                define: {'process.env.NODE_ENV': '"development"', 'import.meta.hot': '__wfHot', 'import.meta.url': '__wfUrl'}})).code;
        } catch (error) {
            throw unsupported(`${path}: ${error.errors?.[0]?.text ?? error.message}`);
        }
        // The import() of a module of the build becomes the registry's (__wfImport); esbuild writes its specifier as a JSON
        // string. The others are left to the browser.
        return rewriteImports(compiled, literal);
    }

    return {
        // `graph()` gives the development build, whose files, metafile and sources a hot preview is made of.
        async build({files: ordinary, metafile: shipped, sources: read, graph, lock, packages, readProject}) {
            if (!wantsHot(shipped, read)) return {files: ordinary};
            const {files, metafile, sources} = graph ? await graph() : {files: ordinary, metafile: shipped, sources: read};
            try {
                const {entry, modules, dynamic, targets} = moduleGraph(metafile);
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
                        const source = decoder.decode(bytes), former = transformed.get(id), literal = [...dynamic.get(id)].sort();
                        const same = former?.source === source && former.react === react && JSON.stringify(former.literal) === JSON.stringify(literal);
                        code = same ? former.code : await factory(id, source, react, literal);
                        next.set(id, {source, react, literal, code});
                    }
                    definitions[id] = `__webfront_hmr__.define(${JSON.stringify(id)}, ${JSON.stringify(deps)}, `
                        + `function (module, exports, require, __wfHot, __wfUrl, $RefreshReg$, $RefreshSig$, __wfImport) {\n${code}});\n`;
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
