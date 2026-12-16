// The page side of webfront::graphics::RegionChannel (ADR-031 section 10.4): tells the host which parts of a page drawn over
// a native scene are its own, so that the host gives every other contact to the scene without asking the page.

const VERSION = 1;
const MAX_REGIONS = 256;
const MODAL = 'dialog:modal, [data-webfront-modal], [role="menu"], [popover]:popover-open';

function visible(view, element) {
    for (let node = element; node; node = node.parentElement) {
        const style = view.getComputedStyle(node);
        if (style.display === 'none') return false;
    }
    const style = view.getComputedStyle(element);
    return style.visibility !== 'hidden' && style.pointerEvents !== 'none';
}

// The part of an element that its scrolling and clipping ancestors let through.
function clipped(view, element) {
    const box = element.getBoundingClientRect();
    let left = box.left, top = box.top, right = box.right, bottom = box.bottom;
    let position = view.getComputedStyle(element).position;
    for (let node = element.parentElement; node && node !== view.document.documentElement; node = node.parentElement) {
        if (position === 'fixed') break;
        const style = view.getComputedStyle(node);
        // An absolutely positioned element is not clipped by what lies between it and its containing block.
        if (position === 'absolute' && style.position === 'static') continue;
        if (style.overflowX !== 'visible' || style.overflowY !== 'visible') {
            const limit = node.getBoundingClientRect();
            left = Math.max(left, limit.left);
            top = Math.max(top, limit.top);
            right = Math.min(right, limit.right);
            bottom = Math.min(bottom, limit.bottom);
        }
        position = style.position;
    }
    return {left, top, right, bottom};
}

// The stacking of an element: the z-index of each positioned ancestor, from the root, then the order of the document.
function layers(view, element) {
    const chain = [];
    for (let node = element; node && node !== view.document.documentElement; node = node.parentElement) {
        const style = view.getComputedStyle(node);
        if (style.zIndex !== 'auto') chain.unshift(Number(style.zIndex));
    }
    return chain;
}

function below(a, b) {
    for (let i = 0; i < Math.max(a.chain.length, b.chain.length); ++i) {
        const difference = (a.chain[i] ?? 0) - (b.chain[i] ?? 0);
        if (difference) return difference;
    }
    return a.order - b.order;
}

/** The regions of the page as the host expects them: in CSS pixels of the visual viewport, from the bottom to the top. */
export function collectRegions(view = globalThis, {selector = '[data-webfront-region]', modal = MODAL,
    viewport = view.visualViewport} = {}) {
    const offsetX = viewport?.offsetLeft ?? 0, offsetY = viewport?.offsetTop ?? 0;
    const width = viewport?.width ?? view.innerWidth, height = viewport?.height ?? view.innerHeight;
    const covered = [...view.document.querySelectorAll(modal)].some(element => visible(view, element));
    const found = [];
    let order = 0;
    for (const element of view.document.querySelectorAll(selector)) {
        ++order;
        if (!visible(view, element)) continue;
        const box = clipped(view, element);
        const left = Math.max(box.left - offsetX, 0), top = Math.max(box.top - offsetY, 0);
        const right = Math.min(box.right - offsetX, width), bottom = Math.min(box.bottom - offsetY, height);
        if (right <= left || bottom <= top) continue;
        found.push({chain: layers(view, element), order, region: {x: left, y: top, width: right - left, height: bottom - top,
            kind: element.getAttribute('data-webfront-region') === 'scene' ? 'scene' : 'page'}});
    }
    found.sort(below);
    return {viewportWidth: width, viewportHeight: height, modal: covered, regions: found.map(entry => entry.region)};
}

// A publication beyond the bounds is refused by the host: a page with too many regions takes the whole view instead.
function encode(description) {
    if (description.regions.length > MAX_REGIONS) return {modal: true, values: new Float64Array(0)};
    const values = new Float64Array(description.regions.length * 5);
    description.regions.forEach((region, index) => values.set(
        [region.x, region.y, region.width, region.height, region.kind === 'scene' ? 1 : 0], index * 5));
    return {modal: description.modal, values};
}

/**
 * Publishes the regions of the page to its host, after each change that can move them, at most once per frame.
 * Elements marked `data-webfront-region` are the page's (`data-webfront-region="scene"` makes a hole); an open menu or modal
 * takes the whole view.
 */
export function publishRegions(webFront, options = {}) {
    const view = options.target ?? globalThis;
    const report = options.onError ?? (error => console.error('WebFront regions', error));
    const documentId = Math.floor(Math.random() * 0x7fffffff) + 1;
    let generation = 0, epoch = 0, sequence = 0, sent = '', scheduled = false, disposed = false;

    let fallback = 0;
    const send = () => {
        if (!scheduled) return;
        scheduled = false;
        view.clearTimeout(fallback);
        if (disposed || epoch === 0) return;
        const description = collectRegions(view, options);
        const {modal, values} = encode(description);
        const key = `${generation}|${epoch}|${description.viewportWidth}|${description.viewportHeight}|${modal}|${values}`;
        if (key === sent) return;
        sent = key;
        webFront.cppFunction('graphics.regions.publish')(VERSION, documentId, ++sequence, generation, epoch,
            description.viewportWidth, description.viewportHeight, modal, values).catch(report);
    };
    const schedule = () => {
        if (scheduled || disposed) return;
        scheduled = true;
        view.requestAnimationFrame(send);
        fallback = view.setTimeout(send, 100);  // a page that draws no frame still publishes
    };

    const sizes = new view.ResizeObserver(schedule);
    const watch = () => {
        sizes.disconnect();
        sizes.observe(view.document.documentElement);
        for (const element of view.document.querySelectorAll(options.selector ?? '[data-webfront-region]'))
            sizes.observe(element);
    };
    const changes = new view.MutationObserver(records => {
        if (records.some(record => record.type === 'childList' || record.attributeName === 'data-webfront-region')) watch();
        schedule();
    });
    changes.observe(view.document.documentElement, {subtree: true, childList: true, attributes: true, characterData: true});
    watch();
    const events = [[view, 'scroll'], [view, 'resize'], [view, 'orientationchange'], [view.document, 'transitionend'],
        [view.document, 'animationend'], [view.document, 'toggle'], [view.visualViewport, 'resize'],
        [view.visualViewport, 'scroll']].filter(([target]) => target);
    for (const [target, name] of events) target.addEventListener(name, schedule, {capture: true, passive: true});

    const registry = {
        // Called by the host: the surface or its geometry changed, or it asks for the regions again.
        epoch(nextGeneration, nextEpoch) {
            generation = nextGeneration;
            epoch = nextEpoch;
            sent = '';
            schedule();
        },
    };
    view.webfrontRegions = registry;
    const ready = webFront.ready.then(() => webFront.cppFunction('graphics.regions.attach')());
    ready.catch(report);

    return {
        ready,
        /** For a change that no event announces, such as a script moving an element by a transform. */
        refresh: schedule,
        dispose() {
            disposed = true;
            sizes.disconnect();
            changes.disconnect();
            for (const [target, name] of events) target.removeEventListener(name, schedule, {capture: true});
            if (view.webfrontRegions === registry) delete view.webfrontRegions;
        },
    };
}
