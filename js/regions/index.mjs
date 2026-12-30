// The page side of webfront::graphics::RegionChannel (ADR-031 section 10.4): tells the host which parts of a page drawn over
// a native scene are its own, so that the host gives every other contact to the scene without asking the page.

const VERSION = 1;
const STYLED_VERSION = 2;  // regions with an appearance: only for a page that tags one
const TAG = 'data-webfront-region-tag';
const MAX_REGIONS = 256;
const RETRIES = 5;
const MODAL = 'dialog:modal, [data-webfront-modal], [role="menu"], [popover]:popover-open';

function visible(view, element) {
    for (let node = element; node; node = node.parentElement) {
        const style = view.getComputedStyle(node);
        if (style.display === 'none') return false;
    }
    return view.getComputedStyle(element).visibility !== 'hidden';
}

const touchable = (view, element) => view.getComputedStyle(element).pointerEvents !== 'none';

// Whether an element is drawn at all, whether or not it takes the pointer.
function shown(view, element) {
    return element.getClientRects().length > 0 && view.getComputedStyle(element).visibility !== 'hidden';
}

// Whether this ancestor is the containing block of its absolutely (or fixed) positioned descendants.
function contains(style, position) {
    if (position === 'absolute' && style.position !== 'static') return true;
    return [style.transform, style.translate, style.scale, style.rotate, style.perspective, style.filter, style.backdropFilter]
        .some(value => value && value !== 'none') || /layout|paint|strict|content/.test(style.contain)
        || /transform|perspective|filter|translate|scale|rotate/.test(style.willChange);
}

// The part of an element that its scrolling and clipping ancestors let through.
function clipped(view, element) {
    const box = element.getBoundingClientRect();
    let left = box.left, top = box.top, right = box.right, bottom = box.bottom;
    let position = view.getComputedStyle(element).position;
    for (let node = element.parentElement; node && node !== view.document.documentElement; node = node.parentElement) {
        const style = view.getComputedStyle(node);
        // An absolutely or fixed positioned element is not clipped by what lies between it and its containing block.
        if ((position === 'absolute' || position === 'fixed') && !contains(style, position)) continue;
        const horizontal = style.overflowX !== 'visible', vertical = style.overflowY !== 'visible';
        if (horizontal || vertical) {
            const limit = node.getBoundingClientRect();
            // Each axis on its own: `overflow-x: clip` leaves the other one visible.
            if (horizontal) [left, right] = [Math.max(left, limit.left), Math.min(right, limit.right)];
            if (vertical) [top, bottom] = [Math.max(top, limit.top), Math.min(bottom, limit.bottom)];
        }
        position = style.position;
    }
    return {left, top, right, bottom};
}

// How a tagged element looks, for an engine that draws under it: its whole box, the radius of its top left corner as drawn
// (percentages, scaling transforms and corners that do not fit included) and its opacity with that of its ancestors.
function appearance(view, element, offsetX, offsetY) {
    const box = element.getBoundingClientRect(), style = view.getComputedStyle(element);
    const width = element.offsetWidth || box.width, height = element.offsetHeight || box.height;
    const corners = ['TopLeft', 'TopRight', 'BottomRight', 'BottomLeft'].map(corner => {
        const [across, down = across] = style[`border${corner}Radius`].split(' ');
        const length = (value, side) => value.endsWith('%') ? parseFloat(value) / 100 * side : parseFloat(value);
        return [length(across, width), length(down, height)];
    });
    // CSS reduces all the corners together until no side is shorter than its two radii.
    const fit = Math.min(1, ...[[0, 1, 0, width], [3, 2, 0, width], [0, 3, 1, height], [1, 2, 1, height]]
        .map(([a, b, axis, side]) => side / (corners[a][axis] + corners[b][axis])));
    let opacity = 1;
    for (let node = element; node; node = node.parentElement) opacity *= parseFloat(view.getComputedStyle(node).opacity);
    return {x: box.left - offsetX, y: box.top - offsetY, width: box.width, height: box.height,
        radius: corners[0][0] * fit * box.width / width, opacity: Math.min(Math.max(opacity, 0), 1),
        tag: element.getAttribute(TAG)};
}

