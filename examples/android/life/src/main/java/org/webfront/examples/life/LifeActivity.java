// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-20
//
// WebFront — examples
// Role: The Game of Life of the README walkthrough on Android: an Activity that shows the embedded interface in a WebFrontView
// Thread: ui-loop | Alloc: unrestricted
// LLM: built by examples/android when -PlifeAssets names the LifeUI.hpp that wf embed generates; no file is copied, the interface is in the library

package org.webfront.examples.life;

import android.app.Activity;
import android.os.Bundle;

import org.webfront.android.WebFrontHost;
import org.webfront.android.WebFrontView;

public class LifeActivity extends Activity {
    static {
        System.loadLibrary("life");
    }

    private static native String headersVersion();
    private static native void start(WebFrontView view);

    private WebFrontView view;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        WebFrontHost.requireHeaders(headersVersion());
        view = new WebFrontView(this);
        setContentView(view.view());
        start(view);
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (!view.goBack()) {
            super.onBackPressed();
        }
    }
}
