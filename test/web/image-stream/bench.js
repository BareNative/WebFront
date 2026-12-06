// The page of image_stream_bench (test/web/ImageStreamBenchmark.cpp, docs/IMAGE_STREAMS.md): it draws every frame the
// host sends, whatever the track, acknowledges it, then measures the engine's WebCodecs decoder.
(async () => {
    const canvas = document.getElementById('screen'), context = canvas.getContext('2d'), status = document.getElementById('status');
    const call = name => webFront.cppFunction(name);
    let width = 0, height = 0, jpeg = false, failure = null, queue = Promise.resolve(), drawnFrame = null;

    /** Draws one frame and tells the host. getImageData makes the engine finish the drawing before the clock is read. */
    function show(sequence, bytes) {
        queue = queue.then(async () => {
            const start = performance.now();
            if (jpeg) {
                const bitmap = await createImageBitmap(new Blob([bytes], {type: 'image/jpeg'}));
                context.drawImage(bitmap, 0, 0);
                bitmap.close();
            } else
                context.putImageData(new ImageData(new Uint8ClampedArray(bytes.buffer, bytes.byteOffset, bytes.byteLength), width, height), 0, 0);
            drawnFrame = context.getImageData(0, 0, 1, 1).data;
            call('benchDrawn')(sequence, performance.now() - start).catch(error => { failure = error; });
        }).catch(error => { failure = error; });
    }
    window.bench = {
        frame: show,
        // The shared memory track: wfSharedSlot is defined by the benchmark's WebKitGTK web process extension.
        shared: (sequence, slot, length) => show(sequence, window.wfSharedSlot(slot, length))
    };

    /** Reads the streamed route: for each frame, a 32-bit length, a 32-bit sequence number and the bytes. */
    async function readRoute() {
        const response = await fetch('/frames/', {cache: 'no-store'});
        const reader = response.body.getReader();
        const header = new Uint8Array(8);
        let frame = null, filled = 0, sequence = 0;
        for (;;) {
            const {value, done} = await reader.read();
            if (done) return;
            for (let at = 0; at < value.length;) {
                const target = frame ?? header;
                const count = Math.min(target.length - filled, value.length - at);
                target.set(value.subarray(at, at + count), filled);
                filled += count;
                at += count;
                if (filled < target.length) continue;
                filled = 0;
                if (frame) {
                    show(sequence, frame);
                    frame = null;
                } else {
                    const view = new DataView(header.buffer);
                    sequence = view.getUint32(4, true);
                    frame = new Uint8Array(view.getUint32(0, true));
                }
            }
        }
    }

    async function encodePool() {
        const encoder = new OffscreenCanvas(width, height), surface = encoder.getContext('2d');
        for (let index = 0; index < 16; ++index) {
            const bytes = await call('benchFrame')(index);
            surface.putImageData(new ImageData(new Uint8ClampedArray(bytes.slice().buffer), width, height), 0, 0);
            const blob = await encoder.convertToBlob({type: 'image/jpeg', quality: 0.85});
            await call('benchEncoded')(new Uint8Array(await blob.arrayBuffer()));
        }
    }

    async function measureTrack(config, track, size, fps) {
        [width, height] = size;
        canvas.width = width;
        canvas.height = height;
        jpeg = track.startsWith('jpeg');
        failure = null;
        status.textContent = `${track} ${width}x${height} at ${fps || 'maximum'} fps`;
        await call('benchPrepare')(track, width, height, fps);
        if (jpeg && !config.hostEncodes) await encodePool();
        if (track === 'raw-shared' && typeof window.wfSharedSlot !== 'function')
            return {error: 'the web process extension is not loaded'};
        await call('benchStart')();
        const reading = track.endsWith('route') ? readRoute() : Promise.resolve();
        const result = JSON.parse(await call('benchMeasure')());
        await reading;
        await queue;
        if (failure) return {error: String(failure)};
        return result;
    }

    /** Encodes frames with the engine's encoder, then times each chunk from decode() to the output of the same timestamp,
     * one at a time. */
    async function measureCodec(codec, [w, h]) {
        if (typeof VideoDecoder === 'undefined' || typeof VideoEncoder === 'undefined')
            return {error: `no ${typeof VideoDecoder === 'undefined' ? 'VideoDecoder' : 'VideoEncoder'}`};
        const settings = {codec, width: w, height: h, bitrate: w * h * 4, framerate: 30, latencyMode: 'realtime'};
        if (codec.startsWith('avc1')) settings.avc = {format: 'annexb'};
        if (!(await VideoDecoder.isConfigSupported({codec, codedWidth: w, codedHeight: h})).supported)
            return {error: 'decoding not supported'};
        if (!(await VideoEncoder.isConfigSupported(settings)).supported)
            return {error: 'decoding supported, no encoder to produce a test stream'};
        const chunks = [];
        let broken = null;
        const encoder = new VideoEncoder({output: chunk => chunks.push(chunk), error: error => { broken = error; }});
        encoder.configure(settings);
        const source = new OffscreenCanvas(w, h), surface = source.getContext('2d');
        for (let index = 0; index < 90 && !broken; ++index) {
            surface.fillStyle = `hsl(${index * 4}, 60%, 40%)`;
            surface.fillRect(0, 0, w, h);
            surface.fillStyle = 'white';
            for (let x = 0; x < 40; ++x) surface.fillRect((x * 97 + index * 11) % w, (x * 53) % h, 24, 24);
            const frame = new VideoFrame(source, {timestamp: index * 33333});
            encoder.encode(frame, {keyFrame: index === 0});
            frame.close();
            if (encoder.encodeQueueSize > 4) await new Promise(resolve => encoder.addEventListener('dequeue', resolve, {once: true}));
        }
        await encoder.flush();
        encoder.close();
        if (broken) throw broken;
        // The chunk being timed. A decoder that holds frames back may give an earlier one now: it does not end the wait.
        let awaited = null;
        const decoder = new VideoDecoder({
            output: frame => {
                const {timestamp} = frame;
                context.drawImage(frame, 0, 0);
                frame.close();
                if (awaited?.timestamp === timestamp) awaited.resolve(true);
            },
            error: error => { broken = error; awaited?.resolve(false); }
        });
        decoder.configure({codec, codedWidth: w, codedHeight: h, optimizeForLatency: true});
        canvas.width = w;
        canvas.height = h;
        const times = [];
        let late = 0, bytes = 0, processed = 0;
        for (const chunk of chunks) {
            const output = new Promise(resolve => { awaited = {timestamp: chunk.timestamp, resolve}; });
            const start = performance.now();
            decoder.decode(chunk);
            // A decoder that holds frames back gives nothing until it has more input: count it instead of waiting. Its
            // output, when it comes, is not timed: the delay would be that of this loop.
            let timer;
            const given = await Promise.race([output, new Promise(resolve => { timer = setTimeout(() => resolve(false), 250); })]);
            clearTimeout(timer);
            awaited = null;
            if (given) {
                context.getImageData(0, 0, 1, 1);
                times.push(performance.now() - start);
            } else if (!broken)
                ++late;
            bytes += chunk.byteLength;
            ++processed;
            if (broken) throw broken;
            if (late > 5) break;
        }
        decoder.close();
        times.sort((a, b) => a - b);
        const at = p => times.length ? Math.round(times[Math.floor(p * (times.length - 1))] * 100) / 100 : null;
        return {frames: times.length, heldBack: late, chunkBytes: Math.round(bytes / processed), decodeDrawMs50: at(0.5), decodeDrawMs95: at(0.95)};
    }

    await webFront.ready;
    const config = JSON.parse(await call('benchConfig')());
    const report = {userAgent: navigator.userAgent, cores: config.cores, secondsPerCase: config.seconds,
                    hostEncodes: config.hostEncodes, tracks: {}, codecs: {}};
    const sizes = [[960, 720], [1920, 1080]];
    for (const size of sizes) {
        for (const track of config.tracks.split(','))
            for (const fps of [30, 0]) {
                const key = `${track} ${size.join('x')} ${fps ? fps + 'fps' : 'max'}`;
                try {
                    report.tracks[key] = await measureTrack(config, track, size, fps);
                } catch (error) {
                    report.tracks[key] = {error: String(error)};
                }
                await call('benchProgress')(`${key} ${JSON.stringify(report.tracks[key])}`);
            }
        for (const [name, codec] of [['vp8', 'vp8'], ['vp9', 'vp09.00.31.08'], ['h264', 'avc1.42002a']]) {
            status.textContent = `${name} ${size.join('x')}`;
            try {
                report.codecs[`${name} ${size.join('x')}`] = await measureCodec(codec, size);
            } catch (error) {
                report.codecs[`${name} ${size.join('x')}`] = {error: String(error)};
            }
        }
    }
    await call('benchReport')(JSON.stringify(report));
    status.textContent = 'Done';
})().catch(error => {
    console.error(error);
    document.getElementById('status').textContent = String(error);
    webFront.cppFunction('benchFailed')(String(error)).catch(failure => console.error(failure));
});
