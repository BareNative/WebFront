// The packages come from the WebFront the program links (webfront_embed_directory, PACKAGES): none is copied beside this file.
import {publishRegions} from './@webfront/regions/index.mjs';
import {selfTest, windowService} from './@webfront/services/index.mjs';
import {createStore} from './@webfront/store/index.mjs';

publishRegions(webFront);
document.title = [selfTest(), typeof windowService().placement, typeof createStore('panels', {}).subscribe].join(' ');
