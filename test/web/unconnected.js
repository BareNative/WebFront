// After WebFront.js, in a page that tells its host what it saw: without a first connection the bridge carries no word of it, and the case
// waited for its watchdog, 105 s later, without a reason (#1295). The host reads this request (reportUnconnected, FrontendLifecycle.cpp).
webFront.ready.catch(error => fetch("/lifecycle/unconnected/" + encodeURIComponent(error.message)).catch(() => {}));
