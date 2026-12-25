// SPDX-License-Identifier: Apache-2.0 OR CECILL-B
// Author: Ambroise Leclerc
// Created: 2026-12-24
//
// WebFront — platform/android
// Role: A surface for a native engine and the WebFrontView of the application, over it or beside it, in one view of an activity
// Thread: ui-loop | Alloc: unrestricted
// LLM: host code stays an adapter (ADR-033 point 2): it tells the native scene (include/webfront/frontend/AndroidSurface.hpp) what the system does; surfaceDestroyed blocks until the engine gave the window back

package org.webfront.android;

import android.app.Activity;
import android.app.Application;
import android.content.Context;
import android.graphics.SurfaceTexture;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.TextureView;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowInsets;
import android.view.accessibility.AccessibilityManager;

/**
 * The scene of a native engine and the page of the application in one view. Create it on the main thread with the {@link WebFrontView} of the
 * activity, put {@link #view()} in the layout, and give it to the native library, whose {@code androidsurface::attachScene()} decides where the
 * page is. The surface and the activity's life are followed until the activity is destroyed.
 */
public final class WebFrontScene {
    /** The scene has a layer of its own, which the system composes under the window: the one to prefer. */
    public static final int SURFACE_VIEW = 0;
    /** The scene is drawn by the window itself, as any view: it can be moved, faded or clipped, and each of its frames redraws the window. */
    public static final int TEXTURE_VIEW = 1;

    private final Activity activity;
    private final WebFrontView page;
    private final Layers layers;
    private final View scene;
    private final Application.ActivityLifecycleCallbacks activityEvents = new ActivityEvents();
    private long id;
    private boolean over;
    private boolean stopped;
    // The surface as the system gave it last, for a native scene that comes after it.
    private Surface surface;
    private int width, height;
    private boolean hidden;

    public WebFrontScene(Activity activity, WebFrontView page, int kind) {
        this.activity = activity;
        this.page = page;
        this.layers = new Layers(activity);
        if (kind == TEXTURE_VIEW) {
            // A hidden TextureView keeps its surface, whose frames nobody takes any more: the engine would wait for a free image. A hidden
            // SurfaceView loses its own.
            final TextureView view = new TextureView(activity) {
                @Override
                public void onVisibilityAggregated(boolean isVisible) {
                    super.onVisibilityAggregated(isVisible);
                    if (hidden == isVisible) {
                        hidden = !isVisible;
                        tell();
                    }
                }
            };
            view.setSurfaceTextureListener(new TextureEvents());
            scene = view;
        } else {
            final SurfaceView view = new SurfaceView(activity);
            view.getHolder().addCallback(new SurfaceEvents());
            scene = view;
        }
        layers.addView(scene);
        layers.addView(page.view());
        activity.getApplication().registerActivityLifecycleCallbacks(activityEvents);
    }

    /** The view to put in the layout of the activity. */
    public View view() {
        return layers;
    }

    /** The view that shows the native surface: a SurfaceView or a TextureView. */
    public View sceneView() {
        return scene;
    }

    /** The page's view, as given. */
    public WebFrontView page() {
        return page;
    }

    // ---- called by the native scene, on the main thread ---------------------------------------------------------------

    @SuppressWarnings("unused")
    private void begin(long scene, boolean pageOver) {
        id = scene;
        over = pageOver;
        page.setTransparent(pageOver);
        page.setFitSystemBars(pageOver);  // beside the scene, the layers keep both clear of the bars
        if (stopped) {
            nativeVisible(id, false);
        }
        layers.requestApplyInsets();
        layers.requestLayout();
        tell();
    }

    @SuppressWarnings("unused")
    private static void wake() {
        MAIN.post(WebFrontScene::nativeTurn);
    }

    private static final Handler MAIN = new Handler(Looper.getMainLooper());

    // ---- the surface ----------------------------------------------------------------------------------------------------

    private void shown(Surface given, int newWidth, int newHeight) {
        surface = given;
        width = newWidth;
        height = newHeight;
        tell();
    }

    private void tell() {
        if (id == 0 || surface == null || !surface.isValid()) {
            return;
        }
        final int[] covered = over ? layers.covered : new int[4], margins = over ? layers.margins : new int[4];
        nativeSurface(id, surface, width, height, activity.getResources().getDisplayMetrics().density, refreshRate(), covered[0], covered[1], covered[2], covered[3], margins[0],
            margins[1], margins[2], margins[3], !hidden);
    }

