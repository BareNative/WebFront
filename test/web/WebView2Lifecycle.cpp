// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-10-16
//
// WebFront — tests/web
// Role: Lifecycle cases of the WebView2 frontend: apartment, runtime deadline and failure diagnostics.
// Thread: ui-loop | Alloc: unrestricted
// LLM: Windows only; each case expects a precise diagnostic

#include "../driver/TestFrontend.hpp"
#include <webfront/frontend/ServerOnly.hpp>
#include <webfront/system/NativeFS.hpp>
#include <webfront/utils/Json.hpp>
#include <webfront/WebFront.hpp>

#include <atomic>
#include <chrono>
#include <fstream>
#include <functional>
#include <future>
#include <iostream>
#include <map>
#include <regex>
#include <semaphore>
#include <string>
#include <thread>
#include <tuple>

bool webView2ClosesServer();

namespace {

using TestFS = webfront::fs::Multi<webfront::fs::IndexFS, webfront::fs::NativeDebugFS>;
struct LifecycleOptions {
    static webfront::frontend::WebView2Options get() {
        return {.startupTimeout = webfront::testdriver::webView2StartDelay, .visible = webfront::testdriver::visibleWindows};
    }
};
using App = webfront::BasicWFWithFrontend<webfront::NetProvider, TestFS, webfront::frontend::WebView2FrontendWithOptions<LifecycleOptions>>;

/// A session made by hand has the startup delay of the others.
std::shared_ptr<webfront::frontend::detail::webview2::Session> makeSession() {
    return std::make_shared<webfront::frontend::detail::webview2::Session>(LifecycleOptions::get().startupTimeout);
}

// Dispatch test actions on the same STA as the production message loop.
class Actions {
public:
    std::function<void(UINT)> dispatch;
    std::function<void()>     onFailure;
    std::exception_ptr        failure;
    HWND                      window = nullptr;

    Actions() {
        WNDCLASSW type{};
        type.hInstance     = GetModuleHandleW(nullptr);
        type.lpszClassName = L"WebFront.LifecycleActions";
        type.lpfnWndProc   = windowProcedure;
        if (!RegisterClassW(&type))
            throw std::runtime_error("Cannot register lifecycle actions");
        window = CreateWindowExW(0, type.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, type.hInstance, this);
        if (!window)
            throw std::runtime_error("Cannot create lifecycle actions");
    }
    ~Actions() {
        DestroyWindow(window);
        UnregisterClassW(L"WebFront.LifecycleActions", GetModuleHandleW(nullptr));
    }
    Actions(const Actions&)            = delete;
    Actions& operator=(const Actions&) = delete;

private:
    static LRESULT CALLBACK windowProcedure(HWND handle, UINT message, WPARAM wParam, LPARAM lParam) noexcept {
        if (message == WM_NCCREATE)
            SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lParam)->lpCreateParams));
        auto* self = reinterpret_cast<Actions*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
        if (!self)
            return DefWindowProcW(handle, message, wParam, lParam);
        if (message == WM_APP || message == WM_TIMER) {
            try {
                self->dispatch(message);
            } catch (...) {
                self->failure = std::current_exception();
                if (self->onFailure)
                    self->onFailure();
            }
            return 0;
        }
        return DefWindowProcW(handle, message, wParam, lParam);
    }
};

// The address of a server that listens on a port of its own, which another program of the machine cannot hold.
template <typename ServerType>
std::string origin(const ServerType& server) {
    return "http://127.0.0.1:" + server.port();
}

template <typename ServerType>
std::wstring pageUrl(const ServerType& server, std::string_view page) {
    const auto url = origin(server) + "/" + std::string(page);
    return {url.begin(), url.end()};  // ASCII only
}

void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

void require(bool condition, const std::string& message) {
    if (!condition)
        throw std::runtime_error(message);
}

void failWithMessage(webfront::frontend::detail::webview2::Session& session, const char* message) noexcept {
    try {
        throw std::runtime_error(message);
    } catch (...) {
        session.fail();
    }
}

bool failedNavigationKeptWindowOpen(const webfront::frontend::detail::webview2::Session& session, ICoreWebView2NavigationCompletedEventArgs* args) noexcept {
    BOOL success = TRUE;
    if (FAILED(args->get_IsSuccess(&success)))
        return false;
    if (success)
        return false;
    if (!IsWindow(session.window))
        return false;
    return !session.failure;
}

struct DeferredEnvironment {
    static inline Microsoft::WRL::ComPtr<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler> completion;

    static HRESULT STDAPICALLTYPE create(PCWSTR,
                                         PCWSTR,
                                         ICoreWebView2EnvironmentOptions*,
                                         ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* callback) {
        completion = callback;
        return S_OK;  // The asynchronous creation request is accepted but deliberately never completed.
    }
};

int startupCompletion(bool failed) {
    using namespace webfront::frontend::detail::webview2;
    Apartment apartment;
    auto      session = std::make_shared<Session>();
    // Cover the explicit hidden-window option on this startup-failure probe; ordinary rendered sessions stay visible.
    const bool visible = !failed;
    session->createWindow(visible);
    require(static_cast<bool>(IsWindowVisible(session->window)) == visible, "Window visibility option was ignored");
    session->start(L"unused-profile", DeferredEnvironment::create);
    require(DeferredEnvironment::completion.Get() != nullptr, "Creation request was not started");
    const auto timer = session->startupTimer;
    Actions    actions;
    bool       fallback = false;
    actions.dispatch    = [&](UINT) {
        fallback = true;
        PostQuitMessage(0);
    };
    // Make the old unbounded loop fail quickly instead of hanging this regression test.
    require(SetTimer(actions.window, 1, 100, nullptr) != 0, "Cannot start regression watchdog");
    if (failed) {
        failWithMessage(*session, "original startup failure");
        failWithMessage(*session, "secondary startup failure");
    } else {
        session->close();
    }
    // A killed timer can still have a queued message. Creation deliberately never completes.
    PostThreadMessageW(GetCurrentThreadId(), WM_TIMER, timer, 0);
    PostMessageW(session->window, WM_CLOSE, 0, 0);
    bool threw = false;
    try {
        session->run();
    } catch (const std::exception& error) {
        threw = true;
        require(failed, "Normal closure unexpectedly threw");
        require(std::string_view(error.what()) == "original startup failure", "Startup error was replaced");
    }
    require(threw == failed, "Unexpected startup result");
    require(!fallback, "Closure waited for a creation callback that never arrived");
    require(!session->startupTimer, "Startup timer was not cancelled");
    const std::weak_ptr<Session> weak = session;
    session.reset();
    require(weak.expired(), "A pending creation callback kept the session alive");
    auto completion = std::move(DeferredEnvironment::completion);
    check(completion->Invoke(E_ABORT, nullptr), "late environment callback after session destruction");
    return 0;
}

