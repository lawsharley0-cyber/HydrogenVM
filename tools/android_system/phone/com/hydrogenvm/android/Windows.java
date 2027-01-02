package com.hydrogenvm.android;

import android.content.res.Configuration;
import android.graphics.*;
import android.os.RemoteException;
import android.os.SystemClock;
import android.util.DisplayMetrics;
import android.util.TypedValue;
import android.view.*;
import android.view.WindowManager.LayoutParams;
import java.util.ArrayList;

/** Android's window manager, as far as a phone with one screen needs it: where windows lie, their pictures, and who is touched. */
public final class Windows extends IWindowManagerDefault {
    private static final class Window {
        IWindow client;
        LayoutParams attributes;
        InputChannel channel;
        final Rect frame = new Rect();
        final Surface surface = new Surface();
        boolean visible, drawn, focused;
        float across = .5f, down = .5f;   // which part of the wallpaper it wants
    }
    private final ArrayList<Window> windows = new ArrayList<Window>();
    private final Session session = new Session();
    boolean drawn;          // a window has another picture since the last frame
    private boolean changed;
    private Bitmap screen;
    private Window touched;

    /** An app is done with a picture of a window. */
    public static void drawn(Surface of) {
        final Windows all = Phone.windows;
        for (Window w : all.windows)
            if (w.surface.picture == of.picture) w.drawn = true;
        all.drawn = all.changed = true;
    }

    @Override public IWindowSession openSession(com.android.internal.view.IInputMethodClient client, com.android.internal.view.IInputContext context) { return session; }
    @Override public void getDisplaySize(Point size) { size.set(Phone.width, Phone.height); }
    @Override public void getRealDisplaySize(Point size) { size.set(Phone.width, Phone.height); }
    @Override public int getMaximumSizeDimension() { return Math.max(Phone.width, Phone.height); }
    @Override public int getRotation() { return Phone.rotation(); }
    @Override public int watchRotation(IRotationWatcher watcher) { return Phone.rotation(); }
    @Override public float getAnimationScale(int which) { return 1; }
    @Override public boolean hasNavigationBar() { return false; }
    @Override public int getPreferredOptionsPanelGravity() { return Gravity.CENTER_HORIZONTAL | Gravity.BOTTOM; }
    @Override public boolean inputMethodClientHasFocus(com.android.internal.view.IInputMethodClient client) { return true; }
    @Override public void statusBarVisibilityChanged(int visibility) {}

    private Window of(IWindow client) {
        for (Window w : windows) if (w.client == client) return w;
        return null;
    }

    private Window focus() {
        for (int i = windows.size() - 1; i >= 0; --i) {
            final Window w = windows.get(i);
            if (w.visible && (w.attributes.flags & LayoutParams.FLAG_NOT_FOCUSABLE) == 0) return w;
        }
        return null;
    }
    private void giveFocus() {
        final Window now = focus();
        try {
            for (Window w : windows)
                if (w.focused && w != now) {
                    w.focused = false;
                    w.client.windowFocusChanged(false, true);
                }
            if (now != null && !now.focused) {
                now.focused = true;
                now.client.windowFocusChanged(true, true);
            }
        } catch (RemoteException e) { throw new RuntimeException(e); }
    }

    /** The screen has been turned. */
    void turned() {
        wallpaper = null;
        for (Window w : windows) {
            if (!w.visible) continue;
            w.drawn = false;
            final LayoutParams a = w.attributes;
            try {
                w.client.resized(a.width == LayoutParams.MATCH_PARENT ? Phone.width : Math.min(w.frame.width(), Phone.width),
                    a.height == LayoutParams.MATCH_PARENT ? Phone.height : Math.min(w.frame.height(), Phone.height), new Rect(), new Rect(), true, Phone.configuration());
            } catch (RemoteException e) { throw new RuntimeException(e); }
        }
    }

    private Bitmap wallpaper;
    private void drawWallpaper(Canvas on, Window of) {
        if (wallpaper == null) wallpaper = android.app.WallpaperManager.getInstance(android.app.ActivityThread.currentActivityThread().getSystemContext()).getBitmap();
        if (wallpaper == null) return;
        final float left = (Phone.width - wallpaper.getWidth()) * of.across, top = (Phone.height - wallpaper.getHeight()) * of.down;
        on.drawBitmap(wallpaper, null, new Rect((int) left, (int) top, (int) left + wallpaper.getWidth(), (int) top + wallpaper.getHeight()), null);
    }

