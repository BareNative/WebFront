// The page of the scene test: it says hello at each load and publishes its block as its
// only region (js/regions, copied beside it by the build), which counts once the host routes.
import {publishRegions} from '/regions.mjs';

await webFront.ready;
publishRegions(webFront);
await webFront.cppFunction('hello')();
