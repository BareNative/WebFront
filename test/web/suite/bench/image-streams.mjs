// A measurement, not a test: not part of the suite. To run it, add `import '../bench/image-streams.mjs';` at the end of
// specs/webfront-specs.mjs (keep the other specs, which the test program requires), run the WebFront browser integration test and read the "IMAGE-STREAMS" line of its output.
// See docs/IMAGE_STREAMS.md.
const sizes = [[960, 720], [1920, 1080]];
const iterations = 30;

/** A frame with gradients, edges and some noise: neither the best nor the worst case of an image codec. */
function frame(width, height) {
    const pixels = new Uint8ClampedArray(width * height * 4);
    let seed = 1;
    for (let y = 0, i = 0; y < height; ++y)
        for (let x = 0; x < width; ++x, i += 4) {
            seed = (seed * 48271) % 2147483647;
            const check = ((x >> 5) + (y >> 5)) & 1;
            pixels[i] = (x * 255 / width) | 0;
            pixels[i + 1] = check ? 220 : 30;
            pixels[i + 2] = ((y * 255 / height) | 0) ^ (seed & 7);
            pixels[i + 3] = 255;
        }
    return new ImageData(pixels, width, height);
}
async function mean(action) {
    await action();  // warm-up
    const start = performance.now();
    for (let n = 0; n < iterations; ++n) await action();
    return Math.round((performance.now() - start) / iterations * 100) / 100;
}

describe('Image stream measurement', () => {
    it('reports', async () => {
        const echo = webFront.cppFunction('bytesEcho');
        const report = {userAgent: navigator.userAgent, cores: navigator.hardwareConcurrency, codecs: {}, sizes: {}};
        for (const [name, codec] of [['vp8', 'vp8'], ['vp9', 'vp09.00.10.08'], ['h264', 'avc1.42001f']]) {
            report.codecs[name] = typeof VideoDecoder === 'undefined' ? 'no VideoDecoder'
                : (await VideoDecoder.isConfigSupported({codec, codedWidth: 960, codedHeight: 720})).supported;
        }
        for (const [width, height] of sizes) {
            const image = frame(width, height), canvas = new OffscreenCanvas(width, height), context = canvas.getContext('2d');
            context.putImageData(image, 0, 0);
            const jpeg = new Uint8Array(await (await canvas.convertToBlob({type: 'image/jpeg', quality: 0.85})).arrayBuffer());
            const raw = new Uint8Array(image.data.buffer);
            // getImageData after drawing makes the engine finish the drawing before the clock is read.
            const drawn = () => context.getImageData(0, 0, 1, 1);
            report.sizes[`${width}x${height}`] = {
                rawBytes: raw.length,
                jpegBytes: jpeg.length,
                rawEchoMs: await mean(() => echo(raw)),
                jpegEchoMs: await mean(() => echo(jpeg)),
                rawDrawMs: await mean(async () => { context.putImageData(image, 0, 0); drawn(); }),
                jpegDecodeDrawMs: await mean(async () => {
                    const bitmap = await createImageBitmap(new Blob([jpeg], {type: 'image/jpeg'}));
                    context.drawImage(bitmap, 0, 0);
                    bitmap.close();
                    drawn();
                }),
            };
        }
        console.log('IMAGE-STREAMS ' + JSON.stringify(report));
        await webFront.cppFunction('benchReport')(JSON.stringify(report));
    }, 120000);
});
