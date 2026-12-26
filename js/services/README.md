# @webfront/services

Browser side of the optional WebFront system services (see ADR-020). `wf` provides it: import it by
name, with nothing to install. It is bundled into the application by `wf build`, and embedded by `wf embed`; it is never added
to the core's embedded resources. The C++ counterparts live under `include/webfront/services/`
as the services are delivered.

`selfTest()` returns the package name, which proves the delivery chain. Two services are delivered: the
window of the embedded view, and the preferences (below). The application registers its C++ side before `show()`:

```cpp
#include <webfront/services/window/WindowService.hpp>

webfront::services::Window<decltype(app)> windowService(app);
```

and the page uses it:

```js
import {windowService} from '@webfront/services';

const view = windowService();
if ((await view.features()).includes('menu'))
    await view.setMenu([{label: 'File', items: [{id: 'save', label: 'Save', shortcut: 'CmdOrCtrl+S'}]}], id => save());
await view.setTitle('blink.hex \u2014 My application');
const chosen = await view.contextMenu([{id: 'copy', label: 'Copy'}], event.clientX, event.clientY);
```

A page opened in another browser is rejected with `window.notEmbedded`, and what a toolkit cannot do with
`window.unsupported`; `docs/FRONTENDS.md` of WebFront lists the limits of each engine.

The preferences service keeps what the page wants to find again at the next session in a file of the application,
the same in every frontend and at every port, which `localStorage` is not:

```cpp
#include <webfront/services/preferences/PreferencesService.hpp>

webfront::services::Preferences preferences(app, {.name = "my-application"});
```

```js
import {preferences} from '@webfront/services';

const settings = preferences();
const layout = await settings.get('layout', {columns: [240, 0.6]});
await settings.set('theme', 'dark');
```

A value is anything JSON carries. The file is no place for a secret.

`watch` tells a page what another window, another page or C++ changes, and not what it changes itself:

```js
const stop = settings.watch((key, value) => apply(key, value));  // value is undefined once the key was removed
await stop.ready;  // rejects as every call does; what is read after it misses no change
```

Take the package and the library from the same version of WebFront: the first call of each service asks its C++ side for
the contract it follows, and the console of the page says when it is another one, or when the application has none.

From the repository's wf project, run `wf run services-package` after
`wf install` to generate `build-services-package/webfront-services-0.1.0.tgz` and its SHA-512.
This prepares an npm archive; it does **not** publish it. Install it from a registry carrying
that archive with `wf install @webfront/services@0.1.0`. The repository's test registry packages
these same sources and proves installation without public network access.
