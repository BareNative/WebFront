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
import android.app.AlertDialog;
import android.app.Application;
import android.content.ActivityNotFoundException;
import android.content.ComponentCallbacks2;
import android.content.DialogInterface;
import android.content.Intent;
import android.content.res.Configuration;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.webkit.GeolocationPermissions;
import android.webkit.JsPromptResult;
import android.webkit.JsResult;
import android.webkit.PermissionRequest;
import android.webkit.RenderProcessGoneDetail;
import android.webkit.URLUtil;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.Toast;

import androidx.webkit.JavaScriptReplyProxy;
import androidx.webkit.WebMessageCompat;
import androidx.webkit.WebViewCompat;
import androidx.webkit.WebViewFeature;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.List;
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
    // The WebView sits in a container of its own: the container takes the padding that keeps the page clear of the system bars (a WebView
    // ignores its own), and it is the one view the application puts in its layout, whatever happens to the WebView inside it.
    private final FrameLayout container;
    private WebView web;
    // Written on the main thread, read by the engine's request threads.
    private volatile long session;
    private long lastHandle;
    // What a replacement of the WebView needs to give the new one what the first had.
    private String portName = "";
    private String startScript = "";
    private boolean binary;
    private String pageOrigin = "";
    private boolean devTools;
    private String lastUrl = "";
    private boolean fitSystemBars = true;
    private boolean transparent;
    // What waits for the user: the boxes of the page's dialogs and the file chooser, answered as dismissed when the view goes first.
    private final List<Box> boxes = new ArrayList<>();
    private ValueCallback<Uri[]> chooser;
    private final Application.ActivityLifecycleCallbacks activityEvents = new ActivityEvents();
    private final ComponentCallbacks2 memoryEvents = new MemoryEvents();

    // What the system did, told to the native observer (AndroidWebViewFrontend::observeLifecycle). The numbers are those of AndroidLifecycle.
    private static final String TAG = "WebFront";
    /** The request code of the file chooser: the activity gives its result to {@link #onActivityResult}. */
    public static final int REQUEST_FILE_CHOOSER = 0x5746;
    // The kinds of script dialog, as AndroidJni.hpp numbers them.
    private static final int ALERT = 0, CONFIRM = 1, PROMPT = 2, BEFORE_UNLOAD = 3;
    private static final int BACKGROUND = 0, FOREGROUND = 1, MEMORY_WARNING = 2, DESTROYED = 3;

    /** Creates the WebView in {@code activity}; call it on the main thread. The view follows the activity's events until it is destroyed. */
    public WebFrontView(Activity activity) {
        this.activity = activity;
        this.container = new FrameLayout(activity);
        this.web = new WebView(activity);
        container.addView(web, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        container.setOnApplyWindowInsetsListener(this::fitInsets);
        activity.getApplication().registerActivityLifecycleCallbacks(activityEvents);
        activity.getApplication().registerComponentCallbacks(memoryEvents);
    }

    /** The view to put in the layout of the activity. */
    public View view() {
        return container;
    }

    /** The WebView inside it, or null once the view was destroyed: for what the application alone decides (a debugging page, its own settings). It is replaced when its render process is lost. */
    public WebView webView() {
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

    /**
     * The back button or gesture: the page's history first. Returns whether the page went back; when it did not, there is no history left and
     * the decision (leave, ask, do something else) is the application's. Call it from {@code onBackPressed} or an {@code OnBackPressedCallback}.
     */
    public boolean goBack() {
        if (web != null && web.canGoBack()) {
            web.goBack();
            return true;
        }
        return false;
    }

    /**
     * Whether the view keeps clear of the system bars and the keyboard (the default): the page then never sits under them. Edge to edge
     * (false) leaves the whole window to the page, which keeps its content clear with {@code env(safe-area-inset-*)} where the engine gives them.
     */
    public void setFitSystemBars(boolean fit) {
        fitSystemBars = fit;
        container.requestApplyInsets();
    }

    /**
     * Whether what is behind the view shows through the page where the page draws nothing (false by default): a native scene, or the activity's
     * own background. The page also needs a transparent background of its own. Kept when the WebView is replaced.
     */
    public void setTransparent(boolean through) {
        transparent = through;
        if (web != null) {
            web.setBackgroundColor(through ? Color.TRANSPARENT : Color.WHITE);
        }
    }

    /**
     * The result of the file chooser's activity: the application forwards its {@code onActivityResult} here. Returns whether the request was
     * the chooser's. An activity that does not forward it leaves the chooser cancelled when it resumes.
     */
    public boolean onActivityResult(int request, int result, Intent data) {
        if (request != REQUEST_FILE_CHOOSER) {
            return false;
        }
        final ValueCallback<Uri[]> waiting = chooser;
        chooser = null;
        if (waiting != null) {
            waiting.onReceiveValue(WebChromeClient.FileChooserParams.parseResult(result, data));
        }
        return true;
    }

    /** Where the page's downloads are saved: the application's own directory of downloads, which needs no permission. */
    public File downloadDirectory() {
        final File directory = activity.getExternalFilesDir(Environment.DIRECTORY_DOWNLOADS);
        return directory != null ? directory : new File(activity.getFilesDir(), "downloads");
    }

    // ---- called by the native frontend, on the main thread -------------------------------------------------------------

    @SuppressWarnings("unused")
    private void start(long id, String port, String script, String binaryScript, String origin, boolean devTools) {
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
        // Bytes cross as bytes where the WebView carries ArrayBuffers (several times faster from 256 KiB, ADR-017), as strings elsewhere.
        binary = !port.isEmpty() && WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_ARRAY_BUFFER);
        startScript = binary ? binaryScript : script;
        Log.i(TAG, "Bridge transport: " + (binary ? "binary" : "string"));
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
        if (transparent) {
            target.setBackgroundColor(Color.TRANSPARENT);
        }
        settings.setDomStorageEnabled(true);
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        settings.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        target.setWebViewClient(new Client());
        target.setWebChromeClient(new Chrome());
        target.setDownloadListener(this::download);
        if (!portName.isEmpty()) {
            WebViewCompat.addWebMessageListener(target, portName, Collections.singleton(pageOrigin),
                (WebView source, WebMessageCompat message, Uri from, boolean mainFrame, JavaScriptReplyProxy reply) -> {
                    final long handle = ++lastHandle;
                    replies.put(handle, reply);
                    if (message.getType() == WebMessageCompat.TYPE_ARRAY_BUFFER) {
                        final byte[] bytes = message.getArrayBuffer();
                        nativeMessageBinary(id, handle, mainFrame, originOf(from), bytes == null ? new byte[0] : bytes);
                        return;
                    }
                    // Anything else has no text: the bridge of the page posts strings or ArrayBuffers, so the native session refuses it.
                    final String text = message.getType() == WebMessageCompat.TYPE_STRING ? message.getData() : "";
                    nativeMessage(id, handle, mainFrame, originOf(from), text == null ? "" : text);
                });
        }
        if (!startScript.isEmpty()) {
            WebViewCompat.addDocumentStartJavaScript(target, startScript, Collections.singleton(pageOrigin));
        }
        container.requestApplyInsets();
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
    private void answerBytes(long handle, byte[] frame) {
        final JavaScriptReplyProxy reply = replies.remove(handle);
        if (reply == null) {
            return;
        }
        try {
            reply.postMessage(frame);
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
        dismissBoxes();
        activity.getApplication().unregisterActivityLifecycleCallbacks(activityEvents);
        activity.getApplication().unregisterComponentCallbacks(memoryEvents);
        if (web != null) {
            final WebView gone = web;
            web = null;
            gone.stopLoading();
            gone.setWebViewClient(new WebViewClient());
            gone.setWebChromeClient(null);
            gone.setDownloadListener(null);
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
            String range = null;
            for (Map.Entry<String, String> field : asked.entrySet()) {
                fields[index++] = field.getKey();
                fields[index++] = field.getValue();
                if (field.getKey().equalsIgnoreCase("Range")) {
                    range = field.getValue();
                }
            }
            final byte[] answer = nativeResource(id, request.getMethod(), request.getUrl().toString(), fields);
            return answer == null ? null : responseOf(answer, range);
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

    // ---- what a page expects of a browser ---------------------------------------------------------------------------------

    /** A box on screen and what it answers when the view goes first. */
    private final class Box {
        private final Runnable dismissed;
        private AlertDialog dialog;
        private boolean answered;

        Box(Runnable dismissed) {
            this.dismissed = dismissed;
        }

        /** Runs {@code answer} once: the first of the buttons, the box's cancellation and the view's closing wins. */
        boolean settle(Runnable answer) {
            if (answered) {
                return false;
            }
            answered = true;
            boxes.remove(this);
            answer.run();
            return true;
        }

        void dismiss() {
            if (settle(dismissed) && dialog != null) {
                dialog.dismiss();
            }
        }
    }

    private void dismissBoxes() {
        for (Box box : new ArrayList<>(boxes)) {
            box.dismiss();
        }
        cancelChooser();
    }

    private void cancelChooser() {
        final ValueCallback<Uri[]> waiting = chooser;
        chooser = null;
        if (waiting != null) {
            waiting.onReceiveValue(null);
        }
    }

    /**
     * The page's dialog: the native session decides whether the frame may have one and whether the application answers in place of a box; only
     * what is left is shown here, as a system dialog of the activity.
     */
    private void scriptDialog(int kind, String url, String message, String initial, JsResult result) {
        final JsPromptResult prompt = result instanceof JsPromptResult ? (JsPromptResult) result : null;
        final Runnable dismissed = result::cancel;
        final long id = session;
        final String decided = id == 0 ? "0" : nativeDialog(id, kind, url, message, initial);
        if (decided != null) {
            if (decided.startsWith("1")) {
                if (prompt != null) {
                    prompt.confirm(decided.substring(1));
                } else {
                    result.confirm();
                }
            } else {
                result.cancel();
            }
            return;
        }
        if (activity.isFinishing() || activity.isDestroyed()) {
            result.cancel();
            return;
        }
        final Box box = new Box(dismissed);
        final EditText field = prompt == null ? null : new EditText(activity);
        if (field != null) {
            field.setText(initial);
        }
        final AlertDialog.Builder builder = new AlertDialog.Builder(activity).setMessage(message);
        if (field != null) {
            builder.setView(field);
        }
        builder.setPositiveButton(android.R.string.ok, (DialogInterface shown, int button) -> box.settle(() -> {
            if (prompt != null) {
                prompt.confirm(field.getText().toString());
            } else {
                result.confirm();
            }
        }));
        if (kind != ALERT) {
            builder.setNegativeButton(android.R.string.cancel, (DialogInterface shown, int button) -> box.settle(dismissed));
        }
        builder.setOnCancelListener((DialogInterface shown) -> box.settle(dismissed));
        box.dialog = builder.create();
        boxes.add(box);
        box.dialog.show();
    }

    private final class Chrome extends WebChromeClient {
        @Override
        public boolean onJsAlert(WebView source, String url, String message, JsResult result) {
            scriptDialog(ALERT, url, message, "", result);
            return true;
        }

        @Override
        public boolean onJsConfirm(WebView source, String url, String message, JsResult result) {
            scriptDialog(CONFIRM, url, message, "", result);
            return true;
        }

        @Override
        public boolean onJsPrompt(WebView source, String url, String message, String initial, JsPromptResult result) {
            scriptDialog(PROMPT, url, message, initial == null ? "" : initial, result);
            return true;
        }

        @Override
        public boolean onJsBeforeUnload(WebView source, String url, String message, JsResult result) {
            scriptDialog(BEFORE_UNLOAD, url, message, "", result);
            return true;
        }

        @Override
        public boolean onShowFileChooser(WebView source, ValueCallback<Uri[]> callback, FileChooserParams params) {
            final long id = session;
            if (chooser != null) {
                callback.onReceiveValue(null);  // one chooser at a time: the second request is cancelled, the first still waits for its picker
                return true;
            }
            // The engine does not say which frame asked: the page of the view is checked, so a frame that the application's own page embeds can
            // ask too (docs/ANDROID.md). The user chooses the file in the system's own picker.
            if (id == 0 || !nativeApplicationFrame(id, String.valueOf(source.getUrl()))) {
                callback.onReceiveValue(null);
                return true;
            }
            chooser = callback;
            try {
                activity.startActivityForResult(params.createIntent(), REQUEST_FILE_CHOOSER);
            } catch (ActivityNotFoundException none) {
                Log.w(TAG, "No application offers to choose files: the page's chooser is cancelled");
                cancelChooser();
            }
            return true;
        }

        // The device's camera, microphone and position are not the application's to give: a page is refused, and its own promise says so.
        @Override
        public void onPermissionRequest(PermissionRequest request) {
            Log.w(TAG, "A page asked for a permission of the device (" + java.util.Arrays.toString(request.getResources()) + "): refused");
            request.deny();
        }

        @Override
        public void onGeolocationPermissionsShowPrompt(String origin, GeolocationPermissions.Callback callback) {
            Log.w(TAG, "A page asked for the device's position: refused");
            callback.invoke(origin, false, false);
        }
    }

    /** A download of the application's own resource is saved in {@link #downloadDirectory()}; what the view cannot read (a blob, another origin) is refused and said. */
    private void download(String url, String agent, String disposition, String mime, long length) {
        final long id = session;
        if (id == 0 || !url.startsWith(pageOrigin + "/") || !nativeApplicationFrame(id, url)) {
            Log.w(TAG, "A download the view cannot read was refused: " + (url.startsWith("blob:") ? "blob" : url.split(":")[0]));
            Toast.makeText(activity, "This download is not supported", Toast.LENGTH_SHORT).show();
            return;
        }
        final String name = URLUtil.guessFileName(url, disposition, mime);
        new Thread(() -> {
            String told;
            try {
                final byte[] answer = nativeResource(id, "GET", url, new String[0]);
                final WebResourceResponse response = answer == null ? null : responseOf(answer, null);
                if (response == null || response.getStatusCode() != 200) {
                    throw new IOException("the application answered " + (response == null ? "nothing" : response.getStatusCode()));
                }
                final File directory = downloadDirectory();
                directory.mkdirs();
                // createNewFile reserves the name atomically: two downloads of one name never write the same file.
                File target = new File(directory, name);
                for (int copy = 1; !target.createNewFile(); ++copy) {
                    target = new File(directory, copy + "-" + name);
                }
                try (InputStream in = response.getData(); FileOutputStream out = new FileOutputStream(target)) {
                    final byte[] chunk = new byte[8192];
                    for (int count; (count = in.read(chunk)) > 0; ) {
                        out.write(chunk, 0, count);
                    }
                }
                told = "Saved " + target.getName();
                Log.i(TAG, "Download saved: " + target.getAbsolutePath());
            } catch (IOException | RuntimeException failed) {
                told = "Download failed";
                Log.w(TAG, "Download failed: " + failed);
            }
            final String message = told;
            ui.post(() -> Toast.makeText(activity, message, Toast.LENGTH_SHORT).show());
        }, "WebFront download").start();
    }

    /** Keeps the view clear of the system bars and the keyboard, unless the application asked for edge to edge. */
    /** What the page leaves free on each side of the view under these insets: left, top, right, bottom, in pixels. */
    @SuppressWarnings("deprecation")
    int[] marginsFor(WindowInsets insets) {
        if (!fitSystemBars) {
            return new int[4];
        }
        if (Build.VERSION.SDK_INT >= 30) {
            final android.graphics.Insets bars = insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.ime());
            return new int[] {bars.left, bars.top, bars.right, bars.bottom};
        }
        return new int[] {insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(), insets.getSystemWindowInsetRight(), insets.getSystemWindowInsetBottom()};
    }

    private WindowInsets fitInsets(View target, WindowInsets insets) {
        if (!fitSystemBars) {
            target.setPadding(0, 0, 0, 0);
            return insets;
        }
        final int[] margins = marginsFor(insets);
        target.setPadding(margins[0], margins[1], margins[2], margins[3]);
        return Build.VERSION.SDK_INT >= 30 ? WindowInsets.CONSUMED : insets.consumeSystemWindowInsets();
    }

    /** Puts a new WebView where {@code dead} was, as the first one was set up, and loads the page again when the application asked for it. */
    private void replaceView(WebView dead, boolean reload) {
        if (web != dead || session == 0) {
            return;
        }
        replies.clear();
        dismissBoxes();  // the dead document's questions have no one to answer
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
            if (resumed == activity) {
                cancelChooser();  // the result comes before the resume: a chooser still waiting was never forwarded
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
    private static WebResourceResponse responseOf(byte[] answer, String range) {
        int end = 0;
        while (end + 3 < answer.length && !(answer[end] == '\r' && answer[end + 1] == '\n' && answer[end + 2] == '\r' && answer[end + 3] == '\n')) {
            ++end;
        }
        final String[] lines = new String(answer, 0, end, StandardCharsets.ISO_8859_1).split("\r\n");
        final int status = Integer.parseInt(lines[0].split(" ")[1]);
        final Map<String, String> headers = new HashMap<>();
        String mime = "application/octet-stream";
        String charset = null;
        int length = -1;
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
            } else if (name.equalsIgnoreCase("Content-Length")) {
                length = (int) Math.min(Integer.MAX_VALUE, Long.parseLong(value));  // of a HEAD answer only: the engine writes the field itself, from the size of the stream
            } else {
                headers.put(name, value);
            }
        }
        final byte[] body = java.util.Arrays.copyOfRange(answer, Math.min(end + 4, answer.length), answer.length);
        // The engine refuses a redirection as the answer of an interception: the page gets what it says, and a server that redirects is a limit.
        final int given = status >= 300 && status < 400 ? 502 : status;
        return new WebResourceResponse(mime, charset, given, reasonOf(given), headers, new InterceptedBody(body, range, length));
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
    private static native void nativeMessageBinary(long id, long handle, boolean mainFrame, String origin, byte[] bytes);
    private static native boolean nativeNavigation(long id, String url, boolean mainFrame);
    private static native String nativeDialog(long id, int kind, String url, String message, String initial);
    private static native boolean nativeApplicationFrame(long id, String url);
    private static native void nativeDocumentGone(long id);
    private static native boolean nativeProcessLost(long id, String reason);
    private static native void nativeClose(long id);
    private static native void nativeLifecycle(int event);
    private static native void nativeRun(long token, boolean run);
}
