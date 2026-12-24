// A manual measure, never a test: the same echoes through the bridge, whatever carries it (the channel of a direct view
// or the WebSocket of the HTTP path). It reports the median, over five batches after a warm-up, of the mean time of a
// call; a wrong echo is reported as an error, a duration is never judged.
const seen = [];
const note = (name, value) => seen.push(`${name}=${value}`);
const median = values => values.slice().sort((a, b) => a - b)[Math.floor(values.length / 2)];

async function batch(run, calls, concurrent) {
    const started = performance.now();
    if (concurrent === 1)
        for (let call = 0; call < calls; ++call) await run();
    else
        for (let call = 0; call < calls; call += concurrent)
            await Promise.all(Array.from({length: Math.min(concurrent, calls - call)}, run));
    return (performance.now() - started) * 1000 / calls;
}

async function measure() {
    await webFront.ready;
    note('carrier', webFront.socket instanceof WebSocket ? 'websocket' : 'channel');
    const echoText = webFront.cppFunction('echoText');
    const echoBytes = webFront.cppFunction('echoBytes');
    for (const [size, calls] of [[16, 2000], [1024, 2000], [32768, 400], [1048576, 20]]) {
        const text = 'x'.repeat(size);
        const bytes = new Uint8Array(size).map((_, index) => (index * 7) & 255);
        const kinds = {
            text: async () => { if ((await echoText(text)).length !== size) throw new Error(`wrong text echo at ${size}`); },
            bytes: async () => { const echoed = await echoBytes(bytes); if (echoed.length !== size || echoed[size - 1] !== bytes[size - 1]) throw new Error(`wrong bytes echo at ${size}`); },
        };
        for (const [kind, run] of Object.entries(kinds)) {
            for (const concurrent of [1, 64]) {
                if (concurrent > 1 && size > 32768) continue;
                await batch(run, Math.min(calls, 100), concurrent);  // warm-up
                const samples = [];
                for (let sample = 0; sample < 5; ++sample) samples.push(await batch(run, calls, concurrent));
                note(`${kind}@${size}x${concurrent}`, `${median(samples).toFixed(0)}us`);
            }
        }
    }
}

measure()
    .catch(error => note('error', String(error)))
    .finally(() => webFront.cppFunction('report')(seen.join(';')));
