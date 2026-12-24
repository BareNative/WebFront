// Run by serve.sh with osascript: opens a window as discreet as those of the tests and prints "shown" when the window server
// shows it within three seconds, "covered" otherwise (the session is locked, or a full screen application is over it).
ObjC.import("Cocoa");
const application = $.NSApplication.sharedApplication;
application.setActivationPolicy($.NSApplicationActivationPolicyAccessory);
const window = $.NSWindow.alloc.initWithContentRectStyleMaskBackingDefer($.NSMakeRect(60, 60, 320, 200), 0, $.NSBackingStoreBuffered, false);
window.alphaValue = 0.01;
window.ignoresMouseEvents = true;
window.orderFrontRegardless;
let shown = false;
for (let i = 0; i < 30 && !shown; ++i) {
    $.NSRunLoop.currentRunLoop.runUntilDate($.NSDate.dateWithTimeIntervalSinceNow(0.1));
    shown = (Number(window.occlusionState) & 2) !== 0;   // NSWindowOcclusionStateVisible
}
shown ? "shown" : "covered";
