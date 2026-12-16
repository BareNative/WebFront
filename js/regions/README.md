# @webfront/regions

For a page drawn over a native scene (`InputRouting::regions`, see the native rendering guide of WebFront): tells the host
which parts of the page are its own, so that it gives every other contact to the scene without asking the page.

```js
import {publishRegions} from '@webfront/regions';

publishRegions(webFront);
```

```html
<nav data-webfront-region>…controls, the page's…</nav>
<div data-webfront-region="scene">…a hole over the scene inside a panel…</div>
<dialog>…shown with showModal(), it takes the whole view…</dialog>
```

The host is `webfront::graphics::RegionChannel`. Until the page has published, and whenever its description is stale, the
page receives everything: relay the scene's gestures from the page too.

Scrolling, resizing, zooming and DOM changes publish again, at most once per frame. A change no event announces, such as a
script animating a transform, needs `refresh()`.
