# @webfront/services

Browser side of the optional WebFront system services (see ADR-020). It is installed with
`wf`, bundled into the application by `wf build`, and embedded by `wf embed`; it is never added
to the core's embedded resources. The C++ counterparts will live under `include/webfront/services/`
as the services are delivered.

`selfTest()` returns the package name, which proves the delivery chain. One service is delivered, the
window of the embedded view. The application registers its C++ side before `show()`:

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

From the repository's wf project, run `wf run services-package` after
`wf install` to generate `build-services-package/webfront-services-0.1.0.tgz` and its SHA-512.
This prepares an npm archive; it does **not** publish it. Install it from a registry carrying
that archive with `wf install @webfront/services@0.1.0`. The repository's test registry packages
these same sources and proves installation without public network access.
