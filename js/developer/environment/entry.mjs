// Package entry points: normalized paths and the "exports" map of package.json.
import {conditional, isPlainObject} from './conditions.mjs';
export {isPlainObject};

function applySegment(parts, part) {
    if (!part || part === '.') return;
    if (part !== '..') {
        parts.push(part);
        return;
    }
    if (!parts.length) throw new Error('Import escapes its source root');
    parts.pop();
}

export function normalize(path) {
    const parts = [];
    for (const part of path.split('/')) applySegment(parts, part);
    return parts.join('/');
}

function exportedPath(result, key) {
    if (!result?.startsWith('./')) throw new Error(`Unsupported package export: ${key}`);
    return normalize(result);
}

function isSubpathMap(value) {
    if (!isPlainObject(value)) return false;
    return Object.keys(value).some(key => key.startsWith('.'));
}

// A "*" stands for at least one character, so the prefix and the suffix of a pattern never overlap in the key.
const matches = (pattern, key) => {
    const [before, after] = pattern.split('*');
    return key.length >= pattern.length && key.startsWith(before) && key.endsWith(after);
};

// Node's PATTERN_KEY_COMPARE: the longer prefix before "*" first, then the longer key.
const patternOrder = (a, b) => b.indexOf('*') - a.indexOf('*') || b.length - a.length;

// The most specific "./prefix/*"-style subpath pattern that matches the requested subpath.
const matchingPattern = (exports, key) => Object.keys(exports).filter(candidate => candidate.includes('*'))
    .sort(patternOrder).find(candidate => matches(candidate, key));

// The target a subpath map gives for a key, as written: the caller says which targets it accepts.
function patternTarget(exports, key, conditions) {
    const pattern = matchingPattern(exports, key);
    if (!pattern) throw new Error(`Package does not export ${key}`);
    const [before, after] = pattern.split('*');
    return conditional(exports[pattern], key.slice(before.length, key.length - after.length), conditions);
}

function legacyMain(manifest) {
    if (typeof manifest.browser === 'string' && manifest.browser) return manifest.browser;
    return manifest.module || manifest.main || 'index.js';
}

function mapTarget(exports, key, conditions) {
    if (!Object.hasOwn(exports, key)) return patternTarget(exports, key, conditions);
    return conditional(exports[key], undefined, conditions);
}

const mapEntry = (exports, key, conditions) => exportedPath(mapTarget(exports, key, conditions), key);

// A package name with an optional subpath: not a path, a URL ("node:", "https:") or another "#" name.
const bareSpecifier = /^(?![./#])[^:]+$/;

const conditionsFor = kind => new Set(['browser', kind, 'default', 'production']);

/**
 * What the "imports" map of a package gives for its "#name", under the conditions of its exports: {file}, a file of the
 * package, or {specifier}, another package to resolve among the importer's dependencies.
 */
export function packageImport(manifest, specifier, kind = 'import') {
    if (!isSubpathImports(manifest.imports)) throw new Error(`Unsupported browser import: ${specifier}`);
    const target = mapTarget(manifest.imports, specifier, conditionsFor(kind));
    if (target && bareSpecifier.test(target)) return {specifier: target};
    return {file: exportedPath(target, specifier)};
}

const isSubpathImports = value => isPlainObject(value) && Object.keys(value).every(key => key.startsWith('#'));

export function packageEntry(manifest, subpath = '', kind = 'import') {
    const conditions = conditionsFor(kind);
    const exports = manifest.exports;
    if (exports === undefined) return normalize(subpath || legacyMain(manifest));
    const key = subpath ? `./${subpath}` : '.';
    if (isSubpathMap(exports)) return mapEntry(exports, key, conditions);
    if (subpath) throw new Error(`Package does not export ${key}`);
    return exportedPath(conditional(exports, undefined, conditions), key);
}
