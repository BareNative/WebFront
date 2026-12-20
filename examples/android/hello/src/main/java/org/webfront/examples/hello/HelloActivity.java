// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-20
//
// WebFront — examples
// Role: Hello World for Android: an Activity that shows a page in a WebFrontView and starts the application's native library (docs/ANDROID.md)
// Thread: ui-loop | Alloc: unrestricted
// LLM: built by examples/android; the page is copied from the assets to the files directory, which the application's server serves as its document root

package org.webfront.examples.hello;

import android.app.Activity;
import android.content.pm.ApplicationInfo;
import android.os.Bundle;

import org.webfront.android.WebFrontHost;
import org.webfront.android.WebFrontView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;

public class HelloActivity extends Activity {
    static {
        System.loadLibrary("hello");
    }

    private static native String headersVersion();
    private static native void start(WebFrontView view, String root, String output);

    private WebFrontView view;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        WebFrontHost.requireHeaders(headersVersion());  // the host (Java) and the headers (C++) are one release
        view = new WebFrontView(this);
        setContentView(view.view());
        // A debuggable build (the tests') tells where the application writes what its page told it; a build of yours does not, and no intent
        // can name a file: the path is fixed.
        final boolean debuggable = (getApplicationInfo().flags & ApplicationInfo.FLAG_DEBUGGABLE) != 0;
        start(view, copyPages().getAbsolutePath(), debuggable ? new File(getFilesDir(), "hello.txt").getAbsolutePath() : "");
    }

    /** The system's back: the page's history first, then the application's own decision (here, the usual one). */
    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (!view.goBack()) {
            super.onBackPressed();
        }
    }

    /** Copies the pages of the assets to the files directory: the application's server serves files, and assets are not files. */
    private File copyPages() {
        final File root = new File(getFilesDir(), "www");
        root.mkdirs();
        try {
            for (String name : getAssets().list("www")) {
                try (InputStream in = getAssets().open("www/" + name); FileOutputStream out = new FileOutputStream(new File(root, name))) {
                    final byte[] chunk = new byte[8192];
                    for (int count; (count = in.read(chunk)) > 0; ) {
                        out.write(chunk, 0, count);
                    }
                }
            }
        } catch (IOException error) {
            throw new IllegalStateException(error);
        }
        return root;
    }
}
