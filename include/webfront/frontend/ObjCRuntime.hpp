// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — frontend
// Role: The Objective-C runtime calls that the WebKit frontends share (macOS AppKit, iOS UIKit), without a .mm file.
// Thread: ui-loop | Alloc: unrestricted
// LLM: extracted from WKWebView.hpp without change of behaviour; Apple platforms only

#pragma once

#include "../Platform.hpp"

#if defined(__APPLE__)

    #include <stdexcept>
    #include <string>
    #include <string_view>

    #include <objc/message.h>
    #include <objc/runtime.h>

namespace webfront::frontend::detail::objc {

// Use the public Objective-C runtime from C++: no .mm translation unit, ARC, or Cocoa Objective-C headers.
template <typename Result = id, typename... Args>
Result send(id object, const char* selector, Args... args) {
    return reinterpret_cast<Result (*)(id, SEL, Args...)>(objc_msgSend)(object, sel_registerName(selector), args...);
}

inline id type(const char* name) {
    auto result = reinterpret_cast<id>(objc_getClass(name));
    if (!result)
        throw std::runtime_error(std::string("Objective-C: unavailable class ") + name);
    return result;
}

/// Owns one reference (release in the destructor).
class Object {
public:
    explicit Object(id value = nullptr) : value(value) { }
    Object(const Object&)            = delete;
    Object& operator=(const Object&) = delete;
    ~Object() {
        send<void>(value, "release");
    }
    id get() const {
        return value;
    }

private:
    id value;
};

/// A new NSString holding `value` (UTF-8); the caller owns it.
inline id text(std::string_view value) {
    return send(send(type("NSString"), "alloc"), "initWithBytes:length:encoding:", value.data(), value.size(), 4UL);
}

inline std::string utf8(id value) {
    const auto bytes = send<const char*>(value, "UTF8String");
    return bytes ? bytes : "";
}

template <typename Function>
void addMethod(Class cls, const char* selector, Function function, const char* signature) {
    if (!class_addMethod(cls, sel_registerName(selector), reinterpret_cast<IMP>(function), signature))
        throw std::runtime_error(std::string("Objective-C: cannot register ") + selector);
}

}  // namespace webfront::frontend::detail::objc

#endif
