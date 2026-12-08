// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-06
//
// WebFront — tests/web
// Role: Prototype WebKitGTK web process extension exposing a host's shared memory to the page (#769).
// Thread: ui-loop | Alloc: unrestricted
// LLM: measurement prototype only; no origin or frame filtering, never ship it as is

// Loaded by image_stream_bench into the web process: window.wfSharedSlot(slot, length) returns the first bytes of a
// slot of the mapping. The object's name and slot size come from the environment the web process inherits. It needs the
// development sandbox mode: a sandboxed web process does not see the host's shared memory object.

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <webkit/webkit-web-process-extension.h>

namespace {
constexpr int  slots    = 3;
unsigned char* mapping  = nullptr;
std::size_t    slotSize = 0;

// One copy, in the web process, into memory JavaScriptCore allocated. jsc_value_new_array_buffer() over the mapping itself
// would avoid it, but WebKitGTK 2.52 kills the web process when a page receives it ("Disabling Primitive gigacage is
// forbidden"): the negative result recorded in docs/IMAGE_STREAMS.md.
JSCValue* sharedSlot(double slot, double length, gpointer) {
    auto* context = jsc_context_get_current();
    if (!mapping || slot < 0 || slot >= slots || length < 0 || length > static_cast<double>(slotSize))
        return jsc_value_new_null(context);
    const auto bytes = static_cast<std::size_t>(length);
    auto*      array = jsc_value_new_typed_array(context, JSC_TYPED_ARRAY_UINT8, bytes);
    gsize      count = 0;
    void*      data  = jsc_value_typed_array_get_data(array, &count);
    std::memcpy(data, mapping + static_cast<std::size_t>(slot) * slotSize, std::min<std::size_t>(bytes, count));
    return array;
}

void windowCleared(WebKitScriptWorld* world, WebKitWebPage*, WebKitFrame* frame, gpointer) {
    auto* context  = webkit_frame_get_js_context_for_script_world(frame, world);
    auto* function = jsc_value_new_function(context, "wfSharedSlot", G_CALLBACK(sharedSlot), nullptr, nullptr, JSC_TYPE_VALUE, 2, G_TYPE_DOUBLE, G_TYPE_DOUBLE);
    jsc_context_set_value(context, "wfSharedSlot", function);
    g_object_unref(function);
    g_object_unref(context);
}
}  // namespace

extern "C" G_MODULE_EXPORT void webkit_web_process_extension_initialize(WebKitWebProcessExtension*) {
    const char* name = std::getenv("WEBFRONT_BENCH_SHM_NAME");
    const char* size = std::getenv("WEBFRONT_BENCH_SHM_SIZE");
    if (!name || !size)
        return;
    slotSize     = std::strtoull(size, nullptr, 10);
    const int fd = shm_open(name, O_RDONLY, 0600);
    if (fd < 0)
        return;
    auto* mapped = mmap(nullptr, slotSize * slots, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (mapped == MAP_FAILED)
        return;
    mapping = static_cast<unsigned char*>(mapped);
    g_signal_connect(webkit_script_world_get_default(), "window-object-cleared", G_CALLBACK(windowCleared), nullptr);
}