    /** The system takes the surface back when its callback returns: the native scene returns once the engine gave it back. */
    private void lost() {
        surface = null;
        if (id != 0) {
            nativeSurfaceDestroyed(id);
        }
    }

    @SuppressWarnings("deprecation")
    private float refreshRate() {
        final android.view.Display display = Build.VERSION.SDK_INT >= 30 ? activity.getDisplay() : activity.getWindowManager().getDefaultDisplay();
        return display == null ? 0 : display.getRefreshRate();
    }

    private final class SurfaceEvents implements SurfaceHolder.Callback {
        @Override public void surfaceCreated(SurfaceHolder holder) { }  // always followed by surfaceChanged, which has the size
        @Override public void surfaceChanged(SurfaceHolder holder, int format, int newWidth, int newHeight) {
            shown(holder.getSurface(), newWidth, newHeight);
        }
        @Override public void surfaceDestroyed(SurfaceHolder holder) {
            lost();
        }
    }

    private final class TextureEvents implements TextureView.SurfaceTextureListener {
        private Surface made;

        @Override public void onSurfaceTextureAvailable(SurfaceTexture texture, int newWidth, int newHeight) {
            made = new Surface(texture);
            shown(made, newWidth, newHeight);
        }
        @Override public void onSurfaceTextureSizeChanged(SurfaceTexture texture, int newWidth, int newHeight) {
            shown(made, newWidth, newHeight);
        }
        @Override public boolean onSurfaceTextureDestroyed(SurfaceTexture texture) {
            lost();
            made.release();
            made = null;
            return true;
        }
        @Override public void onSurfaceTextureUpdated(SurfaceTexture texture) { }
    }

    // ---- the layout -----------------------------------------------------------------------------------------------------

    /** The scene and, over it or beside it, the page: the first child and the second. */
    private final class Layers extends ViewGroup {
        /** Where the system bars, the cut-outs and the keyboard cover the window: left, top, right, bottom, in pixels. */
        private int[] covered = new int[4];
        /** What the page over the scene leaves free of it. */
        private int[] margins = new int[4];

        Layers(Context context) {
            super(context);
        }

        @Override
        public WindowInsets onApplyWindowInsets(WindowInsets insets) {
            final int[] now;
            if (Build.VERSION.SDK_INT >= 30) {
                final android.graphics.Insets bars =
                    insets.getInsets(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout() | WindowInsets.Type.ime());
                now = new int[] {bars.left, bars.top, bars.right, bars.bottom};
            } else {
                now = new int[] {insets.getSystemWindowInsetLeft(), insets.getSystemWindowInsetTop(), insets.getSystemWindowInsetRight(),
                    insets.getSystemWindowInsetBottom()};
            }
            final int[] free = page.marginsFor(insets);
            if (!java.util.Arrays.equals(now, covered) || !java.util.Arrays.equals(free, margins)) {
                covered = now;
                margins = free;
                requestLayout();
                tell();
            }
            return insets;
        }

        // Where the contacts go is decided once for a gesture, at its first finger.
        @Override
        public boolean dispatchTouchEvent(MotionEvent event) {
            if (event.getActionMasked() == MotionEvent.ACTION_DOWN) {
                gestureRouted = routing;
            }
            if (!gestureRouted || id == 0) {
                return super.dispatchTouchEvent(event);
            }
            split(event);
            return true;  // the rest of the gesture is wanted, whoever has its first finger
        }

        /** The mouse, a pen above the glass and the wheel. A screen reader explores the page with such events: they stay the page's. */
        @Override
        public boolean dispatchGenericMotionEvent(MotionEvent event) {
            if (!routing || id == 0 || !event.isFromSource(InputDevice.SOURCE_CLASS_POINTER) || explored()) {
                return super.dispatchGenericMotionEvent(event);
            }
            split(event);
            return true;
        }

        private boolean explored() {
            final AccessibilityManager reader = (AccessibilityManager) activity.getSystemService(Context.ACCESSIBILITY_SERVICE);
            return reader != null && reader.isTouchExplorationEnabled();
        }

        /** Left, top, right, bottom of a child in a view of this size. */
        private int[] placeOf(View child, int wide, int high) {
            if (over) {
                return new int[] {0, 0, wide, high};
            }
            final int left = covered[0], top = covered[1];
            final int right = Math.max(left, wide - covered[2]), bottom = Math.max(top, high - covered[3]);
            final boolean first = child == scene;
            if (wide > high) {
                final int middle = left + (right - left) * 3 / 5;
                return first ? new int[] {left, top, middle, bottom} : new int[] {middle, top, right, bottom};
            }
            final int middle = top + (bottom - top) / 2;
            return first ? new int[] {left, top, right, middle} : new int[] {left, middle, right, bottom};
        }

