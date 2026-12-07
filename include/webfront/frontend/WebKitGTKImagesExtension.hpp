// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-08
//
// WebFront — frontend
// Role: The WebKitGTK web process extension that gives a page the images its host shares (ADR-017).
// Thread: ui-loop | Alloc: unrestricted
// LLM: compiled alone into a module by webfront_add_shared_images(); never include it in an application unit

#pragma once

// This code runs in WebKit's web process. It defines `webfrontSharedImages` in the main document of the application's
// origin only: `available()` says whether the memory arrived, `read(sequence)` copies an image into a Uint8Array, or
// returns null when the memory does not hold that image. One copy is made: an ArrayBuffer over the mapping itself ends the
// web process of WebKitGTK 2.52 ("Disabling Primitive gigacage is forbidden").

#include "SharedImagesLayout.hpp"

#include <cstring>
#include <string>
#include <string_view>

#include <gio/gunixfdlist.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <webkit/webkit-web-process-extension.h>

namespace webfront::images::extension {

struct State {
    std::string          origin;         // "http://127.0.0.1:9002", the only one served
    const unsigned char* mapping   = nullptr;
    std::size_t          slotBytes = 0;  // checked once against the size of the mapping, and not read from it again
    bool                 asked     = false;
};

inline State& state() {
    static State instance;
    return instance;
}

inline const layout::Header* header() {
    return reinterpret_cast<const layout::Header*>(state().mapping);
}

inline void map(int descriptor) {
    struct stat info{};
    if (fstat(descriptor, &info) != 0 || info.st_size < static_cast<off_t>(layout::headerBytes))
        return;
    const auto bytes  = static_cast<std::size_t>(info.st_size);
    void*      mapped = mmap(nullptr, bytes, PROT_READ, MAP_SHARED, descriptor, 0);
    if (mapped == MAP_FAILED)
        return;
    const auto* found = static_cast<const layout::Header*>(mapped);
    if (found->magic != layout::magic || found->version != layout::version || found->slotBytes > (bytes - layout::headerBytes) / layout::slots) {
        munmap(mapped, bytes);
        return;
    }
    state().mapping   = static_cast<const unsigned char*>(mapped);
    state().slotBytes = static_cast<std::size_t>(found->slotBytes);
}

inline void answered(GObject* source, GAsyncResult* result, gpointer) {
    GError* error = nullptr;
    auto*   reply = webkit_web_page_send_message_to_view_finish(WEBKIT_WEB_PAGE(source), result, &error);
    if (!reply) {
        g_clear_error(&error);
        state().asked = false;  // the next document asks again
        return;
    }
    if (auto* list = webkit_user_message_get_fd_list(reply); list && g_unix_fd_list_get_length(list) == 1) {
        const int descriptor = g_unix_fd_list_get(list, 0, nullptr);
        if (descriptor >= 0) {
            if (!state().mapping)
                map(descriptor);
            close(descriptor);
        }
    }
    g_object_unref(reply);
}

inline JSCValue* available(gpointer) {
    return jsc_value_new_boolean(jsc_context_get_current(), state().mapping != nullptr);
}

inline JSCValue* read(double wanted, gpointer) {
    auto* context = jsc_context_get_current();
    if (!state().mapping || !(wanted >= 1 && wanted <= 0xFFFFFFFFu))
        return jsc_value_new_null(context);
    const auto  sequence = static_cast<std::uint32_t>(wanted);
    const auto  index    = sequence % layout::slots;
    const auto& slot     = header()->slot[index];
    const auto  stamp    = std::uint64_t{sequence} * 2;
    if (slot.stamp.load(std::memory_order_acquire) != stamp)
        return jsc_value_new_null(context);
    const auto length = slot.length.load(std::memory_order_relaxed);
    if (length > state().slotBytes)
        return jsc_value_new_null(context);
    auto* array = jsc_value_new_typed_array(context, JSC_TYPED_ARRAY_UINT8, static_cast<gsize>(length));
    if (!array || jsc_context_get_exception(context)) {  // no memory for the copy
        jsc_context_clear_exception(context);
        if (array)
            g_object_unref(array);
        return jsc_value_new_null(context);
    }
    if (length != 0) {
        gsize count = 0;
        void* data  = jsc_value_typed_array_get_data(array, &count);
        if (!data || count != length) {
            g_object_unref(array);
            return jsc_value_new_null(context);
        }
        std::memcpy(data, state().mapping + layout::headerBytes + index * state().slotBytes, length);
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    if (slot.stamp.load(std::memory_order_relaxed) != stamp) {  // rewritten while it was copied
        g_object_unref(array);
        return jsc_value_new_null(context);
    }
    return array;
}

/// The main document, whose effective origin is the application's: a page of that address may have another one (a
/// `sandbox` policy makes it opaque). Read before any script of the page ran, which could not have replaced it.
inline bool serves(WebKitFrame* frame, JSCContext* context) {
    if (!webkit_frame_is_main_frame(frame))
        return false;
    auto* origin = jsc_context_get_value(context, "origin");
    bool  same   = false;
    if (jsc_value_is_string(origin)) {
        char* text = jsc_value_to_string(origin);
        same       = state().origin == text;
        g_free(text);
    }
    g_object_unref(origin);
    return same;
}

inline void windowCleared(WebKitScriptWorld* world, WebKitWebPage* page, WebKitFrame* frame, gpointer) {
    auto* context = webkit_frame_get_js_context_for_script_world(frame, world);
    if (!serves(frame, context)) {
        g_object_unref(context);
        return;
    }
    auto* object = jsc_value_new_object(context, nullptr, nullptr);
    auto* ready  = jsc_value_new_function(context, "available", G_CALLBACK(available), nullptr, nullptr, JSC_TYPE_VALUE, 0, G_TYPE_NONE);
    auto* copy   = jsc_value_new_function(context, "read", G_CALLBACK(read), nullptr, nullptr, JSC_TYPE_VALUE, 1, G_TYPE_DOUBLE);
    jsc_value_object_set_property(object, "available", ready);
    jsc_value_object_set_property(object, "read", copy);
    jsc_context_set_value(context, "webfrontSharedImages", object);
    g_object_unref(copy);
    g_object_unref(ready);
    g_object_unref(object);
    g_object_unref(context);
    if (!state().mapping && !state().asked) {
        state().asked = true;
        webkit_web_page_send_message_to_view(page, webkit_user_message_new(layout::message, nullptr), nullptr, answered, nullptr);
    }
}

inline void initialize(const GVariant* data) {
    auto* variant = const_cast<GVariant*>(data);
    if (!variant || !g_variant_is_of_type(variant, G_VARIANT_TYPE("(ss)")))
        return;
    const char* kind   = nullptr;
    const char* origin = nullptr;
    g_variant_get(variant, "(&s&s)", &kind, &origin);
    // Another version of the host: stay out, the page then uses the bridge.
    if (std::string_view(kind) != layout::settings || !*origin)
        return;
    state().origin = origin;
    g_signal_connect(webkit_script_world_get_default(), "window-object-cleared", G_CALLBACK(windowCleared), nullptr);
}

}  // namespace webfront::images::extension

extern "C" G_MODULE_EXPORT void webkit_web_process_extension_initialize_with_user_data(WebKitWebProcessExtension*, const GVariant* data) {
    webfront::images::extension::initialize(data);
}
