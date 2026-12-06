// The Fast Refresh transform of a project module (React's own Babel plugin), loaded by the compiler Worker for the hot
// previews of React projects only.
import * as Babel from '@babel/standalone/babel.min.js';
import refreshPlugin from 'react-refresh/babel';

/** The source with its components and hooks registered; TypeScript and JSX are left for esbuild. */
export function registerComponents(source, path) {
    const typescript = /\.tsx?$/.test(path);
    const syntax = [...(typescript ? ['typescript'] : []), ...(/\.(tsx|jsx|js|mjs)$/.test(path) ? ['jsx'] : []), 'decorators-legacy'];
    return (Babel.transform ?? Babel.default.transform)(source, {babelrc: false, configFile: false, filename: path,
        retainLines: true, sourceType: 'module', parserOpts: {plugins: syntax}, plugins: [[refreshPlugin, {skipEnvCheck: true, emitFullSignatures: true}]]}).code;
}