int firstFramePresentation(bool noFrame) {
    using namespace webfront::frontend::detail::webview2;
    webfront::http::Server<webfront::NetProvider, webfront::fs::NativeDebugFS> server("127.0.0.1", "0", std::filesystem::current_path());
    std::jthread                                                               worker([&](std::stop_token stop) {
        std::stop_callback cleanup(stop, [&] { server.stop(); });
        server.run();
    });
    Apartment                                                                  apartment;
    auto                                                                       session = makeSession();
    session->url           = noFrame ? pageUrl(server, "first-frame.html?no-frame") : pageUrl(server, "first-frame.html");
    session->contentPolicy = webfront::detail::BoundContentPolicy{origin(server), {}};
    webfront::WindowOptions options;
    options.background = "#123456";
    session->createWindow(true, options);
    BYTE alpha = 0;
    require(GetLayeredWindowAttributes(session->window, nullptr, &alpha, nullptr) && alpha == 3, "Window was not initially nearly transparent");
    bool    messageReceived = false;
    bool    observed        = false;
    Actions actions;
    actions.onFailure  = [&] { session->fail(); };
    session->viewReady = [&] {
        Microsoft::WRL::ComPtr<ICoreWebView2Controller2> controller;
        check(session->controller.As(&controller), "querying background controller");
        COREWEBVIEW2_COLOR color{};
        check(controller->get_DefaultBackgroundColor(&color), "reading background color");
        require(color.A == 255 && color.R == 0x12 && color.G == 0x34 && color.B == 0x56, "Background did not reach WebView2");
        EventRegistrationToken token{};
        check(session->view->add_WebMessageReceived(
                  Microsoft::WRL::Callback<ICoreWebView2WebMessageReceivedEventHandler>([&](ICoreWebView2*,
                                                                                            ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                      LPWSTR raw = nullptr;
                      if (SUCCEEDED(args->TryGetWebMessageAsString(&raw)) && raw) {
                          const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> message(raw, CoTaskMemFree);
                          if (std::wstring_view{message.get()} == L"webfront:first-frame")
                              messageReceived = true;
                      }
                      return S_OK;
                  }).Get(),
                  &token),
              "observing first frame");
    };
    actions.dispatch = [&](UINT) {
        BYTE current = 0;
        if (!GetLayeredWindowAttributes(session->window, nullptr, &current, nullptr) || current != 255)
            return;
        if (!noFrame && !messageReceived)
            return;
        require(!noFrame || !messageReceived, "A suppressed frame unexpectedly arrived");
        observed = true;
        KillTimer(actions.window, 1);
        PostMessageW(session->window, WM_CLOSE, 0, 0);
    };
    require(SetTimer(actions.window, 1, 10, nullptr) != 0, "Cannot start presentation observer");
    session->start(userDataFolder());
    session->run();
    if (actions.failure)
        std::rethrow_exception(actions.failure);
    require(observed, "Window was not revealed");
    return 0;
}

