// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/mobile
// Role: The Activity of the scene test: a native surface with the page over it or beside it, recreated by a rotation
// Thread: ui-loop | Alloc: unrestricted
// LLM: test application, driven by RunAndroidScene.sh, which chooses the view of the surface and the layout by the extras "texture" and "beside"

package org.webfront.directview;

import android.app.Activity;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.Bundle;
import android.view.View;
import android.view.Window;

import org.webfront.android.WebFrontScene;
import org.webfront.android.WebFrontView;

public class SceneActivity extends Activity {
    static {
        System.loadLibrary("scene");
    }

    private static native void start(WebFrontScene scene, String root, String directory, boolean beside);
    private static native void pause(boolean paused, int sceneX, int sceneY, int pageX, int pageY);

    private BroadcastReceiver orders;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        final boolean texture = getIntent().getBooleanExtra("texture", false);
        final WebFrontScene scene = new WebFrontScene(this, new WebFrontView(this), texture ? WebFrontScene.TEXTURE_VIEW : WebFrontScene.SURFACE_VIEW);
        setContentView(scene.view());
        // What the system does to a surface without the activity leaving the screen, and a scene that stands still to be photographed.
        orders = new BroadcastReceiver() {
            @Override
            public void onReceive(Context context, Intent intent) {
                final String order = intent.getStringExtra("order");
                if ("hide".equals(order)) {
                    scene.sceneView().setVisibility(View.GONE);
                } else if ("show".equals(order)) {
                    scene.sceneView().setVisibility(View.VISIBLE);
                } else {
                    final int[] at = new int[2], page = new int[2];
                    scene.sceneView().getLocationOnScreen(at);
                    scene.page().view().getLocationOnScreen(page);
                    pause("still".equals(order), at[0], at[1], page[0] + scene.page().view().getWidth() / 2, page[1] + scene.page().view().getHeight() / 2);
                }
            }
        };
        registerReceiver(orders, new IntentFilter("org.webfront.scene.ORDER"), Context.RECEIVER_EXPORTED);
        start(scene, MainActivity.copyPages(this).getAbsolutePath(), getFilesDir().getAbsolutePath(), getIntent().getBooleanExtra("beside", false));
    }

    @Override
    protected void onDestroy() {
        unregisterReceiver(orders);
        super.onDestroy();
    }
}
