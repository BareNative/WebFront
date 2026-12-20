// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-19
//
// WebFront — platform/android
// Role: The WebView of the Android frontend: it hands the engine's resources, messages and navigations to the native session and carries its answers back
// Thread: ui-loop | Alloc: unrestricted
// LLM: host code stays an adapter (ADR-033 point 2): no decoding, no policy, no cache; every decision is the native session's (include/webfront/frontend/AndroidSession.hpp)

package org.webfront.android;

import android.app.Activity;
import android.app.Application;
import android.content.ComponentCallbacks2;
import android.content.Intent;
import android.content.res.Configuration;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.ViewGroup;
import android.webkit.RenderProcessGoneDetail;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import androidx.webkit.JavaScriptReplyProxy;
import androidx.webkit.WebMessageCompat;
import androidx.webkit.WebViewCompat;
import androidx.webkit.WebViewFeature;

import java.io.ByteArrayInputStream;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.HashMap;
import java.util.Map;

/**
 * The page of an application, in a WebView without a server: its resources come from the native session by
 * {@code shouldInterceptRequest}, its bridge goes through one message port that only the main frame of the application's origin is given
 * (ADR-017). The application creates one on its main thread, puts {@link #view()} in its layout and gives it to its native library, whose
 * {@code AndroidWebViewFrontend::attachTo} takes it; {@code show()} then loads the page. The class decides nothing: what the page may
 * receive, which navigation stays and what an answer holds are the native session's.
 */
public final class WebFrontView {
    private final Activity activity;
    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Map<Long, JavaScriptReplyProxy> replies = new HashMap<>();
    private WebView web;
    // Written on the main thread, read by the engine's request threads.
    private volatile long session;
    private long lastHandle;
    // What a replacement of the WebView needs to give the new one what the first had.
    private String portName = "";
    private String startScript = "";
    private String pageOrigin = "";
    private boolean devTools;
    private String lastUrl = "";
    private final Application.ActivityLifecycleCallbacks activityEvents = new ActivityEvents();
    private final ComponentCallbacks2 memoryEvents = new MemoryEvents();

    // What the system did, told to the native observer (AndroidWebViewFrontend::observeLifecycle). The numbers are those of AndroidLifecycle.
    private static final int BACKGROUND = 0, FOREGROUND = 1, MEMORY_WARNING = 2, DESTROYED = 3;

    /** Creates the WebView in {@code activity}; call it on the main thread. The view follows the activity's events until it is destroyed. */
    public WebFrontView(Activity activity) {
        this.activity = activity;
        this.web = new WebView(activity);
        activity.getApplication().registerActivityLifecycleCallbacks(activityEvents);
        activity.getApplication().registerComponentCallbacks(memoryEvents);
    }

    /** The view to put in the layout of the activity. */
    public View view() {
        return web;
    }

    /** Whether the calling thread is the main thread. */
    public boolean isUiThread() {
        return Looper.myLooper() == Looper.getMainLooper();
    }

    /** Ends the session: nothing the page or the application sends reaches the other side any more. */
    public void close() {
        final long id = session;
        if (id != 0) {
            nativeClose(id);
        }
    }

    // ---- called by the native frontend, on the main thread -------------------------------------------------------------

