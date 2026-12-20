// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-19
//
// WebFront — tests/mobile
// Role: The Activity of the direct view test: a WebFrontView, the application's files and its native library
// Thread: ui-loop | Alloc: unrestricted
// LLM: test application; the page is copied from the assets to the files directory, which the application's server serves as its document root

package org.webfront.directview;

import android.app.Activity;
import android.os.Bundle;

import org.webfront.android.WebFrontHost;
import org.webfront.android.WebFrontView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;

public class MainActivity extends Activity {
    static {
        System.loadLibrary("directview");
    }

    private static native String headersVersion();
    private static native void start(WebFrontView view, String root, String output);

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        WebFrontHost.requireHeaders(headersVersion());
        final File root = copyPages(this);
        final WebFrontView view = new WebFrontView(this);
        setContentView(view.view());
        start(view, root.getAbsolutePath(), new File(getFilesDir(), "direct-view.txt").getAbsolutePath());
    }

    /** Copies the pages of the assets to the files directory, which the application's server serves as its document root. */
    static File copyPages(Activity activity) {
        final File root = new File(activity.getFilesDir(), "www");
        root.mkdirs();
        try {
            for (String name : activity.getAssets().list("www")) {
                try (InputStream in = activity.getAssets().open("www/" + name); FileOutputStream out = new FileOutputStream(new File(root, name))) {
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