    /** All windows, the newest on top, as one picture. */
    void show() {
        if (!changed) return;
        changed = false;
        Window only = null;
        int count = 0;
        for (Window w : windows) if (w.visible && w.drawn) { only = w; count++; }
        if (count == 0) return;
        if (count == 1 && only.frame.width() == Phone.width && only.frame.height() == Phone.height && (only.attributes.flags & LayoutParams.FLAG_SHOW_WALLPAPER) == 0) {
            Phone.show(only.surface.picture);
            return;
        }
        if (screen == null || screen.getWidth() != Phone.width || screen.getHeight() != Phone.height)
            screen = Bitmap.createBitmap(Phone.width, Phone.height, Bitmap.Config.ARGB_8888);
        final Canvas canvas = new Canvas(screen);
        canvas.drawColor(Color.BLACK);
        final Paint paint = new Paint();
        Window behind = null;   // the topmost that wants the wallpaper under it
        for (Window w : windows) if (w.visible && w.drawn && (w.attributes.flags & LayoutParams.FLAG_SHOW_WALLPAPER) != 0) behind = w;
        for (Window w : windows) {
            if (!w.visible || !w.drawn) continue;
            if (w == behind) drawWallpaper(canvas, w);
            if ((w.attributes.flags & LayoutParams.FLAG_DIM_BEHIND) != 0) canvas.drawColor(Color.argb((int) (255 * w.attributes.dimAmount), 0, 0, 0));
            paint.setAlpha((int) (255 * w.attributes.alpha));
            canvas.drawBitmap(w.surface.picture, null, w.frame, paint);   // as many pixels as there are, whatever density they say
        }
        Phone.show(screen);
    }

    // ----- what the player does -----

    private final MotionEvent.PointerProperties[] who = new MotionEvent.PointerProperties[16];
    private final MotionEvent.PointerCoords[] where = new MotionEvent.PointerCoords[16];
    private int fingers;
    private long downTime;

    void touch(int action, int pointer, float x, float y) {
        int at = 0;
        while (at < fingers && who[at].id != pointer) at++;
        if (action == MotionEvent.ACTION_DOWN) {
            if (at < fingers || fingers == who.length) return;
            who[at] = new MotionEvent.PointerProperties();
            who[at].id = pointer;
            who[at].toolType = MotionEvent.TOOL_TYPE_FINGER;
            where[at] = new MotionEvent.PointerCoords();
            where[at].pressure = where[at].size = 1;
            fingers++;
        }
        if (at == fingers) return;
        where[at].x = x;
        where[at].y = y;
        final long now = SystemClock.uptimeMillis();
        if (action == MotionEvent.ACTION_DOWN && fingers == 1) {
            downTime = now;
            touched = under((int) x, (int) y);
        }
        if (touched != null && touched.channel != null && touched.channel.handler != null) {
            final int kind = fingers == 1 || action == MotionEvent.ACTION_MOVE || action == MotionEvent.ACTION_CANCEL ? action
                : (action == MotionEvent.ACTION_DOWN ? MotionEvent.ACTION_POINTER_DOWN : MotionEvent.ACTION_POINTER_UP) | at << MotionEvent.ACTION_POINTER_INDEX_SHIFT;
            final MotionEvent event = MotionEvent.obtain(downTime, now, kind, fingers, who, where, 0, 0, 1, 1, 1, 0, InputDevice.SOURCE_TOUCHSCREEN, 0);
            event.offsetLocation(-touched.frame.left, -touched.frame.top);
            touched.channel.handler.handleMotion(event, InputQueue.FinishedCallback.obtain(0));
        }
        if (action == MotionEvent.ACTION_CANCEL) fingers = 0;
        else if (action == MotionEvent.ACTION_UP) {
            fingers--;
            for (int i = at; i < fingers; ++i) { who[i] = who[i + 1]; where[i] = where[i + 1]; }
        }
    }
    private Window under(int x, int y) {
        for (int i = windows.size() - 1; i >= 0; --i) {
            final Window w = windows.get(i);
            final int flags = w.attributes.flags;
            if (!w.visible || (flags & LayoutParams.FLAG_NOT_TOUCHABLE) != 0) continue;
            final boolean modal = (flags & (LayoutParams.FLAG_NOT_TOUCH_MODAL | LayoutParams.FLAG_NOT_FOCUSABLE)) == 0;
            if (modal || w.frame.contains(x, y)) return w;
        }
        return null;
    }
    boolean key(int code, boolean down) {
        final Window w = focus();
        if (w == null || w.channel == null || w.channel.handler == null) return false;
        final long now = SystemClock.uptimeMillis();
        w.channel.handler.handleKey(new KeyEvent(now, now, down ? KeyEvent.ACTION_DOWN : KeyEvent.ACTION_UP, code, 0, 0, -1, 0, KeyEvent.FLAG_FROM_SYSTEM, InputDevice.SOURCE_KEYBOARD),
            InputQueue.FinishedCallback.obtain(0));
        return true;
    }

