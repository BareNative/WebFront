// An interface without a UI library: C++ owns the state and sends snapshots, the page renders each change.
//
// webfront-store.mjs and webfront-store.d.mts beside this file are the files of @webfront/store, copied into the starter.
// Any UI library can consume the store: see docs/STORE.md of WebFront.
//
// The C++ side, in your application:
//
//   #include <webfront/components/store/Store.hpp>
//   using UI       = webfront::NativeApp::UI;
//   using Snapshot = std::tuple<std::uint32_t, std::string>;
//   std::map<webfront::WebLinkId, webfront::store::Store<UI, Snapshot>> stores;     // one store per browser
//   app.cppFunction("app.count", [&](UI ui) {
//       auto& status = stores.try_emplace(ui.id(), ui, "status").first->second;
//       for (std::uint32_t i = 1; i <= 1000; ++i) status.set({i, "Counted by C++"});      // one message, not 1000
//   });
//   auto closed = app.subscribeUIClosed([&](UI ui) { stores.erase(ui.id()); });           // retain this subscription
import './style.css';
import {createStore} from './webfront-store.mjs';

// The bridge to the C++ application. A call always returns a Promise: await it or handle its rejection.
declare const webFront: {ready: Promise<void>; cppFunction(name: string): (...values: unknown[]) => Promise<unknown>};

function element<K extends keyof HTMLElementTagNameMap>(tag: K, id: string, text = '') {
    const node = document.createElement(tag);
    node.id = id;  // explicit ids let `inspect`, `click` and `fill` (automation through MCP) and your specs name the elements
    node.textContent = text;
    return node;
}

// Install the store before asking C++ to send: "status" is the name C++ gives it. A C++ tuple arrives as an array.
type Snapshot = [count: number, text: string];
const status = createStore<Snapshot>('status', [0, 'Nothing yet']);

const count = element('button', 'count', 'Count in C++');
const value = element('output', 'value');
const failure = element('p', 'failure');
failure.setAttribute('role', 'alert');
document.getElementById('root')!.append(element('h1', 'title', 'Your application'), count, value, failure);

const render = ([n, text]: Snapshot) => { value.textContent = `${n}: ${text}`; };
status.readable.subscribe(render);  // at once, then after each change

count.addEventListener('click', async () => {
    failure.textContent = '';
    try {
        await webFront.ready;
        await webFront.cppFunction('app.count')();
    } catch (error) {
        failure.textContent = `app.count failed: ${error instanceof Error ? error.message : error}. Register it with app.cppFunction("app.count", ...) in C++.`;
    }
});
