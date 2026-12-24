// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-19
//
// WebFront — frontend
// Role: The only place JNI appears: the WebFrontView of the Java host as the HostPort of a session, and the natives it calls (ADR-017, ADR-033).
// Thread: ui-loop | Alloc: unrestricted
// LLM: no JNI type crosses AndroidSession.hpp nor the application's API; a native never throws and never returns with a Java exception pending

#pragma once

#include "../Platform.hpp"

#if defined(WEBFRONT_EMBED_ANDROID_WEBVIEW) && WEBFRONT_TARGET_ANDROID

    #include "AndroidSession.hpp"

    #include <cstdint>
    #include <functional>
    #include <map>
    #include <memory>
    #include <mutex>
    #include <stdexcept>
    #include <string>
    #include <string_view>
    #include <utility>
    #include <vector>

    #include <jni.h>

namespace webfront::frontend::detail::android::jni {

inline JavaVM* vm = nullptr;
/// The application's WebFrontView (a global reference), given by AndroidWebViewFrontend::attachTo.
inline jobject container = nullptr;

/// A thread this process attached to the JVM is detached when it ends: a native thread that is never detached makes the JVM abort.
struct Attachment {
    bool attachedHere = false;
    ~Attachment() {
        if (attachedHere && vm)
            vm->DetachCurrentThread();
    }
};

/// The environment of the calling thread: a thread of the JVM has one, any other is attached for as long as it lives.
inline JNIEnv* env() {
    thread_local Attachment attachment;
    JNIEnv*                 current = nullptr;
    if (!vm)
        throw std::logic_error("AndroidWebViewFrontend: attachTo(env, view) has not been called");
    if (vm->GetEnv(reinterpret_cast<void**>(&current), JNI_VERSION_1_6) == JNI_OK)
        return current;
    if (vm->AttachCurrentThread(&current, nullptr) != JNI_OK || !current)
        throw std::runtime_error("AndroidWebViewFrontend: cannot attach the thread to the JVM");
    attachment.attachedHere = true;
    return current;
}

/// A Java exception is a failure to report, never a state to carry back: it is described in the log and cleared. True when there was one.
inline bool clearPending(JNIEnv* current) noexcept {
    if (!current->ExceptionCheck())
        return false;
    current->ExceptionDescribe();
    current->ExceptionClear();
    return true;
}

/// A local reference, released when the scope ends: a thread that stays in the JVM for long does not fill its table.
template <typename Ref>
class Local {
public:
    Local(JNIEnv* current, Ref given) noexcept : owner(current), ref(given) { }
    Local(const Local&)            = delete;
    Local& operator=(const Local&) = delete;
    ~Local() {
        if (ref)
            owner->DeleteLocalRef(ref);
    }
    [[nodiscard]] Ref get() const noexcept {
        return ref;
    }
    explicit operator bool() const noexcept {
        return ref != nullptr;
    }

private:
    JNIEnv* owner;
    Ref     ref;
};

/// UTF-8 of a Java string, from its UTF-16 characters: JNI's own UTF-8 is a modified one (U+0000 as two bytes) that the bridge's bytes would not survive.
inline std::string utf8Of(JNIEnv* current, jstring text) {
    if (!text)
        return {};
    const jsize  size  = current->GetStringLength(text);
    const jchar* units = current->GetStringChars(text, nullptr);
    std::string  out;
    out.reserve(static_cast<std::size_t>(size));
    for (jsize index = 0; index < size; ++index) {
        char32_t point = units[index];
        if (point >= 0xD800 && point < 0xDC00 && index + 1 < size && units[index + 1] >= 0xDC00 && units[index + 1] < 0xE000)
            point = 0x10000 + ((point - 0xD800) << 10) + (units[++index] - 0xDC00U);
        else if (point >= 0xD800 && point < 0xE000)
            point = 0xFFFD;
        if (point < 0x80) {
            out.push_back(static_cast<char>(point));
        } else if (point < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (point >> 6)));
            out.push_back(static_cast<char>(0x80 | (point & 0x3F)));
        } else if (point < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (point >> 12)));
            out.push_back(static_cast<char>(0x80 | ((point >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (point & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (point >> 18)));
            out.push_back(static_cast<char>(0x80 | ((point >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((point >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (point & 0x3F)));
        }
    }
    current->ReleaseStringChars(text, units);
    return out;
}

/// A Java string of UTF-8 text (an ill-formed sequence becomes U+FFFD); a local reference the caller releases.
inline jstring javaString(JNIEnv* current, std::string_view utf8) {
    std::vector<jchar> units;
    units.reserve(utf8.size());
    for (std::size_t index = 0; index < utf8.size();) {
        const auto lead  = static_cast<unsigned char>(utf8[index]);
        const int  extra = lead < 0x80 ? 0 : (lead >> 5) == 0x6 ? 1 : (lead >> 4) == 0xE ? 2 : (lead >> 3) == 0x1E ? 3 : -1;
        char32_t   point = extra == 0 ? lead : extra == 1 ? lead & 0x1F : extra == 2 ? lead & 0x0F : lead & 0x07;
        bool       sound = extra >= 0 && index + static_cast<std::size_t>(extra) < utf8.size();
        for (int more = 1; sound && more <= extra; ++more) {
            const auto next = static_cast<unsigned char>(utf8[index + static_cast<std::size_t>(more)]);
            if ((next & 0xC0) != 0x80)
                sound = false;
            else
                point = (point << 6) | (next & 0x3F);
        }
        if (!sound || point > 0x10FFFF || (point >= 0xD800 && point < 0xE000)) {
            units.push_back(0xFFFD);
            ++index;
            continue;
        }
        index += 1 + static_cast<std::size_t>(extra);
        if (point >= 0x10000) {
            point -= 0x10000;
            units.push_back(static_cast<jchar>(0xD800 + (point >> 10)));
            units.push_back(static_cast<jchar>(0xDC00 + (point & 0x3FF)));
        } else {
            units.push_back(static_cast<jchar>(point));
        }
    }
    return current->NewString(units.data(), static_cast<jsize>(units.size()));
}

/// The WebFrontView of the application as the port of a session: every call is made on the interface thread but `runOnInterface`, which
/// any thread may make. The Java view is held by a global reference that the last owner of the host releases, on whatever thread that is.
class JniHost final : public HostPort {
public:
    JniHost(JNIEnv* current, jobject view) : holder(current->NewGlobalRef(view)) {
        if (!holder)
            throw std::runtime_error("AndroidWebViewFrontend: cannot hold the view");
        Local<jclass> cls(current, current->GetObjectClass(holder));
        start         = current->GetMethodID(cls.get(), "start", "(JLjava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Z)V");
        loadUrl       = current->GetMethodID(cls.get(), "load", "(Ljava/lang/String;)V");
        answerMessage = current->GetMethodID(cls.get(), "answer", "(JLjava/lang/String;)V");
        answerBytes   = current->GetMethodID(cls.get(), "answerBytes", "(J[B)V");
        open          = current->GetMethodID(cls.get(), "openExternally", "(Ljava/lang/String;)V");
        destroyView   = current->GetMethodID(cls.get(), "destroyView", "()V");
        post          = current->GetMethodID(cls.get(), "postToUi", "(J)V");
        uiThread      = current->GetMethodID(cls.get(), "isUiThread", "()Z");
        if (clearPending(current) || !start || !loadUrl || !answerMessage || !answerBytes || !open || !destroyView || !post || !uiThread) {
            current->DeleteGlobalRef(holder);
            throw std::runtime_error("AndroidWebViewFrontend: the view is not an org.webfront.android.WebFrontView of this version");
        }
    }
    ~JniHost() override {
        try {
            env()->DeleteGlobalRef(holder);
        } catch (...) { }
    }

    [[nodiscard]] bool onInterfaceThread() const {
        JNIEnv*    current = env();
        const bool yes     = current->CallBooleanMethod(holder, uiThread);
        return !clearPending(current) && yes;
    }

    void begin(std::int64_t id, const std::string& port, const std::string& script, const std::string& binaryScript, bool devTools) {
        JNIEnv*        current = env();
        Local<jstring> name(current, javaString(current, port));
        Local<jstring> code(current, javaString(current, script));
        Local<jstring> binaryCode(current, javaString(current, binaryScript));
        Local<jstring> origin(current, javaString(current, engineOrigin));
        current->CallVoidMethod(holder, start, static_cast<jlong>(id), name.get(), code.get(), binaryCode.get(), origin.get(), static_cast<jboolean>(devTools));
        if (clearPending(current))
            throw std::runtime_error("AndroidWebViewFrontend: the view refused to start (see the log; the WebView may lack the features of the bridge)");
    }

    void runOnInterface(std::function<void()> work) override {
        auto* job = new std::function<void()>(std::move(work));
        try {
            JNIEnv* current = env();
            current->CallVoidMethod(holder, post, static_cast<jlong>(reinterpret_cast<std::intptr_t>(job)));
            if (clearPending(current))
                delete job;
        } catch (...) {
            delete job;
        }
    }
    void load(const std::string& url) override {
        withText(loadUrl, url);
    }
    void answer(std::uint64_t handle, const std::string& text) override {
        JNIEnv*        current = env();
        Local<jstring> value(current, javaString(current, text));
        current->CallVoidMethod(holder, answerMessage, static_cast<jlong>(handle), value.get());
        clearPending(current);
    }
    void answerBinary(std::uint64_t handle, const std::string& frame) override {
        JNIEnv*           current = env();
        Local<jbyteArray> value(current, current->NewByteArray(static_cast<jsize>(frame.size())));
        if (!value.get())
            return;
        current->SetByteArrayRegion(value.get(), 0, static_cast<jsize>(frame.size()), reinterpret_cast<const jbyte*>(frame.data()));
        current->CallVoidMethod(holder, answerBytes, static_cast<jlong>(handle), value.get());
        clearPending(current);
    }
    void openExternally(const std::string& url) override {
        withText(open, url);
    }
    void destroy() override {
        JNIEnv* current = env();
        current->CallVoidMethod(holder, destroyView);
        clearPending(current);
    }

private:
    jobject   holder;
    jmethodID start{}, loadUrl{}, answerMessage{}, answerBytes{}, open{}, destroyView{}, post{}, uiThread{};

    void withText(jmethodID method, const std::string& text) {
        JNIEnv*        current = env();
        Local<jstring> value(current, javaString(current, text));
        current->CallVoidMethod(holder, method, value.get());
        clearPending(current);
    }
};

// ---- the sessions the Java side names by number ------------------------------------------------------------------------------

inline std::mutex                                       registryGuard;
inline std::map<std::int64_t, std::shared_ptr<Session>> registry;
inline std::int64_t                                     lastId = 0;
/// Ends the frontend as its own closeNative() does when `id` names its live session, and does nothing for any other (a view that was
/// replaced by the application's next activity must not close the page of its successor); set by the frontend, called when a
/// WebFrontView asks to close.
inline std::function<void(std::int64_t)> endFrontend;
/// Told what the system did (an AndroidLifecycle as an int), on the main thread; set by AndroidWebViewFrontend::observeLifecycle.
inline std::function<void(int)> lifecycleObserver;

inline std::shared_ptr<Session> find(std::int64_t id) {
    std::scoped_lock lock{registryGuard};
    const auto       found = registry.find(id);
    return found == registry.end() ? nullptr : found->second;
}
inline std::int64_t add(std::shared_ptr<Session> session) {
    std::scoped_lock lock{registryGuard};
    registry.emplace(++lastId, std::move(session));
    return lastId;
}
inline void remove(std::int64_t id) {
    std::scoped_lock lock{registryGuard};
    registry.erase(id);
}

namespace natives {

/// Runs a native: nothing that C++ throws crosses into the JVM, and what it could not do is the Java exception it left, cleared by the caller.
template <typename Result, typename Work>
Result guarded(Result fallback, Work&& work) noexcept {
    try {
        return work();
    } catch (...) {
        return fallback;
    }
}

inline jbyteArray resource(JNIEnv* current, jclass, jlong id, jstring method, jstring url, jobjectArray headers) {
    return guarded<jbyteArray>(nullptr, [&]() -> jbyteArray {
        const auto session = find(id);
        if (!session)
            return nullptr;
        std::vector<std::pair<std::string, std::string>> fields;
        for (jsize index = 0, count = headers ? current->GetArrayLength(headers) : 0; index + 1 < count; index += 2) {
            Local<jstring> name(current, static_cast<jstring>(current->GetObjectArrayElement(headers, index)));
            Local<jstring> value(current, static_cast<jstring>(current->GetObjectArrayElement(headers, index + 1)));
            fields.emplace_back(utf8Of(current, name.get()), utf8Of(current, value.get()));
        }
        const auto answer = session->resource(utf8Of(current, method), utf8Of(current, url), fields);
        if (!answer)
            return nullptr;
        // The answer as HTTP/1.1 without its framing: the Java side reads the status, the fields, then the body.
        std::string wire = "HTTP/1.1 " + std::to_string(answer->status) + " X\r\n";
        for (const auto& [name, value] : answer->headers)
            wire += name + ": " + value + "\r\n";
        wire            += "\r\n" + answer->body;
        jbyteArray bytes = current->NewByteArray(static_cast<jsize>(wire.size()));
        if (!bytes)
            return nullptr;
        current->SetByteArrayRegion(bytes, 0, static_cast<jsize>(wire.size()), reinterpret_cast<const jbyte*>(wire.data()));
        return bytes;
    });
}

inline void message(JNIEnv* current, jclass, jlong id, jlong handle, jboolean mainFrame, jstring origin, jstring text) {
    guarded<int>(0, [&] {
        if (const auto session = find(id))
            session->message(static_cast<std::uint64_t>(handle), mainFrame == JNI_TRUE, utf8Of(current, origin), utf8Of(current, text));
        return 0;
    });
}

inline void messageBinary(JNIEnv* current, jclass, jlong id, jlong handle, jboolean mainFrame, jstring origin, jbyteArray bytes) {
    guarded<int>(0, [&] {
        std::string copy(static_cast<std::size_t>(current->GetArrayLength(bytes)), '\0');
        current->GetByteArrayRegion(bytes, 0, static_cast<jsize>(copy.size()), reinterpret_cast<jbyte*>(copy.data()));
        if (const auto session = find(id))
            session->messageBinary(static_cast<std::uint64_t>(handle), mainFrame == JNI_TRUE, utf8Of(current, origin), copy);
        return 0;
    });
}

inline jboolean navigation(JNIEnv* current, jclass, jlong id, jstring url, jboolean mainFrame) {
    return guarded<jboolean>(JNI_FALSE, [&] {
        const auto session = find(id);
        return session && session->navigation(utf8Of(current, url), mainFrame == JNI_TRUE) == NavigationDecision::allow ? JNI_TRUE : JNI_FALSE;
    });
}

/// The decision of a script dialog: null when the host shows its box, else `0` (dismissed) or `1` (accepted) followed by the text of a prompt.
inline jstring dialog(JNIEnv* current, jclass, jlong id, jint kind, jstring url, jstring message, jstring initial) {
    return guarded<jstring>(nullptr, [&]() -> jstring {
        const auto session = find(id);
        if (!session)
            return javaString(current, "0");
        ScriptDialog asked;
        asked.kind          = kind == 0   ? ScriptDialog::Kind::alert
                              : kind == 1 ? ScriptDialog::Kind::confirm
                              : kind == 2 ? ScriptDialog::Kind::prompt
                                          : ScriptDialog::Kind::beforeUnload;
        asked.message       = utf8Of(current, message);
        asked.defaultText   = utf8Of(current, initial);
        const auto decision = session->dialog(asked, utf8Of(current, url));
        if (decision.show)
            return nullptr;
        return javaString(current, std::string(decision.answer.accepted ? "1" : "0") + decision.answer.text);
    });
}

inline jboolean applicationFrame(JNIEnv* current, jclass, jlong id, jstring url) {
    return guarded<jboolean>(JNI_FALSE, [&] {
        const auto session = find(id);
        return session && session->isApplicationFrame(utf8Of(current, url)) ? JNI_TRUE : JNI_FALSE;
    });
}

inline void documentGone(JNIEnv*, jclass, jlong id) {
    guarded<int>(0, [&] {
        if (const auto session = find(id))
            session->documentGone();
        return 0;
    });
}

inline jboolean processLost(JNIEnv* current, jclass, jlong id, jstring reason) {
    return guarded<jboolean>(JNI_FALSE, [&] {
        const auto session = find(id);
        return session && session->processLost(utf8Of(current, reason)) ? JNI_TRUE : JNI_FALSE;
    });
}

inline void close(JNIEnv*, jclass, jlong id) {
    guarded<int>(0, [&] {
        if (endFrontend)
            endFrontend(static_cast<std::int64_t>(id));
        return 0;
    });
}

inline void lifecycle(JNIEnv*, jclass, jint event) {
    guarded<int>(0, [&] {
        if (lifecycleObserver)
            lifecycleObserver(static_cast<int>(event));
        return 0;
    });
}

/// The work `JniHost::runOnInterface` handed to the interface thread: run once, or dropped when the main loop is gone.
inline void run(JNIEnv*, jclass, jlong token, jboolean go) {
    std::unique_ptr<std::function<void()>> job(reinterpret_cast<std::function<void()>*>(static_cast<std::intptr_t>(token)));
    guarded<int>(0, [&] {
        if (go == JNI_TRUE && job && *job)
            (*job)();
        return 0;
    });
}

}  // namespace natives

/// Records the JVM and gives the Java class its natives. `view` is the application's WebFrontView, on a thread of the JVM.
inline void registerNatives(JNIEnv* current, jobject view) {
    if (current->GetJavaVM(&vm) != JNI_OK)
        throw std::runtime_error("AndroidWebViewFrontend: cannot reach the JavaVM");
    Local<jclass>         cls(current, current->GetObjectClass(view));
    const JNINativeMethod methods[] = {
        {        "nativeResource",                 "(JLjava/lang/String;Ljava/lang/String;[Ljava/lang/String;)[B",         reinterpret_cast<void*>(natives::resource)},
        {         "nativeMessage",                                   "(JJZLjava/lang/String;Ljava/lang/String;)V",          reinterpret_cast<void*>(natives::message)},
        {   "nativeMessageBinary",                                                   "(JJZLjava/lang/String;[B)V",    reinterpret_cast<void*>(natives::messageBinary)},
        {      "nativeNavigation",                                                      "(JLjava/lang/String;Z)Z",       reinterpret_cast<void*>(natives::navigation)},
        {          "nativeDialog", "(JILjava/lang/String;Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;",           reinterpret_cast<void*>(natives::dialog)},
        {"nativeApplicationFrame",                                                       "(JLjava/lang/String;)Z", reinterpret_cast<void*>(natives::applicationFrame)},
        {    "nativeDocumentGone",                                                                         "(J)V",     reinterpret_cast<void*>(natives::documentGone)},
        {     "nativeProcessLost",                                                       "(JLjava/lang/String;)Z",      reinterpret_cast<void*>(natives::processLost)},
        {           "nativeClose",                                                                         "(J)V",            reinterpret_cast<void*>(natives::close)},
        {       "nativeLifecycle",                                                                         "(I)V",        reinterpret_cast<void*>(natives::lifecycle)},
        {             "nativeRun",                                                                        "(JZ)V",              reinterpret_cast<void*>(natives::run)},
    };
    if (current->RegisterNatives(cls.get(), methods, sizeof methods / sizeof methods[0]) != JNI_OK) {
        clearPending(current);
        throw std::runtime_error("AndroidWebViewFrontend: cannot register the natives of org.webfront.android.WebFrontView");
    }
}

}  // namespace webfront::frontend::detail::android::jni

#endif  // defined(WEBFRONT_EMBED_ANDROID_WEBVIEW) && WEBFRONT_TARGET_ANDROID
