// Import resolution for the virtual project/npm filesystem: relative, bare and "browser" field specifiers.
import {isPlainObject, normalize, packageEntry, packageImport} from './entry.mjs';

const dirname = path => path.split('/').slice(0, -1).join('/');
const packageId = importer => importer.split('/')[0];
const packagePath = importer => importer.slice(importer.indexOf('/') + 1);

// What the package.json "browser" object does with a key, a specifier or a "./file" of the package; null when nothing.
function browserReplacement(importerNode, args, key) {
    const browser = importerNode?.manifest.browser;
    if (!isPlainObject(browser)) return null;
    const mapped = browser[key];
    if (mapped === false) return {empty: true, specifier: args.path};
    if (typeof mapped !== 'string') return null;
    if (mapped.startsWith('.')) return {local: `${packageId(args.importer)}/${normalize(mapped)}`, specifier: args.path};
    return {specifier: mapped};
}

// The "browser" object may redirect, hide or replace a specifier of the importing package.
function applyBrowserField(importerNode, args) {
    const key = importerNode && args.path.startsWith('.') ? './' + normalize(dirname(packagePath(args.importer)) + '/' + args.path) : args.path;
    return browserReplacement(importerNode, args, key) ?? {specifier: args.path};
}

function resolveRelative(args, specifier, find) {
    if (args.namespace !== 'npm') return find('project', normalize(dirname(args.importer) + '/' + specifier));
    return find('npm', `${packageId(args.importer)}/${normalize(dirname(packagePath(args.importer)) + '/' + specifier)}`);
}

const kindOf = args => args.kind.startsWith('require') ? 'require' : 'import';

function dependencyId(args, name, importerNode, lock) {
    if (!importerNode) return lock.roots[name]?.id;
    return importerNode.name === name ? packageId(args.importer) : importerNode.dependencies[name];
}

function resolveBare(args, specifier, importerNode, {lock, find}) {
    const parts = specifier.split('/');
    const name = parts.splice(0, specifier.startsWith('@') ? 2 : 1).join('/');
    const id = dependencyId(args, name, importerNode, lock);
    if (!id) throw new Error(`Uninstalled browser dependency: ${specifier}`);
    return find('npm', `${id}/${packageEntry(lock.packages[id].manifest, parts.join('/'), kindOf(args))}`);
}

// A "#name" gives a file of the package or another package. The "browser" object applies to either as to a written
// import (to the "#name" itself too, before this): it may hide or replace the file the "imports" map gave.
function resolveSubpathImport(args, specifier, importerNode, context) {
    const target = packageImport(importerNode.manifest, specifier, kindOf(args));
    const replaced = target.file === undefined
        ? applyBrowserField(importerNode, {...args, path: target.specifier})
        : browserReplacement(importerNode, args, `./${target.file}`);
    if (!replaced) return context.find('npm', `${packageId(args.importer)}/${target.file}`);
    if (replaced.empty) return {path: replaced.specifier, namespace: 'empty'};
    if (replaced.local) return context.find('npm', replaced.local);
    return resolveBare(args, replaced.specifier, importerNode, context);
}

export async function resolveImport(args, lock, find) {
    if (args.kind === 'entry-point') return find('project', normalize(args.path));
    const importerNode = args.namespace === 'npm' ? lock.packages[packageId(args.importer)] : null;
    const browser = applyBrowserField(importerNode, args);
    if (browser.empty) return {path: browser.specifier, namespace: 'empty'};
    if (browser.local) return find('npm', browser.local);
    if (browser.specifier.startsWith('.')) return resolveRelative(args, browser.specifier, find);
    // Only a locked package has "imports" of its own; the project's "#" specifiers stay unsupported.
    if (importerNode && browser.specifier.startsWith('#'))
        return resolveSubpathImport(args, browser.specifier, importerNode, {lock, find});
    if (/^(?:[a-z]+:|\/|#)/i.test(browser.specifier)) throw new Error(`Unsupported browser import: ${browser.specifier}`);
    return resolveBare(args, browser.specifier, importerNode, {lock, find});
}