        @Override
        protected void onMeasure(int widthSpec, int heightSpec) {
            final int wide = MeasureSpec.getSize(widthSpec), high = MeasureSpec.getSize(heightSpec);
            setMeasuredDimension(wide, high);
            for (int index = 0; index < getChildCount(); ++index) {
                final int[] at = placeOf(getChildAt(index), wide, high);
                getChildAt(index).measure(MeasureSpec.makeMeasureSpec(at[2] - at[0], MeasureSpec.EXACTLY), MeasureSpec.makeMeasureSpec(at[3] - at[1], MeasureSpec.EXACTLY));
            }
        }

        @Override
        protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
            for (int index = 0; index < getChildCount(); ++index) {
                final int[] at = placeOf(getChildAt(index), right - left, bottom - top);
                getChildAt(index).layout(at[0], at[1], at[2], at[3]);
            }
        }
    }

    // ---- the contacts, split between the scene and the page (include/webfront/frontend/AndroidInput.hpp) ---------------

    private boolean routing, gestureRouted;
    // The last event the page had of its gesture, to cancel it, and when that gesture began: a long press counts from there.
    private MotionEvent pageGesture;
    private long pageDown;

    @SuppressWarnings("unused")
    private void route(boolean on) {
        routing = on;
    }

    private void split(MotionEvent event) {
        final int count = event.getPointerCount();
        final int[] ids = new int[count], tools = new int[count];
        final float[] at = new float[3 * count];
        final float density = activity.getResources().getDisplayMetrics().density;
        for (int index = 0; index < count; ++index) {
            ids[index] = event.getPointerId(index);
            tools[index] = event.getToolType(index);
            at[3 * index] = event.getX(index) / density;
            at[3 * index + 1] = event.getY(index) / density;
            at[3 * index + 2] = tools[index] == MotionEvent.TOOL_TYPE_MOUSE ? -1 : event.getPressure(index);
        }
        final boolean withdrawn = Build.VERSION.SDK_INT >= 33 && (event.getFlags() & MotionEvent.FLAG_CANCELED) != 0;
        final long part = nativeMotion(id, event.getActionMasked(), event.getActionIndex(), count, ids, tools, at, event.getButtonState(), event.getMetaState(),
            withdrawn, event.getAxisValue(MotionEvent.AXIS_HSCROLL), event.getAxisValue(MotionEvent.AXIS_VSCROLL));
        // PagePart::packed(): the pointers of the page, the action, the pointer it is about, a cancellation and a leave that come before.
        final int pointers = (int) part, action = (int) (part >> 32) & 15, changed = (int) (part >> 36) & 31;
        if ((part >> 41 & 1) != 0) {
            cancelInPage();
        }
        if ((part >> 42 & 1) != 0) {
            leavePage(event);
        }
        if (action == 15) {
            return;
        }
        if (action == MotionEvent.ACTION_DOWN) {
            pageDown = event.getEventTime();
        }
        final boolean touch = action <= MotionEvent.ACTION_POINTER_UP;
        final MotionEvent mine;
        if (!touch || action == event.getActionMasked() && Integer.bitCount(pointers) == count && pageDown == event.getDownTime()) {
            mine = MotionEvent.obtain(event);  // nothing to take out of it: its intermediate positions stay
            mine.setAction(touch ? event.getAction() : action);
        } else {
            mine = only(event, pointers, action, changed);
        }
        if (touch) {
            forgetGesture();
            if (action == MotionEvent.ACTION_POINTER_UP) {
                pageGesture = only(event, pointers & ~(1 << changed), MotionEvent.ACTION_MOVE, 0);
            } else if (action != MotionEvent.ACTION_UP) {
                pageGesture = MotionEvent.obtain(mine);
            }
        }
        toPage(mine);
    }

    /** The event as the page would have it if only its fingers touched the screen. */
    private MotionEvent only(MotionEvent event, int pointers, int action, int changed) {
        final int count = Integer.bitCount(pointers);
        final MotionEvent.PointerProperties[] who = new MotionEvent.PointerProperties[count];
        final MotionEvent.PointerCoords[] where = new MotionEvent.PointerCoords[count];
        int kept = 0, about = 0;
        for (int index = 0; index < event.getPointerCount() && kept < count; ++index) {
            final int pointer = event.getPointerId(index);
            if ((pointers >> pointer & 1) == 0) {
                continue;
            }
            if (pointer == changed) {
                about = kept;
            }
            event.getPointerProperties(index, who[kept] = new MotionEvent.PointerProperties());
            event.getPointerCoords(index, where[kept++] = new MotionEvent.PointerCoords());
        }
        final boolean one = action == MotionEvent.ACTION_POINTER_DOWN || action == MotionEvent.ACTION_POINTER_UP;
        return MotionEvent.obtain(pageDown, event.getEventTime(), one ? action | about << MotionEvent.ACTION_POINTER_INDEX_SHIFT : action, kept, who, where,
            event.getMetaState(), event.getButtonState(), event.getXPrecision(), event.getYPrecision(), event.getDeviceId(), event.getEdgeFlags(), event.getSource(),
            event.getFlags());
    }

    /**
     * The mouse goes from the page to the scene. WebView does nothing of an ACTION_HOVER_EXIT, since each click makes one: what was under the
     * mouse would stay hovered. A move beside the page takes the mouse away from it.
     */
    private void leavePage(MotionEvent event) {
        final MotionEvent exit = MotionEvent.obtain(event);
        exit.setAction(MotionEvent.ACTION_HOVER_EXIT);
        toPage(exit);
        final View web = page.webView();
        if (web != null) {
            final MotionEvent beside = MotionEvent.obtain(event);
            beside.setAction(MotionEvent.ACTION_HOVER_MOVE);
            beside.setLocation(-1, -1);
            web.dispatchGenericMotionEvent(beside);
            beside.recycle();
        }
    }

    private void cancelInPage() {
        if (pageGesture != null) {
            final MotionEvent cancelled = pageGesture;
            pageGesture = null;
            cancelled.setAction(MotionEvent.ACTION_CANCEL);
            toPage(cancelled);
        }
    }

    private void forgetGesture() {
        if (pageGesture != null) {
            pageGesture.recycle();
            pageGesture = null;
        }
    }

    /** Gives an event in the coordinates of the layers to the page, and recycles it. */
    private void toPage(MotionEvent event) {
        final View view = page.view();
        event.offsetLocation(-view.getLeft(), -view.getTop());
        if (event.getActionMasked() <= MotionEvent.ACTION_POINTER_UP) {
            view.dispatchTouchEvent(event);
        } else {
            view.dispatchGenericMotionEvent(event);
        }
        event.recycle();
    }

    // ---- the activity ---------------------------------------------------------------------------------------------------

    private void visible(boolean now) {
        stopped = !now;
        if (id != 0) {
            nativeVisible(id, now);
        }
    }

    private final class ActivityEvents implements Application.ActivityLifecycleCallbacks {
        @Override public void onActivityStarted(Activity started) {
            if (started == activity) {
                visible(true);
            }
        }
        @Override public void onActivityStopped(Activity gone) {
            if (gone == activity) {
                visible(false);
            }
        }
        @Override public void onActivityDestroyed(Activity destroyed) {
            if (destroyed != activity) {
                return;
            }
            activity.getApplication().unregisterActivityLifecycleCallbacks(this);
            final long ended = id;
            id = 0;
            if (ended != 0) {
                nativeDestroyed(ended, activity.isFinishing());
            }
        }
        @Override public void onActivityCreated(Activity created, Bundle state) { }
        @Override public void onActivityResumed(Activity resumed) { }
        @Override public void onActivityPaused(Activity paused) { }
        @Override public void onActivitySaveInstanceState(Activity saved, Bundle state) { }
    }

    // ---- the native scene (include/webfront/frontend/AndroidSurface.hpp) ------------------------------------------------

    private static native void nativeSurface(long id, Surface surface, int width, int height, float density, float refreshHz, int left, int top, int right, int bottom,
        int pageLeft, int pageTop, int pageRight, int pageBottom, boolean visible);
    private static native long nativeMotion(long id, int action, int index, int count, int[] ids, int[] tools, float[] at, int buttons, int meta, boolean withdrawn,
        float scrollX, float scrollY);
    private static native void nativeSurfaceDestroyed(long id);
    private static native void nativeVisible(long id, boolean visible);
    private static native void nativeDestroyed(long id, boolean finishing);
    private static native void nativeTurn();
}
