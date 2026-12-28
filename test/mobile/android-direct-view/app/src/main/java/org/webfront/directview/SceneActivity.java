// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — tests/mobile
// Role: The Activity of the scene test: a native surface with the page over it or beside it, recreated by a rotation
// Thread: ui-loop | Alloc: unrestricted
// LLM: test application, driven by RunAndroidScene.sh, which chooses the view of the surface and the layout by the extras "texture" and "beside",
// and by "regions" whether the contacts are split between the scene and the page

package org.webfront.directview;

import android.app.Activity;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.Bundle;
import android.os.SystemClock;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;

import org.webfront.android.WebFrontScene;
import org.webfront.android.WebFrontView;

public class SceneActivity extends Activity {
    static {
        System.loadLibrary("scene");
    }

    private static native void start(WebFrontScene scene, String root, String directory, boolean beside, boolean regions);
    private static native void pause(boolean paused, int sceneX, int sceneY, int pageX, int pageY);

    // Of the process, not of an activity: an order sent while a rotation recreates the activity would find no receiver, and be lost.
    private static BroadcastReceiver orders;
    private static SceneActivity current;

    private WebFrontScene scene;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        requestWindowFeature(Window.FEATURE_NO_TITLE);
        final boolean texture = getIntent().getBooleanExtra("texture", false);
        scene = new WebFrontScene(this, new WebFrontView(this), texture ? WebFrontScene.TEXTURE_VIEW : WebFrontScene.SURFACE_VIEW);
        setContentView(scene.view());
        current = this;
        if (orders == null) {
            orders = new BroadcastReceiver() {
                @Override
                public void onReceive(Context context, Intent intent) {
                    if (current != null) {
                        current.obey(intent.getStringExtra("order"));
                    }
                }
            };
            getApplicationContext().registerReceiver(orders, new IntentFilter("org.webfront.scene.ORDER"), Context.RECEIVER_EXPORTED);
        }
        start(scene, MainActivity.copyPages(this).getAbsolutePath(), getFilesDir().getAbsolutePath(), getIntent().getBooleanExtra("beside", false),
            getIntent().getBooleanExtra("regions", false));
    }

    /** What the system does to a surface without the activity leaving the screen, and a scene that stands still to be photographed. */
    private void obey(String order) {
        if ("hide".equals(order)) {
            scene.sceneView().setVisibility(View.GONE);
        } else if ("show".equals(order)) {
            scene.sceneView().setVisibility(View.VISIBLE);
        } else if ("page-second".equals(order)) {
            fingers(false);
        } else if ("page-first".equals(order)) {
            fingers(true);
        } else if ("finish".equals(order)) {
            finish();
        } else if ("hover-page".equals(order)) {
            hover(true);
        } else if ("hover-scene".equals(order)) {
            hover(false);
        } else {
            final int[] at = new int[2], page = new int[2];
            scene.sceneView().getLocationOnScreen(at);
            scene.page().view().getLocationOnScreen(page);
            pause("still".equals(order), at[0], at[1], page[0] + scene.page().view().getWidth() / 2, page[1] + scene.page().view().getHeight() / 2);
        }
    }

    /**
     * Two fingers, which the shell cannot inject: one on the scene, one on the block of the page. The page's comes second and leaves first,
     * a tap of its own, or it comes first and the system cancels both.
     */
    private void fingers(boolean pageFirst) {
        final View window = getWindow().getDecorView();
        final float middle = window.getWidth() / 2f, block = window.getHeight() / 2f, free = window.getHeight() / 5f;
        final MotionEvent.PointerProperties[] who = {new MotionEvent.PointerProperties(), new MotionEvent.PointerProperties()};
        final MotionEvent.PointerCoords[] where = {new MotionEvent.PointerCoords(), new MotionEvent.PointerCoords()};
        for (int finger = 0; finger < 2; ++finger) {
            who[finger].id = finger;
            who[finger].toolType = MotionEvent.TOOL_TYPE_FINGER;
            where[finger].x = middle;
            where[finger].y = (finger == 0) == pageFirst ? block : free;
            where[finger].pressure = where[finger].size = 1;
        }
        final int second = 1 << MotionEvent.ACTION_POINTER_INDEX_SHIFT;
        final int[] actions = pageFirst ? new int[] {MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN | second, MotionEvent.ACTION_CANCEL}
                                        : new int[] {MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN | second, MotionEvent.ACTION_MOVE,
                                                MotionEvent.ACTION_POINTER_UP | second, MotionEvent.ACTION_UP};
        // The first finger is there for long before the second: a page that took its time for its own would see a long press, not a tap.
        final long now = SystemClock.uptimeMillis(), since = now - 2000;
        for (int step = 0; step < actions.length; ++step) {
            final int count = actions[step] == MotionEvent.ACTION_DOWN || actions[step] == MotionEvent.ACTION_UP ? 1 : 2;
            final MotionEvent event = MotionEvent.obtain(since, step == 0 ? since : now - 100 + 20 * step, actions[step], count, who, where, 0, 0, 1, 1, 0, 0,
                InputDevice.SOURCE_TOUCHSCREEN, 0);
            window.dispatchTouchEvent(event);
            event.recycle();
        }
    }

    /** A mouse without a button comes over the block of the page, or goes from there to the scene and leaves the window. */
    private void hover(boolean page) {
        final View window = getWindow().getDecorView();
        final int[] actions = {page ? MotionEvent.ACTION_HOVER_ENTER : MotionEvent.ACTION_HOVER_MOVE, page ? MotionEvent.ACTION_HOVER_MOVE : MotionEvent.ACTION_HOVER_EXIT};
        for (int step = 0; step < actions.length; ++step) {
            final int action = actions[step];
            final float down = window.getHeight() / (page ? 2f : 5f) + step;
            window.postDelayed(() -> {
                final MotionEvent.PointerProperties who = new MotionEvent.PointerProperties();
                who.toolType = MotionEvent.TOOL_TYPE_MOUSE;
                final MotionEvent.PointerCoords where = new MotionEvent.PointerCoords();
                where.x = window.getWidth() / 2f;
                where.y = down;
                final long now = SystemClock.uptimeMillis();
                final MotionEvent event = MotionEvent.obtain(now, now, action, 1, new MotionEvent.PointerProperties[] {who}, new MotionEvent.PointerCoords[] {where},
                    0, 0, 1, 1, 0, 0, InputDevice.SOURCE_MOUSE, 0);
                window.dispatchGenericMotionEvent(event);
                event.recycle();
            }, page ? 0 : 200L * step);  // over the page, nothing is left to send once it has seen the mouse
        }
    }

    @Override
    protected void onDestroy() {
        if (current == this) {
            current = null;
        }
        super.onDestroy();
    }
}
