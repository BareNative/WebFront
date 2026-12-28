// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-28
//
// WebFront — tests/mobile
// Role: The activity whose page runs the shared Jasmine specs over a direct view.
// Thread: ui-loop | Alloc: unrestricted
// LLM: RunAndroidJasmine.sh puts the built pages and the media file in the files directory first; jasmine.cpp does the rest

package org.webfront.jasmine;

import android.app.Activity;
import android.os.Bundle;
import android.view.WindowManager;

import org.webfront.android.WebFrontHost;
import org.webfront.android.WebFrontView;

public class JasmineActivity extends Activity {
    static {
        System.loadLibrary("jasmine");
    }

    private static native String headersVersion();
    private static native void start(WebFrontView view, String files);

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);  // a page that is not shown draws no frame
        WebFrontHost.requireHeaders(headersVersion());
        final WebFrontView view = new WebFrontView(this);
        setContentView(view.view());
        start(view, getFilesDir().getAbsolutePath());
    }
}
