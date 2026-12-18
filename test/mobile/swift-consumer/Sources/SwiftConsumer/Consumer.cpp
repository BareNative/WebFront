// A target of an application that includes the WebFront headers through the Swift Package.
#include "SwiftConsumer.h"

#include <webfront/WebFront.hpp>
#include <webfront/frontend/UIKitHost.hpp>
#include <webfront/frontend/UIKitWKWebView.hpp>

extern "C" unsigned long webfront_swift_consumer_size(void) {
    using App = webfront::BasicWFWithFrontend<webfront::NetProvider, webfront::fs::DefaultFS, webfront::frontend::UIKitWKWebViewFrontend>;
    return sizeof(App) + (webfront::frontend::UIKitWKWebViewFrontend::compiled ? 1UL : 0UL);
}
