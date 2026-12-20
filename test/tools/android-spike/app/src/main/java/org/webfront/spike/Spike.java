// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-18
//
// WebFront — tests/tools
// Role: Prototype of the Android frontend (#1081): an Activity with a WebView that loads its page and exchanges messages without a local server.
// Thread: ui-loop | Alloc: unrestricted
// LLM: spike, not an API; the host of #1084 starts from what this measures, never built by the default build

package org.webfront.spike;

import android.app.Activity;
import android.net.Uri;
import android.os.Bundle;
import android.os.Debug;
import android.os.Process;
import android.os.SystemClock;
import android.webkit.ConsoleMessage;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebResourceResponse;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import androidx.webkit.JavaScriptReplyProxy;
import androidx.webkit.WebMessageCompat;
import androidx.webkit.WebViewCompat;
import androidx.webkit.WebViewFeature;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Collections;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;
import java.util.zip.GZIPOutputStream;

/**
 * One Activity, two modes chosen by the intent extra "mode" (adb shell am start -n org.webfront.spike/.Spike --es mode direct):
 *   direct    the page and its resources come from WebViewClient.shouldInterceptRequest on https://appassets.androidplatform.net/app/,
 *             the calls from WebViewCompat.addWebMessageListener; the process listens on no socket;
 *   loopback  the library's own HTTP/WebSocket server on 127.0.0.1 (INTERNET and a clear-text exception) and webFront.cppFunction.
 * The page (spike.html) reports its measures with a message; this class completes them and writes report.json and native-to-js.json
 * in the files directory of the application.
 */
public class Spike extends Activity {
    static {
        System.loadLibrary("spike");
    }

    static native byte[] echoBytes(byte[] bytes);
    static native String echoString(String text);
    static native String startLoopback(String root);

    private static final String ORIGIN = "https://appassets.androidplatform.net";