// The regions that the engine's own hit test, which knows every stacking context, finds at each point of a grid over the overlap
// of two of them, its edges included, at most 8 CSS pixels apart up to 33 samples a side: their elements, from the top.
function* samples(view, selector, one, other) {
    const left = Math.max(one.box.left, other.box.left) + 0.5, right = Math.min(one.box.right, other.box.right) - 0.5;
    const top = Math.max(one.box.top, other.box.top) + 0.5, bottom = Math.min(one.box.bottom, other.box.bottom) - 0.5;
    const columns = Math.min(32, Math.max(1, Math.ceil((right - left) / 8)));
    const rows = Math.min(32, Math.max(1, Math.ceil((bottom - top) / 8)));
    for (let row = 0; row <= rows; ++row) {
        for (let column = 0; column <= columns; ++column) {
            yield view.document.elementsFromPoint(left + (right - left) * column / columns, top + (bottom - top) * row / rows)
                .map(element => element.closest(selector)).filter(owner => owner === one.element || owner === other.element);
        }
    }
}

// Whether a scene hole is painted over a page element. Where one sample finds the page on top, or none can say, the page keeps
// the overlap.
function holeOnTop(view, selector, hole, page) {
    let found = false;
    for (const [first] of samples(view, selector, hole, page)) {
        if (first === page.element) return false;
        if (first === hole.element) found = true;
    }
    return found;
}

// Whether a tagged element is painted over another that follows it in the document. The first sample that finds both says so:
// one alone is in the rounded corner of the other. None finds an element that takes no pointer.
function earlierOnTop(view, selector, earlier, later) {
    if (earlier.element.contains(later.element)) return false;
    for (const owners of samples(view, selector, earlier, later))
        if (owners.includes(earlier.element) && owners.includes(later.element)) return owners[0] === earlier.element;
    return false;
}

// The order of overlapping regions only matters between the page's and the scene's holes, and between tagged elements, which an
// engine draws under one by one: each such pair is put in the order the engine paints it, the others keep the order of the
// document. Contradicting pairs are sorted again without those of tagged elements, then leave the holes at the bottom.
function stacked(view, selector, found, tagged = true) {
    const above = found.map(() => []), waiting = found.map(() => 0);
    const apart = (a, b) => a.left >= b.right || b.left >= a.right || a.top >= b.bottom || b.top >= a.bottom;
    const order = (low, high) => {
        above[low].push(high);
        ++waiting[high];
    };
    found.forEach((one, i) => {
        found.forEach((other, j) => {
            if (i >= j || apart(one.box, other.box)) return;
            const kinds = [one.region.kind, other.region.kind];
            if (kinds[0] === 'scene' && kinds[1] === 'page') order(...holeOnTop(view, selector, one, other) ? [j, i] : [i, j]);
            else if (kinds[0] === 'page' && kinds[1] === 'scene') order(...holeOnTop(view, selector, other, one) ? [i, j] : [j, i]);
            else if (tagged && one.region.appearance && other.region.appearance)
                order(...earlierOnTop(view, selector, one, other) ? [j, i] : [i, j]);
        });
    });
    const sorted = [], ready = found.map((_, i) => i).filter(i => !waiting[i]);
    while (ready.length) {
        ready.sort((a, b) => a - b);
        const next = ready.shift();
        sorted.push(found[next]);
        for (const high of above[next])
            if (!--waiting[high]) ready.push(high);
    }
    if (sorted.length === found.length) return sorted;
    if (tagged && found.some(({region}) => region.appearance)) return stacked(view, selector, found, false);
    return [...found].sort((a, b) => (a.region.kind === 'page') - (b.region.kind === 'page'));
}

/** The regions of the page as the host expects them: in CSS pixels of the visual viewport, from the bottom to the top. */
export function collectRegions(view = globalThis, {selector = '[data-webfront-region]', modal = MODAL,
    viewport = view.visualViewport} = {}) {
    const offsetX = viewport?.offsetLeft ?? 0, offsetY = viewport?.offsetTop ?? 0;
    const width = viewport?.width ?? view.innerWidth, height = viewport?.height ?? view.innerHeight;
    const covered = [...view.document.querySelectorAll(modal)].some(element => shown(view, element));
    const found = [];
    for (const element of view.document.querySelectorAll(selector)) {
        const tagged = element.hasAttribute(TAG), takes = touchable(view, element);
        if (!visible(view, element) || !(takes || tagged)) continue;
        const box = clipped(view, element);
        const left = Math.max(box.left - offsetX, 0), top = Math.max(box.top - offsetY, 0);
        const right = Math.min(box.right - offsetX, width), bottom = Math.min(box.bottom - offsetY, height);
        if (right <= left || bottom <= top) continue;
        found.push({element, box: {left: left + offsetX, top: top + offsetY, right: right + offsetX, bottom: bottom + offsetY},
            region: {x: left, y: top, width: right - left, height: bottom - top,
                kind: !takes ? 'visual' : element.getAttribute('data-webfront-region') === 'scene' ? 'scene' : 'page',
                ...tagged && {appearance: appearance(view, element, offsetX, offsetY)}}});
    }
    return {viewportWidth: width, viewportHeight: height, modal: covered,
        regions: stacked(view, selector, found).map(entry => entry.region)};
}

