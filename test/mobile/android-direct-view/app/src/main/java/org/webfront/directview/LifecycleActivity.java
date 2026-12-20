// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-20
//
// WebFront — tests/mobile
// Role: The Activity of the lifecycle test: it is recreated by a rotation, saves the application's state and gives it back after the process died
// Thread: ui-loop | Alloc: unrestricted
// LLM: test application; a broadcast of the script ends the render process, as the system does when it is short of memory

package org.webfront.directview;

import android.app.Activity;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.Bundle;
import android.webkit.WebView;

import org.webfront.android.WebFrontView;

public class LifecycleActivity extends Activity {
    static {
        System.loadLibrary("lifecycle");
    }

    private static native void start(WebFrontView view, String root, String directory, int restoredCounter);
    private static native int counter();

    private WebFrontView view;
    private BroadcastReceiver crash;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        view = new WebFrontView(this);
        setContentView(view.view());
        // chrome://crash ends the render process of the view, which is what the engine tells to onRenderProcessGone
        crash = new BroadcastReceiver() {
            @Override
            public void onReceive(Context context, Intent intent) {
                ((WebView) view.view()).loadUrl("chrome://crash");
            }
        };
        registerReceiver(crash, new IntentFilter("org.webfront.lifecycle.CRASH"), Context.RECEIVER_EXPORTED);
        start(view, MainActivity.copyPages(this).getAbsolutePath(), getFilesDir().getAbsolutePath(), state == null ? -1 : state.getInt("counter", -1));
    }

    @Override
    protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putInt("counter", counter());
    }

    @Override
    protected void onDestroy() {
        unregisterReceiver(crash);
        super.onDestroy();
    }
}
