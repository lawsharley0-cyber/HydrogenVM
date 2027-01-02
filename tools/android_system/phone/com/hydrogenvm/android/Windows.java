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
        int askedWidth, askedHeight;
        final Rect frame = new Rect(), content = new Rect(), seen = new Rect();   // the insets: what bars cover, and what the keyboard does too
        final Rect toldFrame = new Rect(), toldContent = new Rect(), toldSeen = new Rect();
        int touchable;   // of ViewTreeObserver.InternalInsetsInfo
        final Rect givenContent = new Rect(), givenSeen = new Rect();
        final Region givenTouchable = new Region();
        final Surface surface = new Surface();
        Bitmap finished;   // of a SurfaceView: the last whole picture, while the game draws the next one
        boolean visible, drawn, focused, fixed;
        float across = .5f, down = .5f;   // which part of the wallpaper it wants
    }
    private final java.util.List<Window> windows = new java.util.concurrent.CopyOnWriteArrayList<Window>();   // a game draws in a thread of its own
    private final Session session = new Session();
    volatile boolean drawn;   // a window has another picture since the last frame
    private volatile boolean changed;
    private boolean gl;
    private Bitmap screen;
    private Window touched;

    /** An app is done with a picture of a window. */
    public static void drawn(Surface of) {
        final Windows all = Phone.windows;
        for (Window w : all.windows)
            if (w.surface.picture == of.picture) {
                if (media(w)) finish(w, of.picture);
                w.drawn = true;
            }
        all.drawn = all.changed = true;
    }

    private static void finish(Window w, Bitmap picture) {
        if (picture == null) return;
        synchronized (w) {
            if (w.finished == null || w.finished.getWidth() != picture.getWidth() || w.finished.getHeight() != picture.getHeight())
                w.finished = Bitmap.createBitmap(picture.getWidth(), picture.getHeight(), Bitmap.Config.ARGB_8888);
            final Paint paint = new Paint();
            paint.setXfermode(new android.graphics.PorterDuffXfermode(PorterDuff.Mode.SRC));
            new Canvas(w.finished).drawBitmap(picture, 0, 0, paint);
        }
    }

    @Override public IWindowSession openSession(com.android.internal.view.IInputMethodClient client, com.android.internal.view.IInputContext context) {
        Phone.typing.client(client, context);
        return session;
    }
    @Override public void getDisplaySize(Point size) { size.set(Phone.width, Phone.height); }
    @Override public void getRealDisplaySize(Point size) { size.set(Phone.width, Phone.height); }
    @Override public int getMaximumSizeDimension() { return Math.max(Phone.width, Phone.height); }
    @Override public int[] getInputDeviceIds() { return new int[0]; }
    @Override public int getRotation() { return Phone.rotation(); }
    @Override public int watchRotation(IRotationWatcher watcher) { return Phone.rotation(); }
    @Override public float getAnimationScale(int which) { return 1; }
    @Override public boolean hasNavigationBar() { return false; }
    @Override public int getPreferredOptionsPanelGravity() { return Gravity.CENTER_HORIZONTAL | Gravity.BOTTOM; }
    @Override public boolean inputMethodClientHasFocus(com.android.internal.view.IInputMethodClient client) { return true; }
    @Override public boolean canStatusBarHide() { return true; }   // as a phone's, not a tablet's
    @Override public void statusBarVisibilityChanged(int visibility) throws RemoteException { Phone.bar.setSystemUiVisibility(visibility); }
    @Override public void closeSystemDialogs(String why) {
        try {
            for (Window w : new ArrayList<Window>(windows)) if (w.visible) w.client.closeSystemDialogs(why);
        } catch (RemoteException e) { throw new RuntimeException(e); }
    }

    /** As in Android's PhoneWindowManager. */
    private int layer(Window w) {
        final LayoutParams a = w.attributes;
        if (a.type >= LayoutParams.FIRST_SUB_WINDOW && a.type <= LayoutParams.LAST_SUB_WINDOW) {
            final Window on = parent(w);
            return on == null ? 2 : layer(on);
        }
        switch (a.type) {
            case LayoutParams.TYPE_PHONE: return 3;
            case LayoutParams.TYPE_SEARCH_BAR: return 4;
            case LayoutParams.TYPE_SYSTEM_DIALOG: return 5;
            case LayoutParams.TYPE_TOAST: return 6;
            case LayoutParams.TYPE_PRIORITY_PHONE: return 7;
            case LayoutParams.TYPE_SYSTEM_ALERT: return 8;
            case LayoutParams.TYPE_INPUT_METHOD: return 9;
            case LayoutParams.TYPE_INPUT_METHOD_DIALOG: return 10;
            case LayoutParams.TYPE_KEYGUARD: return 11;
            case LayoutParams.TYPE_KEYGUARD_DIALOG: return 12;
            case LayoutParams.TYPE_STATUS_BAR_SUB_PANEL: return 13;
            case LayoutParams.TYPE_STATUS_BAR: return 14;
            case LayoutParams.TYPE_STATUS_BAR_PANEL: return 15;
            case LayoutParams.TYPE_VOLUME_OVERLAY: return 16;
            case LayoutParams.TYPE_SYSTEM_OVERLAY: return 17;
            case LayoutParams.TYPE_SYSTEM_ERROR: return 19;
            default: return 2;
        }
    }
    /** A SurfaceView's own window. */
    private static boolean media(Window w) {
        return w.attributes.type == LayoutParams.TYPE_APPLICATION_MEDIA || w.attributes.type == LayoutParams.TYPE_APPLICATION_MEDIA_OVERLAY;
    }
    /** Its picture has a size of its own (SurfaceHolder.setFixedSize), and is shown as large as the view. */
    private static boolean scaled(Window w) {
        return (w.attributes.flags & LayoutParams.FLAG_SCALED) != 0 && w.attributes.width > 0 && w.attributes.height > 0 && w.askedWidth > 0 && w.askedHeight > 0;
    }
    private Window parent(Window w) {
        for (Window one : windows) if (one.client.asBinder() == w.attributes.token) return one;
        return null;
    }

    // ----- where they lie -----

    private int bar;   // how much of the top the status bar takes now
    private static int barHeight() { return android.content.res.Resources.getSystem().getDimensionPixelSize(com.android.internal.R.dimen.status_bar_height); }

    /** The app in front can take the whole screen. */
    private boolean whole() {
        for (int i = windows.size(); --i >= 0; ) {
            final Window w = windows.get(i);
            final LayoutParams a = w.attributes;
            if (w.visible && a.type <= LayoutParams.LAST_APPLICATION_WINDOW && a.width == LayoutParams.MATCH_PARENT && a.height == LayoutParams.MATCH_PARENT)
                return (a.flags & (LayoutParams.FLAG_FULLSCREEN | LayoutParams.FLAG_FORCE_NOT_FULLSCREEN)) == LayoutParams.FLAG_FULLSCREEN;
        }
        return false;
    }

    /** Where a window lies, and what of it bars and the keyboard cover (PhoneWindowManager.layoutWindowLw). */
    private void place(Window w, int keyboardContent, int keyboardSeen) {
        final LayoutParams a = w.attributes;
        final boolean panel = a.type == LayoutParams.TYPE_STATUS_BAR || a.type == LayoutParams.TYPE_STATUS_BAR_PANEL || a.type == LayoutParams.TYPE_STATUS_BAR_SUB_PANEL;
        final int adjust = a.softInputMode & LayoutParams.SOFT_INPUT_MASK_ADJUST;
        final boolean inScreen = (a.flags & LayoutParams.FLAG_LAYOUT_IN_SCREEN) != 0, typed = a.type == LayoutParams.TYPE_INPUT_METHOD,
            inset = (a.flags & (LayoutParams.FLAG_LAYOUT_IN_SCREEN | LayoutParams.FLAG_FULLSCREEN | LayoutParams.FLAG_LAYOUT_INSET_DECOR))
                == (LayoutParams.FLAG_LAYOUT_IN_SCREEN | LayoutParams.FLAG_LAYOUT_INSET_DECOR);
        final Window on = a.type >= LayoutParams.FIRST_SUB_WINDOW && a.type <= LayoutParams.LAST_SUB_WINDOW ? parent(w) : null;
        final Rect screen = new Rect(0, 0, Phone.width, Phone.height), in = new Rect(screen), limits = new Rect(screen), content = new Rect(screen), seen = new Rect(screen);
        if (typed) in.top = limits.top = content.top = seen.top = bar;
        else if (!panel) {
            content.top = seen.top = bar;
            if (adjust == LayoutParams.SOFT_INPUT_ADJUST_RESIZE) content.bottom = keyboardContent;
            if (adjust != LayoutParams.SOFT_INPUT_ADJUST_NOTHING) seen.bottom = keyboardSeen;
            if (on != null) {
                in.set(on.frame);
                if (!inScreen) limits.set(on.frame);
                content.set(on.frame);
            } else if (!inScreen) {
                in.set(0, bar, Phone.width, keyboardContent);
                limits.set(content);
            } else if (!inset) {
                content.set(screen);
            }
        }
        if ((a.flags & LayoutParams.FLAG_LAYOUT_NO_LIMITS) != 0) {
            limits.set(-10000, -10000, 10000, 10000);
            content.set(limits);
            seen.set(limits);
        }
        final boolean scaled = scaled(w);
        final int width = a.width == LayoutParams.MATCH_PARENT ? in.width() : scaled ? a.width : Math.min(w.askedWidth, Phone.width),
                  height = a.height == LayoutParams.MATCH_PARENT ? in.height() : scaled ? a.height : (a.flags & LayoutParams.FLAG_LAYOUT_NO_LIMITS) != 0 ? w.askedHeight : Math.min(w.askedHeight, Phone.height);
        Gravity.apply(typed ? Gravity.BOTTOM : a.gravity, width, height, in, (int) (a.x + a.horizontalMargin * in.width()), (int) (a.y + a.verticalMargin * in.height()), w.frame);
        Gravity.applyDisplay(a.gravity, limits, w.frame);
        insets(w.frame, content, w.content);
        insets(w.frame, seen, w.seen);
    }
    private static void insets(Rect frame, Rect free, Rect out) {
        out.set(Math.max(0, free.left - frame.left), Math.max(0, free.top - frame.top), Math.max(0, frame.right - free.right), Math.max(0, frame.bottom - free.bottom));
    }

    /** All of them, after one has changed; the others are told when that concerns them. */
    private void layout(Window asks, Configuration config) {
        final int had = bar;
        bar = Phone.bar.there && !whole() ? barHeight() : 0;
        if (bar != had) changed = true;
        int content = Phone.height, seen = Phone.height;
        for (Window w : windows) {
            if (w.attributes.type != LayoutParams.TYPE_INPUT_METHOD || !w.visible) continue;
            place(w, content, seen);
            content = Math.min(content, w.frame.top + w.givenContent.top);
            seen = Math.min(seen, w.frame.top + w.givenSeen.top);
        }
        final Rect was = new Rect();
        for (Window w : new ArrayList<Window>(windows)) {
            if (!w.visible) continue;
            was.set(w.frame);
            place(w, content, seen);
            if (!was.equals(w.frame)) changed = true;
            if (w == asks || config == null && w.frame.width() == w.toldFrame.width() && w.frame.height() == w.toldFrame.height()
                && w.content.equals(w.toldContent) && w.seen.equals(w.toldSeen)) continue;
            told(w);
            try {
                w.client.resized(w.frame.width(), w.frame.height(), new Rect(w.content), new Rect(w.seen), config != null, config);
            } catch (RemoteException e) { throw new RuntimeException(e); }
        }
    }
    private static void told(Window w) {
        w.toldFrame.set(w.frame);
        w.toldContent.set(w.content);
        w.toldSeen.set(w.seen);
    }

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
        for (Window w : windows) if (w.visible) w.drawn = false;
        layout(null, Phone.configuration());
    }

    private Bitmap wallpaper;
    void newWallpaper() {
        wallpaper = null;
        changed = true;
    }
    private void drawWallpaper(Canvas on, Window of) {
        if (wallpaper == null) wallpaper = android.app.WallpaperManager.getInstance(android.app.ActivityThread.currentActivityThread().getSystemContext()).getBitmap();
        if (wallpaper == null) return;
        final float left = (Phone.width - wallpaper.getWidth()) * of.across, top = (Phone.height - wallpaper.getHeight()) * of.down;
        on.drawBitmap(wallpaper, null, new Rect((int) left, (int) top, (int) left + wallpaper.getWidth(), (int) top + wallpaper.getHeight()), null);
    }

    private boolean shown(Window w) {
        return w.visible && w.drawn && (w.attributes.type != LayoutParams.TYPE_STATUS_BAR || bar > 0) && Rect.intersects(w.frame, new Rect(0, 0, Phone.width, Phone.height));
    }

    /** All windows, the newest on top, as one picture. */
    void show() {
        if (gl != Phone.openGl()) gl = changed = true;
        if (!changed) return;
        changed = false;
        Window only = null;
        int count = 0;
        for (Window w : windows) if (shown(w)) { only = w; count++; }
        if (count == 0) return;
        if (count == 1 && only.frame.width() == Phone.width && only.frame.height() == Phone.height && (only.attributes.flags & LayoutParams.FLAG_SHOW_WALLPAPER) == 0) {
            synchronized (only) { Phone.show(only.finished != null ? only.finished : only.surface.picture); }
            return;
        }
        if (screen == null || screen.getWidth() != Phone.width || screen.getHeight() != Phone.height)
            screen = Bitmap.createBitmap(Phone.width, Phone.height, Bitmap.Config.ARGB_8888);
        final Canvas canvas = new Canvas(screen);
        canvas.drawColor(gl ? Color.TRANSPARENT : Color.BLACK, PorterDuff.Mode.SRC);   // what OpenGL draws is under it
        final Paint paint = new Paint();
        Window behind = null;   // the topmost that wants the wallpaper under it
        for (Window w : windows) if (shown(w) && (w.attributes.flags & LayoutParams.FLAG_SHOW_WALLPAPER) != 0) behind = w;
        for (Window w : windows) {
            if (!shown(w)) continue;
            if (w == behind) drawWallpaper(canvas, w);
            if ((w.attributes.flags & LayoutParams.FLAG_DIM_BEHIND) != 0) canvas.drawColor(Color.argb((int) (255 * w.attributes.dimAmount), 0, 0, 0));
            paint.setAlpha((int) (255 * w.attributes.alpha));
            synchronized (w) { canvas.drawBitmap(w.finished != null ? w.finished : w.surface.picture, null, w.frame, paint); }   // as many pixels as there are, whatever density they say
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
            outside((int) x, (int) y, now);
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
            if (!w.visible || (flags & LayoutParams.FLAG_NOT_TOUCHABLE) != 0 || w.attributes.type == LayoutParams.TYPE_STATUS_BAR && bar == 0) continue;
            final boolean modal = (flags & (LayoutParams.FLAG_NOT_TOUCH_MODAL | LayoutParams.FLAG_NOT_FOCUSABLE)) == 0;
            if (modal || takes(w, x, y)) return w;
        }
        return null;
    }
    private static boolean takes(Window w, int x, int y) {
        if (!w.frame.contains(x, y)) return false;
        final int dx = x - w.frame.left, dy = y - w.frame.top;
        if (w.touchable == ViewTreeObserver.InternalInsetsInfo.TOUCHABLE_INSETS_REGION) return w.givenTouchable.contains(dx, dy);
        final Rect not = w.touchable == ViewTreeObserver.InternalInsetsInfo.TOUCHABLE_INSETS_CONTENT ? w.givenContent : w.givenSeen;
        return w.touchable == ViewTreeObserver.InternalInsetsInfo.TOUCHABLE_INSETS_FRAME
            || dx >= not.left && dy >= not.top && dx < w.frame.width() - not.right && dy < w.frame.height() - not.bottom;
    }
    /** Those above the one that is touched can want to know: a list that closes then. */
    private void outside(int x, int y, long now) {
        for (int i = windows.size(); --i >= 0 && windows.get(i) != touched; ) {
            final Window w = windows.get(i);
            if (!w.visible || (w.attributes.flags & LayoutParams.FLAG_WATCH_OUTSIDE_TOUCH) == 0 || w.channel == null || w.channel.handler == null) continue;
            w.channel.handler.handleMotion(MotionEvent.obtain(now, now, MotionEvent.ACTION_OUTSIDE, x - w.frame.left, y - w.frame.top, 0), InputQueue.FinishedCallback.obtain(0));
        }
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
        @Override public boolean performHapticFeedback(IWindow client, int effect, boolean always) { return Device.Motor.tick(always); }
        @Override public int add(IWindow client, int seq, LayoutParams attributes, int visibility, Rect insets, InputChannel channel) {
            final Window w = new Window();
            w.client = client;
            w.attributes = new LayoutParams();
            w.attributes.copyFrom(attributes);
            w.channel = channel;
            int at = windows.size();
            while (at > 0 && layer(windows.get(at - 1)) > layer(w)) at--;
            final Window on = parent(w);
            if (on != null && media(w)) at = windows.indexOf(on);   // seen through the hole that its view makes
            windows.add(at, w);
            insets.set(0, (attributes.flags & (LayoutParams.FLAG_LAYOUT_IN_SCREEN | LayoutParams.FLAG_FULLSCREEN | LayoutParams.FLAG_LAYOUT_INSET_DECOR))
                == (LayoutParams.FLAG_LAYOUT_IN_SCREEN | LayoutParams.FLAG_LAYOUT_INSET_DECOR) && Phone.bar.there ? barHeight() : 0, 0, 0);
            return WindowManagerImpl.ADD_OKAY | WindowManagerImpl.ADD_FLAG_APP_VISIBLE | WindowManagerImpl.ADD_FLAG_IN_TOUCH_MODE;
        }

        /** A SurfaceView's: touches go to the window that it is in. */
        @Override public int addWithoutInputChannel(IWindow client, int seq, LayoutParams attributes, int visibility, Rect insets) { return add(client, seq, attributes, visibility, insets, null); }

        @Override public void remove(IWindow client) {
            final Window w = of(client);
            if (w == null) return;
            windows.remove(w);
            if (touched == w) touched = null;
            changed = true;
            if (w.visible) layout(null, null);
            giveFocus();
        }

        @Override public int relayout(IWindow client, int seq, LayoutParams attributes, int askedWidth, int askedHeight, int visibility, int flags,
                Rect frame, Rect content, Rect seen, Configuration config, Surface surface) {
            final Window w = of(client);
            if (w == null) return 0;
            if (attributes != null) w.attributes.copyFrom(attributes);
            final LayoutParams a = w.attributes;
            final boolean visible = visibility == View.VISIBLE, first = visible && !w.visible;
            w.askedWidth = askedWidth;
            w.askedHeight = askedHeight;
            int result = WindowManagerImpl.RELAYOUT_RES_IN_TOUCH_MODE;
            final boolean was = w.visible;
            w.visible = visible;
            if (visible || was) layout(w, null);
            told(w);
            if (visible) {
                final boolean own = scaled(w);
                final int width = own ? w.askedWidth : w.frame.width(), height = own ? w.askedHeight : w.frame.height();
                final boolean fixed = own && (width != w.frame.width() || height != w.frame.height());
                if (fixed || w.fixed) Phone.fix(fixed ? width : 0, fixed ? height : 0);
                w.fixed = fixed;
                final Bitmap now = w.surface.picture;
                if (now == null || now.getWidth() != Math.max(width, 1) || now.getHeight() != Math.max(height, 1)) {
                    w.surface.picture = Bitmap.createBitmap(Math.max(width, 1), Math.max(height, 1), Bitmap.Config.ARGB_8888);
                    if (media(w) && PixelFormat.formatHasAlpha(a.format) == false) w.surface.picture.setHasAlpha(false);
                    w.drawn = false;
                    if (now == null || !media(w)) result |= WindowManagerImpl.RELAYOUT_RES_SURFACE_CHANGED;   // else it is the same surface with another size
                }
                if (first) result |= WindowManagerImpl.RELAYOUT_RES_FIRST_TIME;
            } else {
                w.surface.picture = null;
                w.finished = null;
                w.drawn = false;
            }
            if (was != visible) changed = true;
            surface.copyFrom(w.surface);
            frame.set(w.frame);
            content.set(w.content);
            seen.set(w.seen);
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
        @Override public void setInsets(IWindow client, int kind, Rect content, Rect visible, Region touchable) {
            final Window w = of(client);
            if (w == null) return;
            w.touchable = kind;
            w.givenContent.set(content);
            w.givenSeen.set(visible);
            w.givenTouchable.set(touchable);
            if (w.visible) layout(w, null);
        }
    }
}
