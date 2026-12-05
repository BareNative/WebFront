// wf check: the declarations of @webfront/store, as installed from the registry.
import {createStore, type Store} from '@webfront/store';

const store: Store<[number, string]> = createStore<[number, string]>('typed-store', [0, 'initial']);
store.readable.subscribe(([count]) => count.toFixed());
// @ts-expect-error -- tuple fields retain their types
const wrong: string = store.get()[0];
store.dispose();
