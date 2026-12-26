// The page of a project that imports by name every package of WebFront's js/ directory, none of which its manifest declares (#1222).
import {createRoot} from 'react-dom/client';
import {createStore as reactStore, useStore} from '@webfront/react';
import {publishRegions} from '@webfront/regions';
import {preferences, windowService, type WindowPlacement} from '@webfront/services';
import {createStore, type Store} from '@webfront/store';
import {mount} from '@webfront/pty';

const webFront = (globalThis as any).webFront;
const theme: Store<string> = createStore('theme', '');
// @webfront/react gives the store of the same @webfront/store.
const same: boolean = reactStore === createStore;

function Panel() {
    return <p>{useStore(theme)} {String(same)}</p>;
}

createRoot(document.body.appendChild(document.createElement('main'))).render(<Panel />);
publishRegions(webFront);
const placed: Promise<WindowPlacement> = windowService().placement();
void Promise.all([placed, preferences().get('theme', 'dark'), mount]);
