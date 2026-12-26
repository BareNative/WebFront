// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — examples
// Role: The interface drawn over the scene by the composition example and by the overlay it is compared with.
// Thread: worker-safe | Alloc: unrestricted
// LLM: one page for both, so that a comparison changes the path only; the checks of InterfaceComposition.cpp read its places and colours

#pragma once

namespace nativerender {

// A transparent page: an opaque block, a half-transparent one, and nothing elsewhere. The checks of the composition example read these places.
inline constexpr const char* interfacePage = R"html(<!DOCTYPE html><html><head><style>
html,body{margin:0;background:transparent;overflow:hidden;font:16px sans-serif;color:#000}
.block{position:absolute;left:24px;width:160px;height:72px;line-height:72px;text-align:center}
#solid{top:24px;background:#10c080}
#veil{top:112px;background:rgba(255,255,255,0.5)}
#spinner{position:absolute;left:24px;top:200px;width:40px;height:40px;background:#f0a020;animation:turn 1s linear infinite}
@keyframes turn{to{transform:rotate(1turn)}}
#list{position:absolute;left:24px;top:260px;width:160px;height:28px}
</style></head><body><div id="solid" class="block">interface</div><div id="veil" class="block">half</div>
<select id="list"><option>one</option><option>two</option><option>three</option></select>
<input id="field" style="position:absolute;left:24px;top:310px;width:220px"><input id="other" style="position:absolute;left:24px;top:350px;width:220px">
<script src="WebFront.js"></script><script>
if (location.hash === '#animated') document.body.insertAdjacentHTML('beforeend', '<div id="spinner"></div>');
window.ui = { focus: id => document.getElementById(id).focus(), refocus: () => document.activeElement.dispatchEvent(new FocusEvent('focus')), block: ms => { webFront.cppFunction('ui.blocking')(); setTimeout(() => { const end = Date.now() + Number(ms); while (Date.now() < end) {} }, 50); } };
let pressed = 0;
addEventListener('keydown', () => { document.getElementById('solid').style.background = ++pressed % 2 ? '#c04010' : '#10c080'; });
for (const id of ['field', 'other']) {
    const input = document.getElementById(id);
    input.addEventListener('focus', () => { const box = input.getBoundingClientRect(); webFront.cppFunction('ui.field')(id, box.left, box.top, box.height); });
    input.addEventListener('blur', () => { if (document.activeElement !== input) webFront.cppFunction('ui.field')('', 0, 0, 0); });
    input.addEventListener('input', () => webFront.cppFunction('ui.typed')(id, input.value));
}
webFront.ready.then(() => webFront.cppFunction('ui.ready')());
</script></body></html>)html";

}  // namespace nativerender
