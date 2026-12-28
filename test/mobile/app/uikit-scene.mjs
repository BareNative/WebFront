// The page of the scene test: it says hello at each load and publishes its block as its
// only region (js/regions, copied beside it by the build), which counts once the host routes.
import {publishRegions} from '/regions.mjs';

await webFront.ready;
publishRegions(webFront);
// The script reads the block on the screen after this hello: the second frame starts once the first one, which has the block, left the page.
await new Promise(shown => requestAnimationFrame(() => requestAnimationFrame(shown)));
await webFront.cppFunction('hello')();
