# Accessibility

A WebFront interface is a web page, so what assistive technologies see comes from the engine and from your markup.
WebFront does not make a page accessible by itself.

## Checking a page in `wf test`

[axe-core](https://github.com/dequelabs/axe-core) (MPL-2.0) checks the rules of WCAG 2.1 A and AA that a program can
decide. Install it as a dependency of the project and run it from a spec:

```sh
wf install axe-core@4.10.3
```

```js
import axe from 'axe-core';

it('has no accessibility violation', async () => {
    const report = await axe.run(document, {runOnly: {type: 'tag', values: ['wcag2a', 'wcag2aa', 'wcag21a', 'wcag21aa']}});
    expect(report.violations.map(rule => rule.id)).toEqual([]);
});
```

For a page in a frame, run `frame.contentWindow.eval(axe.source)` and call the frame's `axe.run`, as
`test/web/suite/specs/accessibility-specs.mjs` does. A passing run is **not** a WCAG conformance statement: such checks
find only a part of the problems, and say nothing of the order of focus, the sense of a label or a keyboard trap.

## What the browser suite checks

| Interface | Automated check |
| --- | --- |
| Forms and tables generated from C++ descriptions ([forms](FORMS.md)) | no violation |
| Embedded fallback page | no violation |
| Developer terminal, inspectors | not checked |
| `app` and `life` starters | not checked |
| React and DOM island examples | not checked |

## What stays with the application

- **Keyboard:** every action reachable with Tab, Enter and Space; use `button`, `a` and form controls rather than
  clickable `div`s; keep the focus visible.
- **Names:** every control has a label or `aria-label`. A page that changes without a reload announces what matters in an
  `aria-live` region.
- **Contrast:** 4.5:1 for text, 3:1 for large text and for the borders of controls.
- **DOM islands driven from C++** ([DOM](DOM.md)): the roles and names are the elements and attributes your C++ creates.
  Create a `button` with text or `aria-label`, and update a live region rather than replacing it.

## Engines and assistive technologies

| Frontend | Platform interface of the engine | Measured with WebFront |
| --- | --- | --- |
| WebView2 | UI Automation | no |
| WKWebView | NSAccessibility | no |
| WebKitGTK | AT-SPI | no |
| CEF | the platform's; CEF turns accessibility on when a client asks | no |
| System browser | the browser's own | no |

These are what the engines document, not results obtained here: try your application with the screen reader of each
platform you ship.
