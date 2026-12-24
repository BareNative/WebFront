// Run by serve.sh with osascript: opens a window as discreet as those of the tests and prints "shown" when the window server
// shows it within three seconds and keeps doing so, "covered" otherwise (the session is locked, or a full screen application is over it).
ObjC.import("Cocoa");
const application = $.NSApplication.sharedApplication;
application.setActivationPolicy($.NSApplicationActivationPolicyAccessory);
application.finishLaunching;
const window = $.NSWindow.alloc.initWithContentRectStyleMaskBackingDefer($.NSMakeRect(60, 60, 320, 200), 1, $.NSBackingStoreBuffered, false);
window.alphaValue = 0.01;
window.ignoresMouseEvents = true;
window.orderFrontRegardless;
const now = () => Number($.NSProcessInfo.processInfo.systemUptime);
const end = now() + 3;
let since = null;   // the window has been visible from then on
while (now() < end && (since === null || now() - since < 0.5)) {
    // The state comes as an event of the application: running the run loop alone never changes it.
    const event = application.nextEventMatchingMaskUntilDateInModeDequeue($.NSUIntegerMax, $.NSDate.dateWithTimeIntervalSinceNow(0.1), $.NSDefaultRunLoopMode, true);
    if (!event.isNil()) application.sendEvent(event);
    application.updateWindows;
    if ((Number(window.occlusionState) & 2) === 0) since = null;   // NSWindowOcclusionStateVisible
    else since ??= now();
}
since !== null && now() - since >= 0.5 ? "shown" : "covered";
