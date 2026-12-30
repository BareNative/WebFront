// @webfront/regions in a real engine: what it measures after a scroll, a zoom, a menu or a modal, and when it publishes.
// The C++ side (webfront::graphics::RegionChannel) is covered by GraphicsRegionsTests.cpp.
import {conditionMs} from './limits.mjs';
import {collectRegions, publishRegions} from '@webfront/regions';

const until = async predicate => {
    const deadline = performance.now() + conditionMs;
    while (!predicate()) {
        if (performance.now() > deadline) throw new Error('Regions condition timed out');
        await new Promise(resolve => setTimeout(resolve, 5));
    }
};

// The window of this page, where what the publisher installs for its host stays apart in `host`.
const hosted = host => new Proxy(window, {
    get: (object, key) => key in host ? host[key] : typeof object[key] === 'function' ? object[key].bind(object) : object[key],
    set: (object, key, value) => { host[key] = value; return true; },
    deleteProperty: (object, key) => delete host[key],
});

describe('Optional @webfront/regions package', () => {
    let root;
    const options = {selector: '#regions-fixture [data-webfront-region]', modal: '#regions-fixture dialog:modal, #regions-fixture [role="menu"]'};
    const collect = extra => collectRegions(window, {...options, ...extra});
    const view = {offsetLeft: 0, offsetTop: 0, width: 800, height: 600};

    beforeEach(() => {
        root = document.body.appendChild(document.createElement('div'));
        root.id = 'regions-fixture';
        root.style.cssText = 'position:fixed;left:0;top:0;width:400px;height:300px';
    });
    afterEach(() => root.remove());

    it('clips a region to its scrolling panel and follows the scroll', () => {
        root.innerHTML = `<div id="panel" style="position:absolute;left:0;top:0;width:200px;height:50px;overflow:auto">
            <div data-webfront-region style="width:100px;height:40px;margin-top:30px"></div><div style="height:200px"></div></div>`;
        const before = collect({viewport: view}).regions;
        expect(before).toEqual([{x: 0, y: 30, width: 100, height: 20, kind: 'page'}]);
        root.querySelector('#panel').scrollTop = 30;
        expect(collect({viewport: view}).regions).toEqual([{x: 0, y: 0, width: 100, height: 40, kind: 'page'}]);
        root.querySelector('#panel').scrollTop = 200;
        expect(collect({viewport: view}).regions).toEqual([]);
    });

    it('clips a positioned region to the transformed ancestor that contains it', () => {
        for (const position of ['absolute', 'fixed']) {
            root.innerHTML = `<div style="transform:translateX(0);overflow:hidden;width:50px;height:20px">
                <div data-webfront-region style="position:${position};left:0;top:0;width:100px;height:40px"></div></div>`;
            expect(collect({viewport: view}).regions).toEqual([{x: 0, y: 0, width: 50, height: 20, kind: 'page'}]);
        }
    });

    it('clips a positioned region by what clips its containing block, not by what it escapes', () => {
        const inside = containing => `<div style="overflow:hidden;width:50px;height:20px">
            <div style="${containing}"><div data-webfront-region style="position:absolute;left:0;top:0;width:100px;height:40px"></div></div></div>`;
        root.innerHTML = inside('position:relative;width:200px;height:200px');
        expect(collect({viewport: view}).regions[0]).toEqual({x: 0, y: 0, width: 50, height: 20, kind: 'page'});
        // An absolutely positioned containing block is not in the flow of the static box: the engine draws it whole.
        root.innerHTML = inside('position:absolute;width:200px;height:200px');
        expect(collect({viewport: view}).regions[0]).toEqual({x: 0, y: 0, width: 100, height: 40, kind: 'page'});
        expect(document.elementFromPoint(80, 30).hasAttribute('data-webfront-region')).toBeTrue();
    });

    it('does not attach once disposed', async () => {
        const calls = [];
        let start;
        const webFront = {ready: new Promise(resolve => { start = resolve; }), cppFunction: name => async () => { calls.push(name); }};
        const publisher = publishRegions(webFront, {...options, target: hosted({})});
        publisher.dispose();
        start();
        await publisher.ready;
        expect(calls).toEqual([]);
    });

    it('reports a tagged region that it has no list to publish with', async () => {
        const calls = [], errors = [], host = {};
        const webFront = {ready: Promise.resolve(), cppFunction: name => async () => { calls.push(name); }};
        root.innerHTML = '<div data-webfront-region data-webfront-region-tag="glass" style="width:10px;height:10px"></div>';
        const publisher = publishRegions(webFront, {...options, target: hosted(host), onError: error => errors.push(error.message)});
        try {
            await publisher.ready;
            host.webfrontRegions.epoch(1, 1);
            await until(() => errors.length > 0);
            expect(errors[0]).toContain('webFront.list()');
            expect(calls).toEqual(['graphics.regions.attach']);
        } finally { publisher.dispose(); }
    });

    it('settles ready when disposed between two attachments', async () => {
        let attempts = 0;
        const webFront = {ready: Promise.resolve(), cppFunction: () => async () => { ++attempts; throw new Error('no session yet'); }};
        const publisher = publishRegions(webFront, {...options, target: hosted({}), onError: () => {}});
        await until(() => attempts === 1);
        publisher.dispose();
        await publisher.ready;
        expect(attempts).toBe(1);
    });

    it('clips each axis on its own', () => {
        root.innerHTML = `<div style="overflow-x:clip;width:50px;height:20px">
            <div data-webfront-region style="width:100px;height:40px"></div></div>`;
        expect(collect({viewport: view}).regions[0]).toEqual({x: 0, y: 0, width: 50, height: 40, kind: 'page'});
    });

    it('measures in the visual viewport, whatever the zoom', () => {
        root.innerHTML = `<div data-webfront-region style="position:absolute;left:10px;top:20px;width:40px;height:30px"></div>`;
        const pinched = collect({viewport: {offsetLeft: 5, offsetTop: 10, width: 400, height: 300}});
        expect(pinched.viewportWidth).toBe(400);
        expect(pinched.regions[0]).toEqual({x: 5, y: 10, width: 40, height: 30, kind: 'page'});
        root.style.zoom = '2';
        const zoomed = collect({viewport: view}).regions[0];
        expect(Math.round(zoomed.width)).toBe(80);
        expect(Math.round(zoomed.height)).toBe(60);
    });

    it('orders regions by their stacking, holes included, and skips what is hidden', () => {
        root.innerHTML = `
            <div data-webfront-region="scene" style="position:absolute;z-index:2;left:10px;top:10px;width:20px;height:20px"></div>
            <div data-webfront-region style="position:absolute;z-index:1;left:0;top:0;width:100px;height:100px"></div>
            <div data-webfront-region style="display:none;width:100px;height:100px"></div>
            <div data-webfront-region style="visibility:hidden;width:100px;height:100px"></div>`;
        expect(collect({viewport: view}).regions.map(region => region.kind)).toEqual(['page', 'scene']);
    });

    it('orders overlapping tagged elements as they are painted, for an engine that draws under each', () => {
        const panel = (name, style) => `<div data-webfront-region data-webfront-region-tag="${name}"
            style="position:absolute;top:0;width:60px;height:40px;border-radius:20px;${style}">`;
        const tags = () => collect().regions.map(region => region.appearance.tag);
        root.innerHTML = `${panel('first', 'left:0;z-index:2')}</div>${panel('second', 'left:30px;z-index:1')}</div>`;
        expect(tags()).toEqual(['second', 'first']);
        root.innerHTML = `${panel('first', 'left:0')}</div>${panel('second', 'left:30px')}</div>`;
        expect(tags()).toEqual(['first', 'second']);
        root.innerHTML = `${panel('outer', 'left:0;z-index:3')}${panel('inner', 'left:10px')}</div></div>`;
        expect(tags()).toEqual(['outer', 'inner']);
        // Apart, or found by no hit test: the order of the document.
        root.innerHTML = `${panel('first', 'left:0;z-index:2')}</div>${panel('second', 'left:80px;z-index:1')}</div>`;
        expect(tags()).toEqual(['first', 'second']);
        root.innerHTML = `${panel('first', 'left:0;z-index:2')}</div>${panel('second', 'left:30px;z-index:1;pointer-events:none')}</div>`;
        expect(tags()).toEqual(['first', 'second']);
    });

    it('follows the paint order of stacking contexts that no z-index shows', () => {
        // The transform keeps the hole's z-index inside its context, below the page element that follows it.
        root.innerHTML = `
            <div style="position:absolute;transform:translateZ(0);left:0;top:0">
                <div data-webfront-region="scene" style="position:absolute;z-index:9;left:0;top:0;width:50px;height:50px"></div></div>
            <div data-webfront-region style="position:absolute;left:0;top:0;width:100px;height:100px"></div>`;
        expect(collect({viewport: view}).regions.map(region => region.kind)).toEqual(['scene', 'page']);
    });

    it('leaves an overlap to the page where the page is on top of part of it', () => {
        root.innerHTML = `
            <div data-webfront-region style="position:absolute;left:0;top:0;width:100px;height:100px"></div>
            <div data-webfront-region="scene" style="position:absolute;left:0;top:0;width:80px;height:80px"></div>
            <div data-webfront-region style="position:absolute;left:0;top:0;width:20px;height:20px"></div>`;
        const kinds = collect({viewport: view}).regions.map(region => `${region.kind}:${region.width}`);
        expect(kinds).toEqual(['page:100', 'scene:80', 'page:20']);
        root.children[1].style.zIndex = '2';
        root.children[2].style.zIndex = '3';
        expect(collect({viewport: view}).regions.map(region => region.width)).toEqual([100, 80, 20]);
    });

    it('finds a small page element showing through a corner of a hole', () => {
        root.innerHTML = `
            <div data-webfront-region="scene" style="position:absolute;left:0;top:0;width:160px;height:120px"></div>
            <div data-webfront-region style="position:absolute;z-index:1;left:40px;top:30px;width:12px;height:12px"></div>`;
        expect(collect({viewport: view}).regions.map(region => region.kind)).toEqual(['scene', 'page']);
    });

    it('publishes again when a clipping ancestor resizes', async () => {
        const calls = [], host = {};
        const webFront = {ready: Promise.resolve(), cppFunction: name => async (...args) => { calls.push([name, ...args]); }};
        root.innerHTML = `<div id="frame" style="overflow:hidden;width:50px;height:20px">
            <div data-webfront-region style="width:40px;height:40px"></div></div>`;
        const sheet = root.appendChild(document.createElement('style'));
        const publisher = publishRegions(webFront, {...options, target: hosted(host)});
        const published = () => calls.filter(call => call[0] === 'graphics.regions.publish');
        try {
            await publisher.ready;
            host.webfrontRegions.epoch(1, 1);
            await until(() => published().length === 1);
            // A rule of a style sheet changes no attribute and no text of the observed elements' own.
            sheet.sheet.insertRule('#frame { height: 40px !important }');
            await until(() => published().length === 2);
            expect(published()[1][9][3]).toBe(40);
        } finally { publisher.dispose(); }
    });

    it('publishes again after a failure and after a reconnection', async () => {
        const calls = [];
        let failing = true, early = true, reconnected;
        const webFront = {
            ready: Promise.resolve(),
            onReconnect: handler => { reconnected = handler; return () => { reconnected = undefined; }; },
            cppFunction: name => async (...args) => {
                calls.push([name, ...args]);
                if (name === 'graphics.regions.attach' && early) { early = false; throw new Error('no session yet'); }
                if (name === 'graphics.regions.publish' && failing) { failing = false; throw new Error('link lost'); }
            },
        };
        const host = {};
        const target = hosted(host);
        root.innerHTML = `<div data-webfront-region style="width:10px;height:10px"></div>`;
        const publisher = publishRegions(webFront, {...options, target, onError: () => {}});
        try {
            await publisher.ready;
            host.webfrontRegions.epoch(1, 1);
            await until(() => calls.filter(call => call[0] === 'graphics.regions.publish').length === 2);
            reconnected();
            await until(() => calls.filter(call => call[0] === 'graphics.regions.attach').length === 3);
        } finally { publisher.dispose(); }
        expect(reconnected).toBeUndefined();
    });

    it('measures the appearance of the elements the page tagged, and of no other', () => {
        root.innerHTML = `<div style="opacity:0.5;overflow:hidden;width:80px;height:100px">
            <div data-webfront-region data-webfront-region-tag="glass" style="width:100px;height:40px;opacity:0.5;border-radius:12px"></div>
            <div data-webfront-region style="width:50px;height:40px;border-radius:12px"></div></div>`;
        const [glass, plain] = collect({viewport: {...view, offsetTop: 10}}).regions;
        expect(glass).toEqual({x: 0, y: 0, width: 80, height: 30, kind: 'page',
            appearance: {x: 0, y: -10, width: 100, height: 40, radius: 12, opacity: 0.25, tag: 'glass'}});
        expect(plain).toEqual({x: 0, y: 30, width: 50, height: 40, kind: 'page'});
    });

    it('measures a radius as it is drawn: a percentage, a scale, a corner larger than the box', () => {
        const radius = style => {
            root.innerHTML = `<div data-webfront-region data-webfront-region-tag style="width:100px;height:40px;${style}"></div>`;
            return collect({viewport: view}).regions[0].appearance.radius;
        };
        expect(radius('')).toBe(0);
        expect(radius('border-radius:10%')).toBeCloseTo(10, 3);
        expect(radius('border-radius:8px 0 0 0;transform:scale(2);transform-origin:0 0')).toBeCloseTo(16, 3);
        expect(radius('border-radius:999px')).toBeCloseTo(20, 3);
        expect(radius('border-radius:80px 0 0 0;height:100px')).toBeCloseTo(80, 3);
        expect(radius('border-radius:80px 120px 0 0;height:100px')).toBeCloseTo(40, 3);
    });

    it('keeps a tagged element that takes no pointer, as only drawn', () => {
        root.innerHTML = `<div data-webfront-region data-webfront-region-tag="shade" style="pointer-events:none;width:100px;height:40px"></div>
            <div data-webfront-region style="pointer-events:none;width:100px;height:40px"></div>
            <div data-webfront-region data-webfront-region-tag style="visibility:hidden;width:100px;height:40px"></div>`;
        const {regions} = collect({viewport: view});
        expect(regions.map(region => [region.kind, region.appearance?.tag])).toEqual([['visual', 'shade']]);
    });

    it('publishes the appearance in version 2, and a page that tags nothing in version 1', async () => {
        const calls = [], host = {};
        const webFront = {ready: Promise.resolve(), list: items => ({list: [...items]}),
            cppFunction: name => async (...args) => { calls.push([name, ...args]); }};
        root.innerHTML = `<div data-webfront-region style="width:10px;height:20px"></div>
            <div data-webfront-region data-webfront-region-tag="glass" style="width:30px;height:40px;border-radius:5px"></div>`;
        const publisher = publishRegions(webFront, {...options, target: hosted(host)});
        try {
            await publisher.ready;
            host.webfrontRegions.epoch(1, 1);
            await until(() => calls.length === 2);
            expect(calls[1].slice(0, 2)).toEqual(['graphics.regions.publishStyled', 2]);
            expect([...calls[1][9]]).toEqual([0, 0, 10, 20, 0, 0, 0, 0, 0, 0, 0, 0, 0, 20, 30, 40, 0, 1, 0, 20, 30, 40, 5, 1]);
            expect(calls[1][10]).toEqual({list: ['', 'glass']});
            // The tag alone is a change.
            root.lastElementChild.setAttribute('data-webfront-region-tag', 'dark');
            await until(() => calls.length === 3);
            expect(calls[2][10]).toEqual({list: ['', 'dark']});
            root.lastElementChild.removeAttribute('data-webfront-region-tag');
            await until(() => calls.length === 4);
            expect(calls[3].slice(0, 2)).toEqual(['graphics.regions.publish', 1]);
            expect(calls[3].length).toBe(10);
            expect([...calls[3][9]]).toEqual([0, 0, 10, 20, 0, 0, 20, 30, 40, 0]);
        } finally { publisher.dispose(); }
    });

    // A panel that slides over 300 ms, what is published meanwhile and, for a failure to say, what each place was read from. WKWebView
    // once published a place 250 ms ahead of the next one (#1295): the clocks tell a reading out of a frame from a late start of the slide.
    const slide = async (extra, animate, meanwhile) => {
        const published = [], record = [], host = {};
        let frames = 0, frame = null;
        host.requestAnimationFrame = callback => requestAnimationFrame(time => {
            frame = time;
            try { callback(time); } finally { frame = null; }
        });
        const ms = time => time?.toFixed(1) ?? 'none';
        const webFront = {ready: Promise.resolve(), cppFunction: name => async (...args) => {
            if (name !== 'graphics.regions.publish') return;
            published.push(args[8][0]);
            const [running] = root.querySelector('#slider').getAnimations();
            record.push(`${args[8][0]} at ${ms(performance.now())}, ${frame === null ? 'from a timer' : `in the frame of ${ms(frame)}`}, `
                + `timeline ${ms(document.timeline.currentTime)}, `
                + (running ? `slide ${running.playState}${running.pending ? ' (pending)' : ''} from ${ms(running.startTime)} at ${ms(running.currentTime)}` : 'no slide'));
        }};
        root.innerHTML = `<style>@keyframes spin { to { transform: rotate(1turn) } } @keyframes drift { from { transform: translateX(0) } }</style>
            <div id="spinner" style="width:5px;height:5px;animation:spin 1s linear infinite"></div>
            <div id="slider" data-webfront-region style="position:absolute;width:50px;height:20px;transition:transform 300ms linear"></div>`;
        const slider = root.querySelector('#slider');
        const publisher = publishRegions(webFront, {...options, ...extra, target: hosted(host)});
        const count = () => { ++frames; if (frames > 0) requestAnimationFrame(count); };
        try {
            await publisher.ready;
            host.webfrontRegions.epoch(1, 1);
            await until(() => published.length === 1);
            slider.getBoundingClientRect();
            const ended = new Promise(resolve => slider.addEventListener('transitionend', resolve, {once: true}));
            frames = 0;
            requestAnimationFrame(count);
            slider.style.transform = 'translateX(200px)';
            await meanwhile?.();
            await ended;
            const during = frames;
            await until(() => published.at(-1) === 200);
            await animate?.(slider, published);
            const last = published.length;
            await new Promise(resolve => setTimeout(resolve, 150));
            expect(published.length).toBe(last);  // the spinner moves no region: nothing is measured for it
            return {published: [...published], during, record: record.join('\n')};  // disposing publishes once more
        } finally {
            frames = -Infinity;
            publisher.dispose();
        }
    };

    it('publishes a sliding panel at its end only, by default', async () => {
        const {published} = await slide({});
        // The change of style publishes the start of the transition, its end the final place.
        expect(published.length).toBeLessThanOrEqual(3);
    });

    it('follows a sliding panel at each frame when asked, then stops', async () => {
        const {published, during, record} = await slide({follow: 'animations'});
        expect(published.at(-1)).toBe(200);
        // One a frame: more than at the end only, wherever the slide had the frames for it.
        expect(published.length).toBeGreaterThanOrEqual(Math.min(4, during));
        expect(published.length).toBeLessThanOrEqual(during + 3);
        // It only advances, but for the clock of the animations: WebKitGTK reads it live, in whole milliseconds, even twice in a frame, and
        // two readings may round apart. A millisecond of the slide is 200 / 300 pixels.
        const back = published.slice(1).map((left, index) => published[index] - left);
        expect(Math.max(...back)).withContext(record).toBeLessThan(200 / 300 + 0.01);
    });

    // Out of a frame, WebKit places an element near the start of a transition that is past its end and that no frame has ended.
    it('publishes no place from before when the page is busy past the end of a slide', async () => {
        const pause = ms => new Promise(resolve => setTimeout(resolve, ms));
        const busy = ms => { for (const start = performance.now(); performance.now() - start < ms;); };
        const {published, record} = await slide({follow: 'animations'}, undefined, async () => {
            await pause(60);
            busy(60);
            await pause(1);
            busy(320);
        });
        const back = published.slice(1).map((left, index) => published[index] - left);
        expect(Math.max(...back)).withContext(record).toBeLessThan(200 / 300 + 0.01);
    });

    it('still publishes a page that draws no frame and never ends an animation', async () => {
        root.innerHTML = '<div data-webfront-region style="width:50px;height:20px"></div>';
        const {timeline} = document, target = root.firstElementChild, published = [];
        const stuck = {playState: 'running', startTime: 0, playbackRate: 1, timeline, effect: {target, getComputedTiming: () => ({endTime: 1, fill: 'none'})}};
        const page = new Proxy(document, {get: (object, key) => key === 'getAnimations' ? () => [stuck]
            : typeof object[key] === 'function' ? object[key].bind(object) : object[key]});
        const host = {document: page, requestAnimationFrame: () => 0};
        const webFront = {ready: Promise.resolve(), cppFunction: name => async (...args) => {
            if (name === 'graphics.regions.publish') published.push(args[8][2]);
        }};
        const publisher = publishRegions(webFront, {...options, target: hosted(host)});
        try {
            await publisher.ready;
            host.webfrontRegions.epoch(1, 1);
            await until(() => published.length === 1);
            expect(published).toEqual([50]);
        } finally { publisher.dispose(); }
    });

    it('follows an endless animation of a region, until it is cancelled', async () => {
        await slide({follow: 'animations'}, async (slider, published) => {
            const before = published.length;
            slider.style.transition = 'none';
            slider.style.animation = 'drift 400ms linear infinite alternate';
            await until(() => published.length > before + 4);
            slider.style.animation = 'none';
            await until(() => published.at(-1) === 200);
        });
    });

    it('follows an animation that already ran when it started, and one that refresh() announces', async () => {
        const published = [], host = {};
        const webFront = {ready: Promise.resolve(), cppFunction: name => async (...args) => {
            if (name === 'graphics.regions.publish') published.push(args[8][0]);
        }};
        root.innerHTML = '<div data-webfront-region style="position:absolute;width:50px;height:20px"></div>';
        const slider = root.firstElementChild;
        // Too long to end by itself: a machine that draws few frames in a second takes the time it needs to publish several places.
        const slide = () => slider.animate([{transform: 'none'}, {transform: 'translateX(200px)'}], {duration: 60000, fill: 'forwards'});
        const running = slide();
        const publisher = publishRegions(webFront, {...options, follow: 'animations', target: hosted(host)});
        try {
            await publisher.ready;
            host.webfrontRegions.epoch(1, 1);
            await until(() => published.length > 3);
            running.finish();
            await until(() => published.at(-1) === 200);
            running.cancel();
            const before = published.length, next = slide();
            publisher.refresh();
            await until(() => published.length > before + 3);
            next.finish();
            await until(() => published.at(-1) === 200);
        } finally { publisher.dispose(); }
    });

    it('gives the whole view to an open menu or modal', () => {
        root.innerHTML = `<div role="menu" style="display:none">menu</div><dialog>dialog</dialog>`;
        const menu = root.querySelector('[role=menu]'), dialog = root.querySelector('dialog');
        expect(collect().modal).toBeFalse();
        menu.style.display = 'block';
        expect(collect().modal).toBeTrue();
        menu.style.pointerEvents = 'none';  // it takes no pointer, and still covers
        expect(collect().modal).toBeTrue();
        menu.style.display = 'none';
        dialog.showModal();
        try { expect(collect().modal).toBeTrue(); }
        finally { dialog.close(); }
        expect(collect().modal).toBeFalse();
    });

    it('publishes once the host said what to measure for, again after a change, and not without one', async () => {
        const calls = [];
        const webFront = {ready: Promise.resolve(), cppFunction: name => async (...args) => { calls.push([name, ...args]); }};
        const host = {};
        const target = hosted(host);
        root.innerHTML = `<div data-webfront-region style="position:absolute;left:0;top:0;width:100px;height:50px"></div>`;
        const publisher = publishRegions(webFront, {...options, target});
        try {
            await publisher.ready;
            expect(calls.map(call => call[0])).toEqual(['graphics.regions.attach']);
            host.webfrontRegions.epoch(3, 5);
            await until(() => calls.length === 2);
            const [name, version, , sequence, generation, epoch, , , modal, values] = calls[1];
            expect([name, version, sequence, generation, epoch, modal]).toEqual(['graphics.regions.publish', 1, 1, 3, 5, false]);
            expect([...values]).toEqual([0, 0, 100, 50, 0]);
            root.firstElementChild.style.left = '10px';
            await until(() => calls.length === 3);
            expect(calls[2][3]).toBe(2);
            expect(calls[2][9][0]).toBe(10);
            publisher.refresh();
            await new Promise(resolve => setTimeout(resolve, 150));
            expect(calls.length).toBe(3);
            host.webfrontRegions.epoch(4, 6);
            await until(() => calls.length === 4);
            root.innerHTML = '<div data-webfront-region style="width:1px;height:1px"></div>'.repeat(257);
            await until(() => calls.length === 5);
            expect(calls[4][8]).toBeTrue();
        } finally { publisher.dispose(); }
        expect(host.webfrontRegions).toBeUndefined();
        // Disposed, the page takes the whole view back.
        expect(calls.length).toBe(6);
        expect(calls[5][8]).toBeTrue();
        expect(calls[5][9].length).toBe(0);
    });
});
