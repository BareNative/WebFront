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

An element that also has `data-webfront-region-tag` (its value is yours, possibly empty) is published with its whole box, the
radius of its corners and its opacity, for an engine that draws under it; `pointer-events: none` then keeps it published, as
drawn only. `publishRegions(webFront, {follow: 'animations'})` measures at each frame while a CSS transition or animation
runs, instead of at its end.

Where a scene hole and a page element overlap, the engine's hit test decides, on a grid of samples at most 8 CSS pixels
apart (33 a side at most): a piece of a page element smaller than that, showing between the samples, is not seen. Keep
the holes and the controls apart, or make a floating control a region of its own. Two tagged elements that overlap are
published in the order they are painted; one that takes no pointer keeps its place in the document.
