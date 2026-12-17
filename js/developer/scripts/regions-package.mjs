// wf run regions-package: prepare a publishable npm archive of @webfront/regions; this never publishes it.
import {packageArchive, writePackage} from './package-archive.mjs';

export const regionsPackage = project => packageArchive(project, 'regions', 'regions');

export default context => writePackage(context, 'regions', 'regions', 'Regions package');