const KINDS = ['page', 'scene', 'visual'];

// A publication beyond the bounds is refused by the host: a page with too many regions takes the whole view instead.
// A page that tags no element publishes in version 1.
function encode(description) {
    if (description.regions.length > MAX_REGIONS) return {modal: true, values: new Float64Array(0)};
    if (description.regions.some(region => region.appearance)) {
        const values = new Float64Array(description.regions.length * 12);
        description.regions.forEach(({x, y, width, height, kind, appearance: look}, index) => values.set(
            [x, y, width, height, KINDS.indexOf(kind), ...look ? [1, look.x, look.y, look.width, look.height, look.radius, look.opacity] : []],
            index * 12));
        return {modal: description.modal, values, tags: description.regions.map(region => region.appearance?.tag ?? '')};
    }
    const values = new Float64Array(description.regions.length * 5);
    description.regions.forEach((region, index) => values.set(
        [region.x, region.y, region.width, region.height, region.kind === 'scene' ? 1 : 0], index * 5));
    return {modal: description.modal, values};
}

/**
 * Publishes the regions of the page to its host, after each change that can move them, at most once per frame.
 * Elements marked `data-webfront-region` are the page's (`data-webfront-region="scene"` makes a hole); an open menu or modal
 * takes the whole view. An element that also has `data-webfront-region-tag` is published with its appearance.
 * `follow: 'animations'` measures at each frame while a CSS transition or animation runs, instead of at its end.
 */
