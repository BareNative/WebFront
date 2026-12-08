// wf run store-package: prepare a publishable npm archive; this never publishes it.
import {packageArchive, writePackage} from './package-archive.mjs';

export const storePackage = project => packageArchive(project, 'store', 'store');

export default context => writePackage(context, 'store', 'store', 'Store package');
