// wf check: the declarations of @webfront/regions, as installed from the registry.
import {collectRegions, publishRegions, type RegionDescription} from '@webfront/regions';

const description: RegionDescription = collectRegions(window, {selector: '[data-webfront-region]'});
// @ts-expect-error -- a region is the page's or a hole of the scene
const wrong: RegionDescription['regions'][number]['kind'] = 'other';
const publisher = publishRegions({ready: Promise.resolve(), cppFunction: () => async () => description});
publisher.refresh();
publisher.dispose();