export function publishRegions(webFront, options = {}) {
    const view = options.target ?? globalThis;
    const report = options.onError ?? (error => console.error('WebFront regions', error));
    const documentId = Math.floor(Math.random() * 0x7fffffff) + 1;
    let generation = 0, epoch = 0, sequence = 0, failures = 0, sent = '', scheduled = false, disposed = false;

    const selector = options.selector ?? '[data-webfront-region]';
    const moves = animation => {
        const target = animation.effect?.target;
        return !!target && (target.matches(selector) || !!target.querySelector(selector));
    };
    // Whether a region has an animation past its end that the engine has not ended yet. WebKit then places the element near the start of
    // the animation, which it says running or finished: out of a frame, where `currentTime` stays that of the last one, and at times in
    // one. A finished animation that keeps its last place stays listed: it is settled in a frame, and once one came since its end.
    let frame = 0;
    const overrun = drawn => view.document.getAnimations().some(animation => {
        const {startTime, playbackRate: rate, timeline, playState} = animation;
        if (startTime === null || rate === 0 || timeline !== view.document.timeline) return false;
        const {endTime, fill} = animation.effect?.getComputedTiming() ?? {};
        const end = startTime + (rate > 0 ? endTime / rate : 0);
        const kept = fill === 'both' || fill === (rate > 0 ? 'forwards' : 'backwards');
        const settled = playState === 'finished' && kept && (drawn || end < frame);
        return (drawn ? timeline.currentTime : view.performance.now()) >= end && !settled && moves(animation);
    });

    let fallback = 0, armed = 0;
    const send = drawn => {
        if (drawn) frame = view.performance.now();
        if (!scheduled) return;
        const description = disposed || epoch === 0 ? null : collectRegions(view, options);
        // The next frame gives the right place. A page that draws none for a second publishes what it has.
        if (description && view.performance.now() - armed < 1000 && overrun(drawn)) {
            view.clearTimeout(fallback);
            if (drawn) view.requestAnimationFrame(() => send(true));
            fallback = view.setTimeout(send, 100, false);
            return;
        }
        scheduled = false;
        view.clearTimeout(fallback);
        if (!description) return;
        const {modal, values, tags} = encode(description);
        const key = `${generation}|${epoch}|${description.viewportWidth}|${description.viewportHeight}|${modal}|${values}`
            + (tags ? JSON.stringify(tags) : '');
        if (key === sent) return;
        sent = key;
        const common = [documentId, ++sequence, generation, epoch, description.viewportWidth, description.viewportHeight, modal, values];
        const publish = async () => {
            if (!tags) return webFront.cppFunction('graphics.regions.publish')(VERSION, ...common);
            if (!webFront.list) throw new Error('A region with data-webfront-region-tag needs webFront.list()');
            return webFront.cppFunction('graphics.regions.publishStyled')(STYLED_VERSION, ...common, webFront.list(tags));
        };
        publish().then(() => { failures = 0; }, error => {
            report(error);
            if (disposed || failures >= RETRIES) return;
            sent = '';
            view.setTimeout(schedule, 100 * 2 ** failures++);
        });
    };
    const schedule = () => {
        if (scheduled || disposed) return;
        scheduled = true;
        armed = view.performance.now();
        view.requestAnimationFrame(() => send(true));
        fallback = view.setTimeout(send, 100, false);  // a page that draws no frame still publishes
    };

    // What runs is asked of the document at each frame: an animation may end, be cancelled or go with its element. One without
    // an end counts only where it can move a region, not in a spinner.
    const moving = () => view.document.getAnimations().some(animation => animation.playState === 'running'
        && (animation.effect?.getComputedTiming().endTime !== Infinity || moves(animation)));
    let following = false;
    const step = () => {
        following = !disposed && moving();
        if (disposed) return;
        schedule();
        if (following) view.requestAnimationFrame(step);
    };
    const follow = () => { if (!following) step(); };

    const sizes = new view.ResizeObserver(schedule);
    const watch = () => {
        sizes.disconnect();
        sizes.observe(view.document.documentElement);
        // An ancestor that resizes changes what it clips, without the marked element changing size.
        for (const element of view.document.querySelectorAll(selector))
            for (let node = element; node && node !== view.document.documentElement; node = node.parentElement)
                sizes.observe(node);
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
    const follows = options.follow === 'animations';
    const starts = follows ? ['transitionrun', 'animationstart'] : [];
    for (const [target, name] of events) target.addEventListener(name, schedule, {capture: true, passive: true});
    for (const name of starts) view.document.addEventListener(name, follow, {capture: true, passive: true});
    if (follows) follow();  // what already runs announces nothing more

    const registry = {
        // Called by the host: the surface or its geometry changed, or it asks for the regions again.
        epoch(nextGeneration, nextEpoch) {
            generation = nextGeneration;
            epoch = nextEpoch;
            failures = 0;
            sent = '';
            schedule();
        },
    };
    view.webfrontRegions = registry;
    // The host may not have its session yet: the page asks again, less often each time, until it is heard.
    let again = 0, wake = null;  // `wake` ends the wait before the next attempt, when there is one
    const attach = async (delay = 100) => disposed ? undefined : webFront.cppFunction('graphics.regions.attach')().catch(error => {
        report(error);
        if (disposed) return;
        view.clearTimeout(again);
        return new Promise(resolve => {
            wake = () => {
                wake = null;
                view.clearTimeout(again);
                resolve();
            };
            again = view.setTimeout(() => wake?.(), delay);
        }).then(() => attach(Math.min(2 * delay, 2000)));
    });
    const ready = webFront.ready.then(() => attach());
    ready.catch(report);
    // A reconnection is a new caller on the host's side: it attaches again, and is told what to measure for.
    const offReconnect = webFront.onReconnect?.(() => wake ? wake() : void attach());

    return {
        ready,
        /** For a change that no event announces, such as a script moving an element by a transform or by `animate()`. */
        refresh: follows ? follow : schedule,
        dispose() {
            // Nothing will be measured any more: the page takes the whole view back before the last regions grow false.
            if (!disposed && epoch !== 0)
                webFront.cppFunction('graphics.regions.publish')(VERSION, documentId, ++sequence, generation, epoch,
                    view.innerWidth, view.innerHeight, true, new Float64Array(0)).catch(report);
            disposed = true;
            wake?.();  // `ready` settles: nothing more is asked
            offReconnect?.();
            sizes.disconnect();
            changes.disconnect();
            for (const [target, name] of events) target.removeEventListener(name, schedule, {capture: true});
            for (const name of starts) view.document.removeEventListener(name, follow, {capture: true});
            if (view.webfrontRegions === registry) delete view.webfrontRegions;
        },
    };
}