    @SuppressWarnings("unused")
    private void start(long id, String port, String script, String origin, boolean devTools) {
        if (web == null) {
            throw new IllegalStateException("This WebFrontView was destroyed");
        }
        if (!port.isEmpty()
            && (!WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_LISTENER)
                || !WebViewFeature.isFeatureSupported(WebViewFeature.DOCUMENT_START_SCRIPT))) {
            throw new IllegalStateException("The WebView of this device lacks WEB_MESSAGE_LISTENER or DOCUMENT_START_SCRIPT: update the Android System WebView");
        }
        session = id;
        portName = port;
        startScript = script;
        pageOrigin = origin;
        this.devTools = devTools;
        configure(web);
    }

    /** Gives {@code target} what the session needs: settings, client, the one message port and the script that sets the bridge up. */
    private void configure(WebView target) {
        final long id = session;
        WebView.setWebContentsDebuggingEnabled(devTools);
        final WebSettings settings = target.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        settings.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        target.setWebViewClient(new Client());
        if (!portName.isEmpty()) {
            WebViewCompat.addWebMessageListener(target, portName, Collections.singleton(pageOrigin),
                (WebView source, WebMessageCompat message, Uri from, boolean mainFrame, JavaScriptReplyProxy reply) -> {
                    final long handle = ++lastHandle;
                    replies.put(handle, reply);
                    // An ArrayBuffer has no text: the bridge of the page posts strings (DirectBridge), so the native session refuses it.
                    final String text = message.getType() == WebMessageCompat.TYPE_STRING ? message.getData() : "";
                    nativeMessage(id, handle, mainFrame, originOf(from), text == null ? "" : text);
                });
        }
        if (!startScript.isEmpty()) {
            WebViewCompat.addDocumentStartJavaScript(target, startScript, Collections.singleton(pageOrigin));
        }
    }

    @SuppressWarnings("unused")
    private void load(String url) {
        lastUrl = url;
        if (web != null) {
            web.loadUrl(url);
        }
    }

    @SuppressWarnings("unused")
    private void answer(long handle, String text) {
        final JavaScriptReplyProxy reply = replies.remove(handle);
        if (reply == null) {
            return;
        }
        try {
            reply.postMessage(text);
        } catch (RuntimeException gone) {
            // The document that asked is gone: its question has no one to receive the answer.
        }
    }

    @SuppressWarnings("unused")
    private void openExternally(String url) {
        try {
            final Intent intent = new Intent(Intent.ACTION_VIEW, Uri.parse(url));
            intent.addCategory(Intent.CATEGORY_BROWSABLE);
            activity.startActivity(intent);
        } catch (RuntimeException unavailable) {
            // No application handles it: the navigation was refused, and that is all there is to tell.
        }
    }

    @SuppressWarnings("unused")
    private void destroyView() {
        session = 0;
        replies.clear();
        activity.getApplication().unregisterActivityLifecycleCallbacks(activityEvents);
        activity.getApplication().unregisterComponentCallbacks(memoryEvents);
        if (web != null) {
            final WebView gone = web;
            web = null;
            gone.stopLoading();
            gone.setWebViewClient(new WebViewClient());
            if (gone.getParent() instanceof ViewGroup) {
                ((ViewGroup) gone.getParent()).removeView(gone);
            }
            gone.destroy();
        }
    }

    @SuppressWarnings("unused")
    private void postToUi(long token) {
        if (!ui.post(() -> nativeRun(token, true))) {
            nativeRun(token, false);  // the main loop is gone: the work is dropped, never run
        }
    }

    // ---- the engine's callbacks ----------------------------------------------------------------------------------------

    private final class Client extends WebViewClient {
        @Override
        public WebResourceResponse shouldInterceptRequest(WebView source, WebResourceRequest request) {
            final long id = session;
            if (id == 0) {
                return null;
            }
            final Map<String, String> asked = request.getRequestHeaders();
            final String[] fields = new String[asked.size() * 2];
            int index = 0;
            for (Map.Entry<String, String> field : asked.entrySet()) {
                fields[index++] = field.getKey();
                fields[index++] = field.getValue();
            }
            final byte[] answer = nativeResource(id, request.getMethod(), request.getUrl().toString(), fields);
            return answer == null ? null : responseOf(answer, request.getUrl().toString());
        }

        @Override
        public boolean shouldOverrideUrlLoading(WebView source, WebResourceRequest request) {
            final long id = session;
            return id == 0 || !nativeNavigation(id, request.getUrl().toString(), request.isForMainFrame());
        }

        @Override
        public void onPageStarted(WebView source, String url, android.graphics.Bitmap icon) {
            final long id = session;
            if (id != 0) {
                nativeDocumentGone(id);
            }
        }

        @Override
        public boolean onRenderProcessGone(WebView source, RenderProcessGoneDetail detail) {
            final long id = session;
            if (id == 0 || source != web) {
                return true;  // a view that was already replaced or closed: nothing of it is left to tell
            }
            final boolean reload = nativeProcessLost(id, detail.didCrash() ? "the render process crashed" : "the render process was ended by the system");
            // The application stays and the dead view cannot be used again (the engine's contract): it is replaced, after this callback returns.
            ui.post(() -> replaceView(source, reload));
            return true;
        }
    }

    /** Puts a new WebView where {@code dead} was, as the first one was set up, and loads the page again when the application asked for it. */
    private void replaceView(WebView dead, boolean reload) {
        if (web != dead || session == 0) {
            return;
        }
        replies.clear();
        final WebView fresh = new WebView(activity);
        web = fresh;
        configure(fresh);
        if (dead.getParent() instanceof ViewGroup) {
            final ViewGroup parent = (ViewGroup) dead.getParent();
            final int index = parent.indexOfChild(dead);
            final ViewGroup.LayoutParams layout = dead.getLayoutParams();
            parent.removeViewAt(index);
            parent.addView(fresh, index, layout);
        }
        dead.destroy();
        if (reload && !lastUrl.isEmpty()) {
            fresh.loadUrl(lastUrl);
        }
    }

    // ---- the system's events ---------------------------------------------------------------------------------------------

    private void tell(int event) {
        try {
            nativeLifecycle(event);
        } catch (UnsatisfiedLinkError notAttached) {
            // The application has not given this view to its native library yet: nobody listens.
        }
    }

    private final class ActivityEvents implements Application.ActivityLifecycleCallbacks {
        @Override public void onActivityPaused(Activity paused) {
            if (paused == activity && web != null) {
                web.onPause();
            }
        }
        @Override public void onActivityResumed(Activity resumed) {
            if (resumed == activity && web != null) {
                web.onResume();
            }
        }
        @Override public void onActivityStarted(Activity started) {
            if (started == activity) {
                tell(FOREGROUND);
            }
        }
        @Override public void onActivityStopped(Activity stopped) {
            if (stopped == activity) {
                tell(BACKGROUND);
            }
        }
        @Override public void onActivityDestroyed(Activity destroyed) {
            if (destroyed != activity) {
                return;
            }
            // The page goes with its activity (a rotation, the system's recreation, the user's back): its connections fail as lost ones, the
            // application's tasks are its own to stop, and the next activity gives its own view to show() again.
            final long id = session;
            if (id != 0) {
                nativeClose(id);
            } else {
                destroyView();
            }
            tell(DESTROYED);
        }
        @Override public void onActivityCreated(Activity created, Bundle state) { }
        @Override public void onActivitySaveInstanceState(Activity saved, Bundle state) { }
    }

    private final class MemoryEvents implements ComponentCallbacks2 {
        @Override public void onTrimMemory(int level) {
            // The levels that say the system is short of memory: not UI_HIDDEN, which only says that the interface is no longer on screen.
            if (level >= TRIM_MEMORY_RUNNING_LOW && level != TRIM_MEMORY_UI_HIDDEN) {
                tell(MEMORY_WARNING);
            }
        }
        @Override public void onLowMemory() {
            tell(MEMORY_WARNING);
        }
        @Override public void onConfigurationChanged(Configuration configuration) { }
    }

    /** The answer of the native session: a status line, header fields, an empty line, the body (HTTP/1.1 without framing). */
    private static WebResourceResponse responseOf(byte[] answer, String url) {
        int end = 0;
        while (end + 3 < answer.length && !(answer[end] == '\r' && answer[end + 1] == '\n' && answer[end + 2] == '\r' && answer[end + 3] == '\n')) {
            ++end;
        }
        final String[] lines = new String(answer, 0, end, StandardCharsets.ISO_8859_1).split("\r\n");
        final int status = Integer.parseInt(lines[0].split(" ")[1]);
        final Map<String, String> headers = new HashMap<>();
        String mime = "application/octet-stream";
        String charset = null;
        for (int line = 1; line < lines.length; ++line) {
            final int colon = lines[line].indexOf(':');
            if (colon <= 0) {
                continue;
            }
            final String name = lines[line].substring(0, colon).trim();
            final String value = lines[line].substring(colon + 1).trim();
            if (name.equalsIgnoreCase("Content-Type")) {
                final String[] parts = value.split(";");
                mime = parts[0].trim();
                for (int part = 1; part < parts.length; ++part) {
                    final String parameter = parts[part].trim();
                    if (parameter.toLowerCase(java.util.Locale.ROOT).startsWith("charset=")) {
                        charset = parameter.substring(8).trim();
                    }
                }
            } else {
                headers.put(name, value);
            }
        }
        final byte[] body = java.util.Arrays.copyOfRange(answer, Math.min(end + 4, answer.length), answer.length);
        // The engine refuses a redirection as the answer of an interception: the page gets what it says, and a server that redirects is a limit.
        final int given = status >= 300 && status < 400 ? 502 : status;
        return new WebResourceResponse(mime, charset, given, reasonOf(given), headers, new ByteArrayInputStream(body));
    }

    private static String reasonOf(int status) {
        switch (status) {
            case 200: return "OK";
            case 204: return "No Content";
            case 206: return "Partial Content";
            case 304: return "Not Modified";
            case 400: return "Bad Request";
            case 403: return "Forbidden";
            case 404: return "Not Found";
            case 405: return "Method Not Allowed";
            case 416: return "Range Not Satisfiable";
            case 500: return "Internal Server Error";
            case 502: return "Bad Gateway";
            default: return status < 400 ? "OK" : "Error";
        }
    }

    private static String originOf(Uri from) {
        if (from == null || from.getScheme() == null || from.getHost() == null) {
            return "";
        }
        return from.getScheme() + "://" + from.getHost() + (from.getPort() == -1 ? "" : ":" + from.getPort());
    }

    // ---- the native session (include/webfront/frontend/AndroidJni.hpp) -------------------------------------------------

    private static native byte[] nativeResource(long id, String method, String url, String[] headers);
    private static native void nativeMessage(long id, long handle, boolean mainFrame, String origin, String text);
    private static native boolean nativeNavigation(long id, String url, boolean mainFrame);
    private static native void nativeDocumentGone(long id);
    private static native boolean nativeProcessLost(long id, String reason);
    private static native void nativeClose(long id);
    private static native void nativeLifecycle(int event);
    private static native void nativeRun(long token, boolean run);
}
