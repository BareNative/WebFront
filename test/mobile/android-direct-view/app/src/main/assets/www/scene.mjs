// The page of the scene test: it says hello at each load and tells each contact of its block, which it receives over the scene. It
// publishes that block as its only region (js/regions, copied beside it by RunAndroidDirectView.sh), which counts once the host routes.
import {publishRegions} from '/regions.mjs';

await webFront.ready;
const saw = word => webFront.cppFunction('saw')(word);
for (const kind of ['down', 'up', 'cancel'])
    document.getElementById('block').addEventListener(`pointer${kind}`, event => saw(`${event.pointerType}-${kind}`));
// The hover of a mouse; a click makes the pointer come with its button and leave at the end, which is not one.
let hovered = false;
const mouse = (kind, told) => document.getElementById('block').addEventListener(`pointer${kind}`, event => event.pointerType === 'mouse' && told(event));
mouse('enter', event => { if (event.buttons === 0) { hovered = true; saw('mouse-enter'); } });
mouse('leave', () => { if (hovered) { hovered = false; saw('mouse-leave'); } });
document.getElementById('block').addEventListener('click', () => saw('click'));
document.getElementById('block').addEventListener('wheel', event => saw(event.deltaY > 0 ? 'wheel-down' : 'wheel-up'));
publishRegions(webFront);
document.getElementById('block').addEventListener('pointerup', () => webFront.cppFunction('touched')());
await webFront.cppFunction('hello')();