    private WebView web;
    private String mode = "direct";
    private long createdAt;
    private long navigationAt;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        createdAt = SystemClock.elapsedRealtime();
        final String requested = getIntent().getStringExtra("mode");
        if (requested != null) {
            mode = requested;
        }
        WebView.setWebContentsDebuggingEnabled(true);
        web = new WebView(this);
        web.getSettings().setJavaScriptEnabled(true);
        web.getSettings().setDomStorageEnabled(true);
        web.setWebChromeClient(new WebChromeClient() {
            @Override
            public boolean onConsoleMessage(ConsoleMessage message) {
                if (message.message().startsWith("SPIKE_REPORT ")) {
                    report(message.message().substring("SPIKE_REPORT ".length()));
                }
                return true;
            }
        });
        setContentView(web);
        String address;
        if (mode.equals("direct")) {
            web.setWebViewClient(new WebViewClient() {
                @Override
                public WebResourceResponse shouldInterceptRequest(WebView view, WebResourceRequest request) {
                    return intercept(request);
                }
            });
            installBridge();
            address = ORIGIN + "/app/spike.html";
        } else {
            final File root = new File(getFilesDir(), "www");
            root.mkdirs();
            for (String name : new String[] {"spike.html", "module.js"}) {
                try (InputStream in = getAssets().open(name); FileOutputStream out = new FileOutputStream(new File(root, name))) {
                    out.write(readAll(in));
                } catch (IOException error) {
                    throw new IllegalStateException(error);
                }
            }
            address = "http://127.0.0.1:" + startLoopback(root.getAbsolutePath()) + "/spike.html";
        }
        navigationAt = SystemClock.elapsedRealtime();
        web.loadUrl(address);
    }

    // ---- resources: what the page asks of its origin ----------------------------------------------------------------

    private WebResourceResponse intercept(WebResourceRequest request) {
        final Uri uri = request.getUrl();
        if (!"appassets.androidplatform.net".equals(uri.getHost()) || uri.getPath() == null || !uri.getPath().startsWith("/app/")) {
            return null;
        }
        final String name = uri.getPath().substring("/app/".length());
        try {
            byte[] body;
            String type = "application/octet-stream";
            final Map<String, String> headers = new HashMap<>();
            headers.put("Access-Control-Allow-Origin", ORIGIN);
            switch (name) {
                case "spike.html":
                case "module.js":
                    try (InputStream in = getAssets().open(name)) {
                        body = readAll(in);
                    }
                    type = name.endsWith(".html") ? "text/html" : "text/javascript";
                    break;
                case "blob.bin":
                    body = pattern(4096);
                    break;
                case "down":
                    body = pattern(Integer.parseInt(uri.getQueryParameter("size")));
                    break;
                case "gzip.txt": {
                    final ByteArrayOutputStream packed = new ByteArrayOutputStream();
                    try (GZIPOutputStream zip = new GZIPOutputStream(packed)) {
                        zip.write("decoded-by-the-engine-ok".getBytes(StandardCharsets.UTF_8));
                    }
                    body = packed.toByteArray();
                    type = "text/plain";
                    headers.put("Content-Encoding", "gzip");
                    break;
                }
                case "echo":
                    // shouldInterceptRequest receives no request body: the POST of a page cannot be answered with its own bytes.
                    body = ("method=" + request.getMethod()).getBytes(StandardCharsets.UTF_8);
                    type = "text/plain";
                    break;
                default:
                    return new WebResourceResponse("text/plain", "utf-8", 404, "Not Found", headers, new ByteArrayInputStream(new byte[0]));
            }
            int status = 200;
            String reason = "OK";
            final String range = request.getRequestHeaders().get("Range");
            if (range != null && range.startsWith("bytes=")) {
                final String[] parts = range.substring(6).split("-");
                final int first = Integer.parseInt(parts[0]);
                final int last = parts.length > 1 && !parts[1].isEmpty() ? Integer.parseInt(parts[1]) : body.length - 1;
                headers.put("Content-Range", String.format(Locale.ROOT, "bytes %d-%d/%d", first, last, body.length));
                body = java.util.Arrays.copyOfRange(body, first, last + 1);
                status = 206;
                reason = "Partial Content";
            }
            if (status == 200) {
                headers.put("Accept-Ranges", "bytes");
            }
            return new WebResourceResponse(type, null, status, reason, headers, new ByteArrayInputStream(body));
        } catch (IOException error) {
            return new WebResourceResponse("text/plain", "utf-8", 500, "Error", headers(), new ByteArrayInputStream(new byte[0]));
        }
    }

    // InputStream.readAllBytes and transferTo need API 33; the floor of the library is API 28.
    private static byte[] readAll(InputStream in) throws IOException {
        final ByteArrayOutputStream out = new ByteArrayOutputStream();
        final byte[] chunk = new byte[8192];
        for (int count; (count = in.read(chunk)) > 0; ) {
            out.write(chunk, 0, count);
        }
        return out.toByteArray();
    }

    private static Map<String, String> headers() {
        return new HashMap<>();
    }

    private static byte[] pattern(int size) {
        final byte[] bytes = new byte[size];
        for (int i = 0; i < size; ++i) {
            bytes[i] = (byte) ((i * 31 + 7) & 255);
        }
        return bytes;
    }

    // ---- messages: the bridge of the direct mode ----------------------------------------------------------------------

    private boolean arrayBuffer;

    private void installBridge() {
        if (!WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_LISTENER)) {
            throw new IllegalStateException("WEB_MESSAGE_LISTENER is not supported by this WebView");
        }
        arrayBuffer = WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_ARRAY_BUFFER);
        WebViewCompat.addWebMessageListener(web, "wfBridge", Collections.singleton(ORIGIN),
                (WebView view, WebMessageCompat message, Uri origin, boolean isMainFrame, JavaScriptReplyProxy reply) -> received(message, reply));
    }

    private void received(WebMessageCompat message, JavaScriptReplyProxy reply) {
        if (message.getType() == WebMessageCompat.TYPE_ARRAY_BUFFER) {
            reply.postMessage(echoBytes(message.getArrayBuffer()));
            return;
        }
        final String text = message.getData();
        if (text.startsWith("e")) {
            reply.postMessage(echoString(text));  // the tag is part of the echoed text
        }
    }

    // ---- reports ------------------------------------------------------------------------------------------------------

    private void report(String page) {
        final long now = SystemClock.elapsedRealtime();
        final StringBuilder json = new StringBuilder("{\"mode\":\"" + mode + "\"");
        json.append(",\"api\":").append(android.os.Build.VERSION.SDK_INT);
        json.append(",\"abi\":\"").append(android.os.Build.SUPPORTED_ABIS[0]).append('"');
        json.append(",\"device\":\"").append(android.os.Build.MODEL).append('"');
        final android.content.pm.PackageInfo webview = WebViewCompat.getCurrentWebViewPackage(this);
        json.append(",\"webView\":\"").append(webview == null ? "?" : webview.packageName + " " + webview.versionName).append('"');
        json.append(",\"webMessageListener\":").append(WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_LISTENER));
        json.append(",\"webMessageArrayBuffer\":").append(WebViewFeature.isFeatureSupported(WebViewFeature.WEB_MESSAGE_ARRAY_BUFFER));
        json.append(",\"processStartToCreate_ms\":").append(createdAt - Process.getStartElapsedRealtime());
        json.append(",\"createToNavigation_ms\":").append(navigationAt - createdAt);
        json.append(",\"navigationToReport_ms\":").append(now - navigationAt);
        json.append(",\"uid\":").append(Process.myUid());
        final Debug.MemoryInfo memory = new Debug.MemoryInfo();
        Debug.getMemoryInfo(memory);
        json.append(",\"appPss_kb\":").append(memory.getTotalPss());
        json.append(",\"appRss_kb\":").append(rssKilobytes());
        json.append(",\"apk_bytes\":").append(new File(getApplicationInfo().sourceDir).length());
        json.append(",\"page\":").append(page).append('}');
        write("report.json", json.toString());
        nativeToJs(new int[] {16, 1024, 32768, 262144, 1048576}, 0, new StringBuilder());
    }

    private long rssKilobytes() {
        try {
            for (String line : Files.readAllLines(new File("/proc/self/status").toPath())) {
                if (line.startsWith("VmRSS:")) {
                    return Long.parseLong(line.replaceAll("[^0-9]", ""));
                }
            }
        } catch (IOException ignored) {
        }
        return -1;
    }

    // The C++ -> JavaScript direction: evaluateJavascript of a string of each size, answered by spikeEcho in the page.
    private void nativeToJs(int[] sizes, int index, StringBuilder json) {
        if (index == sizes.length) {
            write("native-to-js.json", "{" + json + "\"mode\":\"" + mode + "\"}");
            return;
        }
        final int size = sizes[index];
        final int count = size <= 1024 ? 200 : size <= 32768 ? 100 : size <= 262144 ? 30 : 10;
        final String payload = new String(new char[size]).replace('\0', 'x');
        final String script = "spikeEcho(\"" + payload + "\")";
        final long[] start = {0};
        final int[] done = {-1};
        final Runnable[] step = {null};
        step[0] = () -> web.evaluateJavascript(script, answer -> {
            if (done[0] == -1) {  // the first call is the warm-up
                done[0] = 0;
                start[0] = System.nanoTime();
            } else {
                ++done[0];
            }
            if (done[0] < count) {
                step[0].run();
                return;
            }
            final double mean = (System.nanoTime() - start[0]) / 1e6 / count;
            json.append("\"").append(size).append("\":{\"mean_ms\":").append(String.format(Locale.ROOT, "%.3f", mean))
                    .append(",\"n\":").append(count).append(",\"answerLength\":").append(answer.length() - 2).append("},");
            nativeToJs(sizes, index + 1, json);
        });
        step[0].run();
    }

    private void write(String name, String content) {
        try {
            final File temporary = new File(getFilesDir(), name + ".tmp");
            Files.write(temporary.toPath(), content.getBytes(StandardCharsets.UTF_8));
            temporary.renameTo(new File(getFilesDir(), name));
        } catch (IOException error) {
            throw new IllegalStateException(error);
        }
    }
}
