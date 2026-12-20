// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-20
//
// WebFront — tests/mobile
// Role: The Activity of the web behaviours test: a WebFrontView whose page asks for dialogs, files, downloads and a way back
// Thread: ui-loop | Alloc: unrestricted
// LLM: test application; it forwards the file chooser's result and the back button to the view, as docs/ANDROID.md asks of an application

package org.webfront.directview;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.view.WindowManager;

import org.webfront.android.WebFrontView;

import java.io.File;

public class BehavioursActivity extends Activity {
    static {
        System.loadLibrary("behaviours");
    }

    private static native void start(WebFrontView view, String root, String output);
    private static native void note(String name, String value);

    private WebFrontView view;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        // The keyboard takes its place from the window, as it does for any application that has a text field
        getWindow().setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        view = new WebFrontView(this);
        setContentView(view.view());
        start(view, MainActivity.copyPages(this).getAbsolutePath(), new File(getFilesDir(), "behaviours.txt").getAbsolutePath());
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        if (!view.onActivityResult(request, result, data)) {
            super.onActivityResult(request, result, data);
        }
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (!view.goBack()) {
            // No history left in the page: the application decides. This one says so and stays, so that the test can go on.
            note("backToApplication", "true");
        }
    }
}
