// The page of WebKitGTKDirectView: loaded through the scheme of the direct origin (ADR-017), it reads the application's
// resources as a page served over HTTP would and reports what it saw to a route: a direct view has no bridge yet.
const seen = [];
const note = (name, value) => seen.push(`${name}=${value}`);

async function observe() {
    note('origin', location.origin);
    note('secure', isSecureContext);
    note('module', true);  // this script is a module the scheme served

    const whole = await fetch('/WebFront.js');
    const text = await whole.text();
    note('whole', `${whole.status}:${text.includes('class WebFrontBridge')}`);

    const part = await fetch('/WebFront.js', {headers: {Range: 'bytes=4-13'}});
    note('range', `${part.status}:${(await part.text()).length}:${part.headers.get('content-range')}`);

    const missing = await fetch('/no-such-file.txt');
    note('missing', missing.status);

    const dynamic = await fetch('/echo/?name=direct', {method: 'POST', body: new Uint8Array([1, 2, 3, 250])});
    note('route', `${dynamic.status}:${Array.from(new Uint8Array(await dynamic.arrayBuffer()))}`);
}

observe()
    .catch(error => note('error', String(error)))
    .finally(() => fetch('/report/?' + encodeURIComponent(seen.join(';'))));