/// A controller whose engine refuses the focus, whatever the desktop shows: everything else fails too. It lives on the stack.
struct RefusingController final : ICoreWebView2Controller {
    int asked{0};

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void** object) override {
        *object = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return 1;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        return 1;
    }
    HRESULT STDMETHODCALLTYPE get_IsVisible(BOOL*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE put_IsVisible(BOOL) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE get_Bounds(RECT*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE put_Bounds(RECT) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE get_ZoomFactor(double*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE put_ZoomFactor(double) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE add_ZoomFactorChanged(ICoreWebView2ZoomFactorChangedEventHandler*, EventRegistrationToken*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE remove_ZoomFactorChanged(EventRegistrationToken) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE SetBoundsAndZoomFactor(RECT, double) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON) override {
        ++asked;
        return E_INVALIDARG;
    }
    HRESULT STDMETHODCALLTYPE add_MoveFocusRequested(ICoreWebView2MoveFocusRequestedEventHandler*, EventRegistrationToken*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE remove_MoveFocusRequested(EventRegistrationToken) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE add_GotFocus(ICoreWebView2FocusChangedEventHandler*, EventRegistrationToken*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE remove_GotFocus(EventRegistrationToken) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE add_LostFocus(ICoreWebView2FocusChangedEventHandler*, EventRegistrationToken*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE remove_LostFocus(EventRegistrationToken) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE add_AcceleratorKeyPressed(ICoreWebView2AcceleratorKeyPressedEventHandler*, EventRegistrationToken*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE remove_AcceleratorKeyPressed(EventRegistrationToken) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE get_ParentWindow(HWND*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE put_ParentWindow(HWND) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE NotifyParentWindowPositionChanged() override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE Close() override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE get_CoreWebView2(ICoreWebView2**) override {
        return E_NOTIMPL;
    }
};

// The engine may refuse the focus, as when another window takes the keyboard during the opening: the
// window goes on, and its page is loaded.
int refusedFocus() {
    using namespace webfront::frontend::detail::webview2;
    webfront::http::Server<webfront::NetProvider, webfront::fs::NativeDebugFS> server("127.0.0.1", "0", std::filesystem::current_path());
    std::jthread                                                               worker([&](std::stop_token stop) {
        std::stop_callback cleanup(stop, [&] { server.stop(); });
        server.run();
    });
    Apartment                                                                  apartment;
    auto                                                                       session = makeSession();
    session->url                                                                       = pageUrl(server, "no-bridge.html");
    session->contentPolicy                                                             = webfront::detail::BoundContentPolicy{origin(server), {}};
    session->createWindow(true);
    RefusingController refusing;
    session->viewReady = [&] {
        const auto engine   = session->controller;
        session->controller = &refusing;
        SendMessageW(session->window, WM_SETFOCUS, 0, 0);
        session->controller = engine;
    };
    session->start(userDataFolder());
    session->run();
    require(refusing.asked == 1, "The window did not give its focus to the view");
    return 0;
}

// Windows may refuse the opacity that hides a starting window: the window goes on, and its page is loaded. The refusal is
// Windows' own, to a window that lost its layered style while it was created.
int refusedOpacity() {
    using namespace webfront::frontend::detail::webview2;
    static int stripped = 0;
    struct Hook {
        HHOOK handle = SetWindowsHookExW(
            WH_CALLWNDPROC,
            +[](int code, WPARAM who, LPARAM data) -> LRESULT {
                const auto& sent = *reinterpret_cast<const CWPSTRUCT*>(data);
                if (code == HC_ACTION && sent.message == WM_CREATE) {
                    wchar_t name[64]{};
                    GetClassNameW(sent.hwnd, name, 64);
                    if (std::wstring_view{name}.starts_with(L"WebFront.WebView2.")) {
                        SetWindowLongPtrW(sent.hwnd, GWL_EXSTYLE, GetWindowLongPtrW(sent.hwnd, GWL_EXSTYLE) & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
                        ++stripped;
                    }
                }
                return CallNextHookEx(nullptr, code, who, data);
            },
            nullptr,
            GetCurrentThreadId());
        ~Hook() {
            if (handle)
                UnhookWindowsHookEx(handle);
        }
    } hook;
    require(hook.handle != nullptr, "The case could not watch the creation of the window");
    webfront::http::Server<webfront::NetProvider, webfront::fs::NativeDebugFS> server("127.0.0.1", "0", std::filesystem::current_path());
    std::jthread                                                               worker([&](std::stop_token stop) {
        std::stop_callback cleanup(stop, [&] { server.stop(); });
        server.run();
    });
    Apartment                                                                  apartment;
    auto                                                                       session = makeSession();
    session->url                                                                       = pageUrl(server, "no-bridge.html");
    session->contentPolicy                                                             = webfront::detail::BoundContentPolicy{origin(server), {}};
    session->createWindow(true);
    require(stripped == 1, "The window kept its layered style: nothing was refused");
    bool seen          = false;
    session->viewReady = [&] { seen = IsWindowVisible(session->window) != 0; };
    session->start(userDataFolder());
    session->run();
    require(seen, "The window was not shown");
    return 0;
}

// An environment whose engine creates no view, as one whose profile the browser of an application just closed still uses.
struct RefusingEnvironment final : ICoreWebView2Environment {
    static inline HRESULT answer = S_OK;
    static inline int     asked = 0, refusals = 0;

    /// Refuses `refusals` views with `answer`, then leaves the creation to the engine.
    static HRESULT STDAPICALLTYPE create(PCWSTR                                                      runtime,
                                         PCWSTR                                                      profile,
                                         ICoreWebView2EnvironmentOptions*                            options,
                                         ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler* callback) {
        static RefusingEnvironment refusing;
        if (++asked > refusals)
            return CreateCoreWebView2EnvironmentWithOptions(runtime, profile, options, callback);
        return callback->Invoke(S_OK, &refusing);
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override {
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return 1;
    }
    ULONG STDMETHODCALLTYPE Release() override {
        return 1;
    }
    HRESULT STDMETHODCALLTYPE CreateCoreWebView2Controller(HWND, ICoreWebView2CreateCoreWebView2ControllerCompletedHandler* handler) override {
        return handler->Invoke(answer, nullptr);
    }
    HRESULT STDMETHODCALLTYPE CreateWebResourceResponse(IStream*, int, LPCWSTR, LPCWSTR, ICoreWebView2WebResourceResponse**) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE get_BrowserVersionString(LPWSTR*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE add_NewBrowserVersionAvailable(ICoreWebView2NewBrowserVersionAvailableEventHandler*, EventRegistrationToken*) override {
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE remove_NewBrowserVersionAvailable(EventRegistrationToken) override {
        return E_NOTIMPL;
    }
};

// The engine may refuse the view for a moment: the window asks again, and its page is loaded.
int refusedView() {
    using namespace webfront::frontend::detail::webview2;
    webfront::http::Server<webfront::NetProvider, webfront::fs::NativeDebugFS> server("127.0.0.1", "0", std::filesystem::current_path());
    std::jthread                                                               worker([&](std::stop_token stop) {
        std::stop_callback cleanup(stop, [&] { server.stop(); });
        server.run();
    });
    Apartment                                                                  apartment;
    RefusingEnvironment::answer   = HRESULT_FROM_WIN32(ERROR_BUSY);
    RefusingEnvironment::refusals = 2;
    auto session                  = makeSession();
    session->url                  = pageUrl(server, "no-bridge.html");
    session->contentPolicy        = webfront::detail::BoundContentPolicy{origin(server), {}};
    bool made                     = false;
    session->viewReady            = [&] { made = true; };
    session->createWindow(true);
    session->start(userDataFolder(), RefusingEnvironment::create);
    session->run();
    require(made, "The view was not created once the engine accepted it");
    require(RefusingEnvironment::asked == 3, "The view was not asked again after each refusal");
    return 0;
}

// A view that never comes is reported with the engine's reason: at once when asking again cannot help, else after the last try, or
// at the deadline of the window when the engine says that the profile is busy: its former browser ends when it can.
int refusedViewForGood() {
    using namespace webfront::frontend::detail::webview2;
    Apartment    apartment;
    ViewRefusals refusals;
    require(refusals.retryDelay(HRESULT_FROM_WIN32(ERROR_BUSY)) == 250U, "A busy profile must be asked again soon");
    for (int i = 0; i < 40; ++i)
        require(refusals.retryDelay(HRESULT_FROM_WIN32(ERROR_BUSY)).value_or(9999) <= 2000U,
                "A busy profile must be asked again for as long as the window waits");
    for (const UINT delay : {250U, 500U, 1000U, 2000U, 4000U})
        require(refusals.retryDelay(E_FAIL) == delay, "A busy profile must take nothing from the tries of another failure");
    require(!refusals.retryDelay(E_FAIL), "Another failure must be reported after its last try");
    for (const auto& [answer, asked, reason] : {
             std::tuple{HRESULT_FROM_WIN32(ERROR_INVALID_STATE), 1, "0x8007139F"},
             std::tuple{                                 E_FAIL, 6, "0x80004005"},
             std::tuple{         HRESULT_FROM_WIN32(ERROR_BUSY), 0, "0x800700AA"}
    }) {
        const bool busy               = asked == 0;  // as many times as the deadline allows
        RefusingEnvironment::answer   = answer;
        RefusingEnvironment::asked    = 0;
        RefusingEnvironment::refusals = 100;
        auto session                  = busy ? std::make_shared<Session>(std::chrono::milliseconds{2500}) : makeSession();
        // The tries of a failure that is not a busy profile keep their count and their doubling, from 10 ms and not 250: the delays an
        // application waits are the ones checked above, and waiting them here was 7.75 s of the test.
        if (!busy)
            session->refusals.first = 10;
        session->createWindow(false);
        session->start(L"unused-profile", RefusingEnvironment::create);
        std::string said;
        try {
            session->run();
        } catch (const std::exception& error) {
            said = error.what();
        }
        require(said.find("creating controller") != std::string::npos && said.find(reason) != std::string::npos, "The refusal was not reported");
        if (busy)
            require(said.find("timed out after 2500 milliseconds") != std::string::npos && RefusingEnvironment::asked > 1,
                    "A busy profile must be asked again until the deadline");
        else
            require(RefusingEnvironment::asked == asked, "The view was not asked the expected number of times");
    }
    return 0;
}

// The title the test's file dialog bears, by which its window is found.
constexpr const wchar_t* fileDialogTitle = L"WebFront file dialog test";
bool                     sawFileDialog   = false;

BOOL CALLBACK closeFileDialog(HWND window, LPARAM) {
    wchar_t title[64]{};
    if (IsWindowVisible(window) && GetWindowTextW(window, title, 64) > 0 && std::wstring_view(title) == fileDialogTitle) {
        sawFileDialog = true;
        PostMessageW(window, WM_CLOSE, 0, 0);
        return FALSE;
    }
    return TRUE;
}
void CALLBACK onFileDialogTimer(HWND, UINT, UINT_PTR, DWORD) {
    EnumThreadWindows(GetCurrentThreadId(), closeFileDialog, 0);
}

/// A file dialog asked by C++ is the system's, shown over the window; dismissed, it answers once that nothing was chosen.
int fileDialog(webfront::frontend::FileDialog dialog) {
    using namespace webfront::frontend::detail::webview2;
    Apartment apartment;
    auto      session = std::make_shared<Session>();
    session->createWindow(true);
    require(session->control->features().fileDialogs, "The window does not offer file dialogs");
    sawFileDialog = false;
    // The dialog runs a modal loop, which dispatches this timer: it closes the dialog as its user would.
    const auto timer = SetTimer(nullptr, 0, 200, onFileDialogTimer);
    require(timer != 0, "Cannot start the timer that dismisses the dialog");
    int         answers = 0;
    std::size_t chosen  = 0;
    dialog.title        = "WebFront file dialog test";
    const auto shown    = session->control->showFileDialog(dialog, [&](std::vector<std::filesystem::path> paths) {
        ++answers;
        chosen = paths.size();
    });
    KillTimer(nullptr, timer);
    require(shown.has_value(), "The file dialog was refused");
    require(sawFileDialog, "The system dialog did not open");
    require(answers == 1, "The file dialog did not answer exactly once");
    require(chosen == 0, "A dismissed file dialog chose a file");
    require(IsWindowEnabled(session->window) != 0, "The window stayed disabled after its dialog");
    session->close();
    return 0;
}

int lateNavigationFailure() {
    using namespace webfront::frontend::detail::webview2;
    // Start on allowed HTTP content; about:blank is deliberately outside the content policy.
    webfront::http::Server<webfront::NetProvider, webfront::fs::NativeDebugFS> server("127.0.0.1", "0", std::filesystem::current_path());
    std::jthread                                                               worker([&](std::stop_token stop) {
        std::stop_callback cleanup(stop, [&] { server.stop(); });
        server.run();
    });
    Apartment                                                                  apartment;
    auto                                                                       session = makeSession();
    session->url                                                                       = pageUrl(server, "policy-controls.html");
    // Reach the engine's network-failure path rather than the navigation-policy rejection path.
    session->contentPolicy = webfront::detail::BoundContentPolicy{origin(server), {.navigationAllowedOrigins = {"http://127.0.0.1:0"}}};
    session->createWindow(webfront::testdriver::visibleWindows);
    require(static_cast<bool>(IsWindowVisible(session->window)) == webfront::testdriver::visibleWindows, "Window visibility option was ignored");
    Actions actions;
    actions.onFailure = [&] { session->fail(); };
    bool observed     = false;
    actions.dispatch  = [&](UINT) {
        if (!session->view || session->loadingInitialPage())
            return;
        KillTimer(actions.window, 1);
        EventRegistrationToken token{};
        check(session->view->add_NavigationCompleted(
                  Microsoft::WRL::Callback<ICoreWebView2NavigationCompletedEventHandler>([&](ICoreWebView2*,
                                                                                             ICoreWebView2NavigationCompletedEventArgs* args) -> HRESULT {
                      // Session's production NavigationCompleted handler was registered first.
                      // This observer only checks the real failed-navigation outcome.
                      observed = failedNavigationKeptWindowOpen(*session, args);
                      PostMessageW(session->window, WM_CLOSE, 0, 0);
                      return S_OK;
                  }).Get(),
                  &token),
              "registering regression observer");
        check(session->view->Navigate(L"http://127.0.0.1:0/offline"), "starting later navigation");
    };
    if (!SetTimer(actions.window, 1, 10, nullptr))
        throw std::runtime_error("Cannot start lifecycle actions");
    session->start(userDataFolder());
    session->run();
    if (actions.failure)
        std::rethrow_exception(actions.failure);
    return observed ? 0 : 1;
}

// Exercise the engine's chooser and download paths. DevTools supplies the chooser answer because
// WebView2 exposes no file-dialog callback; DownloadStarting supplies a private destination.
int fileServices(std::string_view mode) {
    using namespace webfront::frontend::detail::webview2;
    const auto folder = std::filesystem::temp_directory_path()
                        / ("webfront-webview2-files-" + std::to_string(GetCurrentProcessId()) + "-"
                           + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    require(std::filesystem::create_directory(folder), "Cannot create private test directory");
    struct Cleanup {
        std::filesystem::path path;
        ~Cleanup() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } cleanup{folder};
    const auto fixture = folder / "fixture.txt";
    std::ofstream(fixture) << "chosen by the test";
    const auto destination = folder / "result.txt";

    webfront::http::Server<webfront::NetProvider, webfront::fs::NativeDebugFS> server("127.0.0.1", "0", std::filesystem::current_path());
    std::jthread                                                               worker([&](std::stop_token stop) {
        std::stop_callback cleanupServer(stop, [&] { server.stop(); });
        server.run();
    });
    Apartment                                                                  apartment;
    auto                                                                       session = makeSession();
    session->url           = mode == "download" ? pageUrl(server, "file-services.html?download") : pageUrl(server, "file-services.html?choose");
    session->contentPolicy = webfront::detail::BoundContentPolicy{origin(server), {}};
    session->createWindow(webfront::testdriver::visibleWindows);
    Actions actions;
    actions.onFailure                                            = [&] { session->fail(); };
    bool                                                   ready = false, interceptRequested = false, clicked = false, asked = false, finished = false;
    Microsoft::WRL::ComPtr<ICoreWebView2DownloadOperation> download;
    Microsoft::WRL::ComPtr<ICoreWebView2DevToolsProtocolEventReceiver> chooser;
    session->viewReady = [&] {
        EventRegistrationToken token{};
        if (mode == "download") {
            Microsoft::WRL::ComPtr<ICoreWebView2_4> view4;
            check(session->view.As(&view4), "querying download support");
            check(view4->add_DownloadStarting(
                      Microsoft::WRL::Callback<ICoreWebView2DownloadStartingEventHandler>([&](ICoreWebView2*,
                                                                                              ICoreWebView2DownloadStartingEventArgs* args) -> HRESULT {
                          try {
                              check(args->get_DownloadOperation(&download), "getting download operation");
                              check(args->put_ResultFilePath(destination.c_str()), "setting download destination");
                              check(args->put_Handled(TRUE), "suppressing download UI");
                          } catch (...) {
                              session->fail();
                          }
                          return S_OK;
                      }).Get(),
                      &token),
                  "registering download handler");
            ready = true;
            return;
        }
        check(session->view->GetDevToolsProtocolEventReceiver(L"Page.fileChooserOpened", &chooser), "getting chooser event");
        check(chooser->add_DevToolsProtocolEventReceived(
                  Microsoft::WRL::Callback<ICoreWebView2DevToolsProtocolEventReceivedEventHandler>(
                      [&](ICoreWebView2*, ICoreWebView2DevToolsProtocolEventReceivedEventArgs* args) -> HRESULT {
                          try {
                              LPWSTR raw = nullptr;
                              check(args->get_ParameterObjectAsJson(&raw), "reading chooser event");
                              const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> json(raw, CoTaskMemFree);
                              std::wcmatch                                             match;
                              require(std::regex_search(json.get(), match, std::wregex(L"\\\"backendNodeId\\\"\\s*:\\s*(\\d+)")),
                                      "Chooser event has no input node");
                              asked = true;
                              if (mode == "cancel")
                                  return S_OK;  // The interception was configured to cancel and emit the page's cancel event.
                              const auto files      = webfront::json::quote(utf8(fixture.c_str()));
                              const auto parameters = utf16("{\"backendNodeId\":" + utf8(match[1].str()) + ",\"files\":[" + files + "]}");
                              check(session->view->CallDevToolsProtocolMethod(L"DOM.setFileInputFiles", parameters.c_str(), nullptr), "answering chooser");
                          } catch (...) {
                              session->fail();
                          }
                          return S_OK;
                      })
                      .Get(),
                  &token),
              "registering chooser handler");
    };
    auto deadline    = std::chrono::steady_clock::now() + std::chrono::seconds{30};
    actions.dispatch = [&](UINT) {
        if (!session->view)
            deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};  // the start has a delay of its own
        if (std::chrono::steady_clock::now() >= deadline)
            throw std::runtime_error("File service scenario timed out: ready=" + std::to_string(ready) + " clicked=" + std::to_string(clicked)
                                     + " asked=" + std::to_string(asked) + " loading=" + std::to_string(session->loadingInitialPage()));
        if (!session->view || session->loadingInitialPage())
            return;
        if (mode != "download" && !interceptRequested) {
            interceptRequested = true;
            check(session->view->CallDevToolsProtocolMethod(L"Page.enable", L"{}", nullptr), "enabling page events");
            const auto parameters = mode == "cancel" ? L"{\"enabled\":true,\"cancel\":true}" : L"{\"enabled\":true}";
            check(session->view->CallDevToolsProtocolMethod(
                      L"Page.setInterceptFileChooserDialog",
                      parameters,
                      Microsoft::WRL::Callback<ICoreWebView2CallDevToolsProtocolMethodCompletedHandler>([&](HRESULT result, LPCWSTR) -> HRESULT {
                          try {
                              check(result, "enabling chooser interception");
                              ready = true;
                          } catch (...) {
                              session->fail();
                          }
                          return S_OK;
                      }).Get()),
                  "enabling chooser interception");
        }
        if (!ready)
            return;
        if (mode == "download") {
            if (!download)
                return;
            COREWEBVIEW2_DOWNLOAD_STATE state{};
            check(download->get_State(&state), "reading download state");
            require(state != COREWEBVIEW2_DOWNLOAD_STATE_INTERRUPTED, "Download was interrupted");
            finished = state == COREWEBVIEW2_DOWNLOAD_STATE_COMPLETED;
        } else {
            if (!clicked) {
                clicked = true;
                check(session->view->CallDevToolsProtocolMethod(L"Runtime.evaluate",
                                                                L"{\"expression\":\"document.getElementById('picker').click()\",\"userGesture\":true}",
                                                                nullptr),
                      "opening chooser");
            }
            LPWSTR raw = nullptr;
            check(session->view->get_DocumentTitle(&raw), "reading page result");
            const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> title(raw, CoTaskMemFree);
            finished = asked && std::wstring_view(title.get()) == (mode == "choose" ? L"picked:chosen by the test" : L"cancelled");
        }
        if (finished)
            PostMessageW(session->window, WM_CLOSE, 0, 0);
    };
    require(SetTimer(actions.window, 1, 20, nullptr) != 0, "Cannot start file service watchdog");
    session->start(userDataFolder());
    session->run();
    if (actions.failure)
        std::rethrow_exception(actions.failure);
    require(finished, "File service did not finish");
    if (mode == "download") {
        std::ifstream stream(destination, std::ios::binary);
        require(std::string(std::istreambuf_iterator<char>(stream), {}) == "downloaded by WebFront", "Wrong downloaded content");
    }
    return 0;
}

// alert, confirm and prompt reach the injection point and their answers reach the page (issue #452).
int scriptDialogs() {
    using namespace webfront::frontend::detail::webview2;
    webfront::http::Server<webfront::NetProvider, webfront::fs::NativeDebugFS> server("127.0.0.1", "0", std::filesystem::current_path());
    std::jthread                                                               worker([&](std::stop_token stop) {
        std::stop_callback cleanupServer(stop, [&] { server.stop(); });
        server.run();
    });
    Apartment                                                                  apartment;
    auto                                                                       session = makeSession();
    session->url                                                                       = pageUrl(server, "script-dialogs.html");
    session->contentPolicy                                                             = webfront::detail::BoundContentPolicy{origin(server), {}};
    std::vector<std::string> seen;
    session->answerScriptDialog = [&](const webfront::frontend::ScriptDialog& dialog) {
        using Kind = webfront::frontend::ScriptDialog::Kind;
        seen.push_back(std::to_string(static_cast<int>(dialog.kind)) + ":" + dialog.message + ":" + dialog.defaultText);
        if (dialog.kind == Kind::prompt)
            return dialog.message == "name?" ? webfront::frontend::ScriptDialogAnswer{true, "typed"} : webfront::frontend::ScriptDialogAnswer{};
        return webfront::frontend::ScriptDialogAnswer{true, {}};
    };
    session->createWindow(webfront::testdriver::visibleWindows);
    Actions actions;
    actions.onFailure = [&] { session->fail(); };
    std::wstring title;
    auto         deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};
    actions.dispatch      = [&](UINT) {
        if (!session->view) {
            deadline = std::chrono::steady_clock::now() + std::chrono::seconds{30};  // the start has a delay of its own
            return;
        }
        if (std::chrono::steady_clock::now() >= deadline)
            throw std::runtime_error("Script dialog scenario timed out");
        LPWSTR raw = nullptr;
        check(session->view->get_DocumentTitle(&raw), "reading page result");
        const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> current(raw, CoTaskMemFree);
        title = current.get();
        if (title.starts_with(L"answers:"))
            PostMessageW(session->window, WM_CLOSE, 0, 0);
    };
    require(SetTimer(actions.window, 1, 20, nullptr) != 0, "Cannot start script dialog watchdog");
    session->start(userDataFolder());
    session->run();
    if (actions.failure)
        std::rethrow_exception(actions.failure);
    require(title == L"answers:true|typed|null", "Unexpected answers from the script dialogs");
    const std::vector<std::string> expected{"0:hello:", "1:sure?:", "2:name?:default", "2:cancelled?:x"};
    require(seen == expected, "The injection did not see the expected dialogs");
    return 0;
}

int rejectMta() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return 1;
    bool rejected = false;
    try {
        webfront::testdriver::TestFrontend<webfront::frontend::WebView2Frontend>::open("0", "index.html");
    } catch (const std::exception& error) {
        rejected = std::string_view(error.what()).find("STA") != std::string_view::npos;
    }
    CoUninitialize();
    return rejected ? 0 : 1;
}

class SlowPageFS {
public:
    static inline std::atomic<bool>          waiting{false};
    static inline std::counting_semaphore<2> release{0};
    explicit SlowPageFS(std::filesystem::path root) : source(std::move(root)) { }
    std::optional<webfront::fs::File> open(std::filesystem::path file) {
        if (file.relative_path() == "slow-resource.js") {
            waiting = true;
            require(release.try_acquire_for(std::chrono::seconds{10}), "The slow-resource fixture was never released");
        }
        return source.open(file);
    }

private:
    webfront::fs::NativeDebugFS source;
};

int runtimeReadyBeforePageLoad() {
    using namespace webfront::frontend::detail::webview2;
    webfront::http::Server<webfront::NetProvider, SlowPageFS> server("127.0.0.1", "0", std::filesystem::current_path());
    std::jthread                                              worker([&](std::stop_token stop) {
        std::stop_callback cleanup(stop, [&] {
            SlowPageFS::release.release();
            server.stop();
        });
        server.run();
    });
    Apartment                                                 apartment;
    auto                                                      session = makeSession();
    session->url                                                      = pageUrl(server, "slow-page.html");
    session->contentPolicy                                            = webfront::detail::BoundContentPolicy{origin(server), {}};
    session->createWindow(webfront::testdriver::visibleWindows);
    require(static_cast<bool>(IsWindowVisible(session->window)) == webfront::testdriver::visibleWindows, "Window visibility option was ignored");
    const auto oldTimer = session->startupTimer;
    Actions    actions;
    bool       observed      = false;
    bool       closeObserved = false;
    actions.onFailure        = [&] { session->fail(); };
    actions.dispatch         = [&](UINT) {
        if (!SlowPageFS::waiting)
            return;
        KillTimer(actions.window, 1);
        require(session->loadingInitialPage(), "The fixture must still be loading its first page");
        require(!session->startupTimer, "Runtime watchdog still covers page loading");
        EventRegistrationToken token{};
        // The session turns the page's window.close() into a host message (Chromium may ignore the native request).
        check(session->view->add_WebMessageReceived(
                  Microsoft::WRL::Callback<ICoreWebView2WebMessageReceivedEventHandler>([&](ICoreWebView2*,
                                                                                            ICoreWebView2WebMessageReceivedEventArgs* args) -> HRESULT {
                      LPWSTR raw = nullptr;
                      if (SUCCEEDED(args->TryGetWebMessageAsString(&raw)) && raw) {
                          const std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> message(raw, CoTaskMemFree);
                          if (std::wstring_view{message.get()} == Session::windowCloseMessage())
                              closeObserved = true;
                      }
                      return S_OK;
                  }).Get(),
                  &token),
              "observing slow-page closure");
        observed = true;
        PostThreadMessageW(GetCurrentThreadId(), WM_TIMER, oldTimer, 0);
        SlowPageFS::release.release();
    };
    require(SetTimer(actions.window, 1, 10, nullptr) != 0, "Cannot start page-loading observer");
    session->start(userDataFolder());
    session->run();
    require(observed, "The slow page was not observed before navigation completed");
    require(closeObserved, "The initial page did not request normal closure");
    return 0;
}

// A secondary window keeps the startup delay the application configured (90 s in LifecycleOptions), not the 30 s default
// of the options its call builds (#646).
int secondaryStartupTimeout() {
    App               app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
    std::atomic<bool> showReturned{false};
    std::string       failure;
    std::thread       host([&] {
        try {
            const auto executor = app.uiExecutor();
            for (int attempt = 0; attempt < 4000 && !executor.available(); ++attempt)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            constexpr std::string_view page = "second-window.html?name=editor";
            app.openSecondaryWindow(page);
            std::chrono::milliseconds timeout{};
            webfront::frontend::invokeOnUIThread(executor, [&] {
                auto&      windows = webfront::frontend::detail::webview2::Windows::instance();
                const auto found   = windows.secondary.find(std::string(page));
                if (found != windows.secondary.end())
                    timeout = found->second->startupTimeout();
            });
            require(timeout == LifecycleOptions::get().startupTimeout, "The secondary window did not keep the configured startup timeout");
        } catch (const std::exception& error) {
            failure = error.what();
        }
        // Repeated until show() returns: a request made before the window exists reaches nothing.
        while (!showReturned) {
            app.requestClose();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
    });
    {
        struct Join {
            std::atomic<bool>& showReturned;
            std::thread&       host;
            ~Join() {
                showReturned = true;
                host.join();
            }
        } join{showReturned, host};
        app.show("second-window.html");
    }
    if (!failure.empty())
        throw std::runtime_error(failure);
    return 0;
}

int expectOpenFailure(std::string_view port, std::string_view diagnostic) {
    try {
        webfront::testdriver::TestFrontend<webfront::frontend::WebView2Frontend>::open(port, "index.html");
    } catch (const std::exception& error) {
        return std::string_view(error.what()).find(diagnostic) != std::string_view::npos ? 0 : 1;
    }
    return 1;
}

/// A machine without the Evergreen runtime (#1359): found by initialize(), before the server starts.
int missingRuntime() {
    SetEnvironmentVariableW(L"WEBVIEW2_BROWSER_EXECUTABLE_FOLDER", L"C:\\WebFront-runtime-does-not-exist");
    using webfront::frontend::WebView2Frontend;
    const auto refused = [](auto&& operation) {
        try {
            operation();
        } catch (const std::exception& error) {
            return std::string_view(error.what()).find("Evergreen Runtime") != std::string_view::npos;
        }
        return false;
    };
    require(refused([] { WebView2Frontend::initialize(); }), "initialize() does not report the missing runtime");
    require(expectOpenFailure("0", "Evergreen Runtime") == 0, "open() does not report the missing runtime");

    using Either = webfront::frontend::NativeOrBrowserFrontendFor<WebView2Frontend, webfront::frontend::ServerOnlyFrontend>;
    Either::initialize();
    require(!Either::usesNativeWindow(), "NativeOrBrowserFrontendFor does not fall back");

    App app{
        webfront::WebFrontConfig{.port = "0", .deferFrontend = true}
    };
    require(refused([&] { app.show("no-bridge.html"); }), "show() does not report the missing runtime");
    std::promise<void> served;
    std::jthread       server([&] { app.run(); });
    const bool         posted  = app.post([&] { served.set_value(); });
    const bool         serving = posted && served.get_future().wait_for(std::chrono::seconds(10)) == std::future_status::ready;
    app.stop();
    require(serving, "The application does not serve without its window");
    return 0;
}

class EarlyNativeClose {
public:
    bool closeSent = false;

    explicit EarlyNativeClose(bool enabled) {
        if (!enabled)
            return;
        current = this;
        hook    = SetWindowsHookExW(WH_CBT, onWindowEvent, nullptr, GetCurrentThreadId());
        require(hook != nullptr, "Cannot observe native window creation");
    }
    ~EarlyNativeClose() {
        if (hook)
            UnhookWindowsHookEx(hook);
        current = nullptr;
    }

private:
    HHOOK                                        hook    = nullptr;
    static inline thread_local EarlyNativeClose* current = nullptr;

    static LRESULT CALLBACK onWindowEvent(int code, WPARAM wParam, LPARAM lParam) {
        if (code == HCBT_CREATEWND && current) {
            const auto window = reinterpret_cast<HWND>(wParam);
            wchar_t    name[80]{};
            GetClassNameW(window, name, 80);
            if (std::wstring_view(name).starts_with(L"WebFront.WebView2."))
                current->closeSent = PostMessageW(window, WM_CLOSE, 0, 0) != FALSE;
        }
        return CallNextHookEx(nullptr, code, wParam, lParam);
    }
};

// Empty when the thread holds no STA of ours; otherwise the apartment found, for the failure message.
std::string remainingApartment() {
    APTTYPE          apartment{};
    APTTYPEQUALIFIER qualifier{};
    const auto       result = CoGetApartmentType(&apartment, &qualifier);
    if (result == CO_E_NOTINITIALIZED)
        return {};
    if (result != S_OK)
        return "CoGetApartmentType failed, HRESULT " + std::to_string(static_cast<unsigned long>(result));
    // WebView2 workers may retain a process-wide implicit MTA, but our STA must be released.
    if (apartment == APTTYPE_MTA && qualifier == APTTYPEQUALIFIER_IMPLICIT_MTA)
        return {};
    return "apartment type " + std::to_string(static_cast<int>(apartment)) + ", qualifier " + std::to_string(static_cast<int>(qualifier));
}

// The apartment is checked only for a page that ran to its end (#638): a page that closes its window on a load failure can
// close it while the runtime still starts, which leaves the runtime's own COM initialization on the thread (#564).
int showTwice(std::string_view page, bool earlyClose = false, bool checksApartment = true) {
    // Repeated show() checks that WM_QUIT cannot poison the next loop.
    for (int iteration = 0; iteration < 2; ++iteration) {
        App               app(webfront::WebFrontConfig{.documentRoot = std::filesystem::current_path()});
        std::atomic<bool> connected = false;
        app.onUIStarted([&](App::UI) { connected = true; });
        EarlyNativeClose closer(earlyClose);
        app.show(page);
        if (earlyClose)
            require(closer.closeSent, "Native close was not sent during window creation");
        require(!connected, "Unexpected bridge connection");
        // Closing while the runtime starts can leave the runtime's own COM initialization on the thread (#564): the frontend
        // answers for its apartment (unit test of Apartment) and, here, for a session that ran to its end.
        if (!earlyClose && checksApartment) {
            const auto left = remainingApartment();
            require(left.empty(),
                    "STA COM initialization was not released: " + left + " (page " + std::string(page) + ", iteration " + std::to_string(iteration) + ")");
        }
    }
    return 0;
}

int run(std::string_view mode) {
    if (!webView2ClosesServer())
        return 1;
    const std::map<std::string_view, std::function<int()>> cases{
        {              "first-frame", [] { return firstFramePresentation(false); }                                     },
        {          "present-timeout",                                       [] { return firstFramePresentation(true); }},
        {         "file-dialog-open",
         [] {
             return fileDialog({
                 .kind      = webfront::frontend::FileDialog::Kind::openMany,
                 .filters   = {                                                                                   {"Firmware", {"hex", "elf"}},                                                                         {"Trace", {"vcd"}}},
                                                                         .directory = std::filesystem::temp_directory_path()});
                                                                         }                                                                                                                       },
        {         "file-dialog-save",
         [] {
         return fileDialog({.kind          = webfront::frontend::FileDialog::Kind::save,
         .filters       = {{"Trace", {"vcd"}}},
         .directory     = std::filesystem::temp_directory_path(),
         .suggestedName = "trace.vcd"});
         }},
        {       "file-dialog-folder", [] { return fileDialog({.kind = webfront::frontend::FileDialog::Kind::folder}); }                                                                                                           },
        {              "file-choose",                                             [] { return fileServices("choose"); }},
        {              "file-cancel",                                             [] { return fileServices("cancel"); }                          },
        {           "script-dialogs",                                                                     scriptDialogs},
        {            "file-download",                                           [] { return fileServices("download"); }                          },
        {            "runtime-ready",                                                        runtimeReadyBeforePageLoad},
        {   "closed-startup-timeout",                                           [] { return startupCompletion(false); }                          },
        {   "failed-startup-timeout",                                            [] { return startupCompletion(true); }},
        {  "late-navigation-failure",                                                             lateNavigationFailure                          },
        {"secondary-startup-timeout",                                                           secondaryStartupTimeout},
        {                      "mta",                                                                         rejectMta                          },
        {          "missing-runtime",                                                                    missingRuntime},
        {            "refused-focus",                                                                      refusedFocus                          },
        {          "refused-opacity",                                                                    refusedOpacity},
        {             "refused-view",                                                                       refusedView                          },
        {    "refused-view-for-good",                                                                refusedViewForGood},
        {            "repeated-show",
         [] {
         showTwice("rejected-ready.html", false, false);
         showTwice("encoded path %23.html?x=1#example", false, false);
         return showTwice("no-bridge.html");
         }                          },
        {    "navigation-diagnostic",                        [] { return expectOpenFailure("0", "navigation failed"); }                                                                                 },
        {       "native-early-close",                                  [] { return showTwice("no-bridge.html", true); }},
    };
    const auto test = cases.find(mode);
    return test == cases.end() ? 1 : test->second();
}

}  // namespace

int main(int argc, char** argv) {
    try {
        return argc == 2 ? run(argv[1]) : 1;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