    private final class Session extends IWindowSessionDefault {
        @Override public int add(IWindow client, int seq, LayoutParams attributes, int visibility, Rect insets, InputChannel channel) {
            final Window w = new Window();
            w.client = client;
            w.attributes = new LayoutParams();
            w.attributes.copyFrom(attributes);
            w.channel = channel;
            int at = windows.size();
            while (at > 0 && layer(windows.get(at - 1)) > layer(w)) at--;
            windows.add(at, w);
            insets.setEmpty();
            return WindowManagerImpl.ADD_OKAY | WindowManagerImpl.ADD_FLAG_APP_VISIBLE | WindowManagerImpl.ADD_FLAG_IN_TOUCH_MODE;
        }
        private int layer(Window w) { return w.attributes.type >= LayoutParams.FIRST_SYSTEM_WINDOW ? 1 : 0; }

        @Override public void remove(IWindow client) {
            final Window w = of(client);
            if (w == null) return;
            windows.remove(w);
            if (touched == w) touched = null;
            changed = true;
            giveFocus();
        }

        @Override public int relayout(IWindow client, int seq, LayoutParams attributes, int askedWidth, int askedHeight, int visibility, int flags,
                Rect frame, Rect content, Rect seen, Configuration config, Surface surface) {
            final Window w = of(client);
            if (w == null) return 0;
            if (attributes != null) w.attributes.copyFrom(attributes);
            final LayoutParams a = w.attributes;
            final boolean visible = visibility == View.VISIBLE, first = visible && !w.visible;
            final int width = a.width == LayoutParams.MATCH_PARENT ? Phone.width : Math.min(askedWidth, Phone.width),
                      height = a.height == LayoutParams.MATCH_PARENT ? Phone.height : Math.min(askedHeight, Phone.height);
            final Rect whole = new Rect(0, 0, Phone.width, Phone.height);
            Gravity.apply(a.gravity, width, height, whole, (int) (a.x + a.horizontalMargin * Phone.width), (int) (a.y + a.verticalMargin * Phone.height), w.frame);
            if ((a.flags & LayoutParams.FLAG_LAYOUT_NO_LIMITS) == 0) Gravity.applyDisplay(a.gravity, whole, w.frame);
            int result = WindowManagerImpl.RELAYOUT_RES_IN_TOUCH_MODE;
            if (visible) {
                final Bitmap now = w.surface.picture;
                if (now == null || now.getWidth() != Math.max(width, 1) || now.getHeight() != Math.max(height, 1)) {
                    w.surface.picture = Bitmap.createBitmap(Math.max(width, 1), Math.max(height, 1), Bitmap.Config.ARGB_8888);
                    w.drawn = false;
                    result |= WindowManagerImpl.RELAYOUT_RES_SURFACE_CHANGED;
                }
                if (first) result |= WindowManagerImpl.RELAYOUT_RES_FIRST_TIME;
            } else {
                w.surface.picture = null;
                w.drawn = false;
            }
            if (w.visible != visible) changed = true;
            w.visible = visible;
            surface.copyFrom(w.surface);
            frame.set(w.frame);
            content.setEmpty();
            seen.setEmpty();
            config.setTo(Phone.configuration());
            giveFocus();
            return result;
        }
        @Override public void setWallpaperPosition(android.os.IBinder window, float x, float y, float stepX, float stepY) {
            for (Window w : windows) {
                if (w.client.asBinder() != window || w.across == x && w.down == y) continue;
                w.across = x;
                w.down = y;
                changed = true;
            }
        }
        @Override public void wallpaperOffsetsComplete(android.os.IBinder window) {}
        @Override public void performDeferredDestroy(IWindow client) {}
        @Override public void getDisplayFrame(IWindow client, Rect out) { out.set(0, 0, Phone.width, Phone.height); }
        @Override public void finishDrawing(IWindow client) {}
        @Override public void setInTouchMode(boolean on) {}
        @Override public boolean getInTouchMode() { return true; }
        @Override public void setTransparentRegion(IWindow client, Region region) {}
        @Override public void setInsets(IWindow client, int kind, Rect content, Rect visible, Region touchable) {}
    }
}
