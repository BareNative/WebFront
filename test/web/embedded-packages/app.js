// The packages come from the WebFront the program links (webfront_embed_directory, PACKAGES): none is copied beside this file.
import {publishRegions} from './@webfront/regions/index.mjs';
import {preferences, selfTest, windowService} from './@webfront/services/index.mjs';
import {createStore} from './@webfront/store/index.mjs';

// Each window of the application follows the preferences the others change (#1223): `heard` is what this one was told.
globalThis.settings = preferences();
globalThis.heard = [];
const watch = settings.watch((key, value) => {
    heard.push([key, value]);
    // The second window says what it heard, for the first one to be told in its turn.
    if (location.search === '?second' && key === 'say') settings.set('second heard', heard.splice(0));
});
await watch.ready;
if (location.search === '?second') {
    await settings.set('second', 'ready');
} else {
    publishRegions(webFront);
    document.title = [selfTest(), typeof windowService().placement, typeof createStore('panels', {}).subscribe].join(' ');
}
