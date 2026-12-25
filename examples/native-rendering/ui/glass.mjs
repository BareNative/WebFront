// The panel of the scene's page, over the scene: it slides in and out, and the engine draws the frosted glass under it. All the
// page does for that is to tag the panel and publish its regions: they say where it is, its corners and its opacity.
import {publishRegions} from './@webfront/regions/index.mjs';

const style = document.head.appendChild(document.createElement('style'));
style.textContent = `
    #native-scene .box[data-webfront-region-tag] { margin-top: 38px; background: rgba(14, 16, 22, .45); transition: transform .3s ease-out, opacity .3s ease-out, visibility .3s; }
    #native-scene .box.closed { transform: translateX(-110%); opacity: 0; visibility: hidden; pointer-events: none; }
    #native-panel { position: fixed; left: 14px; top: 14px; font: 14px/1.4 sans-serif; }
    @media (prefers-reduced-motion: reduce) { #native-scene .box { transition: none; } }`;

const box = document.querySelector('#native-scene .box');
box.id = 'native-controls';
box.dataset.webfrontRegion = '';
box.dataset.webfrontRegionTag = 'glass';

const button = document.body.appendChild(Object.assign(document.createElement('button'), {type: 'button', id: 'native-panel', textContent: 'Controls'}));
button.dataset.webfrontRegion = '';
button.setAttribute('aria-controls', box.id);
button.setAttribute('aria-expanded', 'true');
button.onclick = () => {
    const closed = box.classList.toggle('closed');
    box.inert = closed;
    button.setAttribute('aria-expanded', String(!closed));
};

export const regions = publishRegions(webFront, {follow: 'animations'});
regions.ready.catch(() => {});  // already reported
