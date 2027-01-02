package com.hydrogenvm.android;

import android.content.Intent;
import android.content.res.CompatibilityInfo;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.os.Bundle;
import android.os.IBinder;
import android.os.Looper;
import android.os.Message;
import android.os.MessageQueue;
import android.util.DisplayMetrics;
import android.util.Log;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Locale;

/** The phone around Android's own code: HydrogenVM calls start, frame and the input methods from its main thread. */
public final class Phone {
    static final String TAG = "HydrogenVM";
    public static int width, height;
    public static float density;
    static String own;    // the package that this program runs
    /** The opened app is a game of the player. It keeps its save where the engine does without the framework. */
    private static String game;
    static String data;   // the folder where the apps keep their files
    static Activities activities;
    static Packages packages;
    static Windows windows;
    static Notices notices;
    static Typing typing;
    static Bar bar;
    static Recents recents;
    private static MessageQueue queue;
    private static final HashMap<String, IBinder> services = new HashMap<String, IBinder>();
    private static final HashSet<String> missed = new HashSet<String>();

    private Phone() {}

    static String dataOf(String app, boolean opened) { return opened && game != null ? game : data + "/" + app; }

    public static boolean isGame(android.content.Context context) { return game != null && game.equals(context.getApplicationInfo().dataDir); }

    /** Put a picture of the screen's size on the screen. */
    static native void show(Bitmap screen);
    /** The app draws with OpenGL, which shows what it draws by itself, under what show() gets. */
    static native boolean openGl();
    /** OpenGL draws at another size than the screen's, until told 0 x 0. */
    static native void fix(int width, int height);
    /** The version of Android that the app asks for at the least. */
    private static native int version();
    static native void turn(boolean portrait);
    static native void exit();
    /** The iPhone's: how full, 0 to 100, and 0x100 while it is charged. */
    static native int battery();
    static native boolean hasMotor();
    /** Pause, buzz, pause ... in milliseconds, again from a place on unless that is -1. Nothing in it: stop. */
    static native void buzz(int[] pattern, int repeat);
    /** Whether the player lets the game use the internet. */
    static native boolean online();
    /** An app's classes join those of the one that runs: its services, receivers and widgets work in the same program. */
    public static native void load(String folder);
    /** Every app runs in a program of its own, so this one ends, and HydrogenVM starts that app's with the intent. */
    static native void open(String folder, String intent);
    /** Once for each: what a part of Android asked for that isn't there. */
    private static native void report(String what);
    public static void missing(String what) {
        synchronized (missed) { if (!missed.add(what)) return; }
        report(what);
    }

    /** What a part of the system offers to apps, under the names of Context.*_SERVICE. */
    public static IBinder service(String name) {
        if (name.equals("appwidget") && !services.containsKey(name)) {   // Android's own; it wants the others to be there
            final com.android.server.AppWidgetService widgets = new com.android.server.AppWidgetService(android.app.ActivityThread.currentActivityThread().getSystemContext());
            services.put(name, widgets);
            widgets.systemReady(false);
        }
        final IBinder one = services.get(name);
        if (one == null) missing("service " + name);
        return one;
    }

    /** @param folders of the installed apps, a line each; the first is opened
     *  @param intent what to open in it (Intent.toUri), or "" for what its icon opens */
    public static void start(String folders, String home, boolean isGame, int w, int h, float scale, String intent) throws Exception {
        android.os.SystemProperties.set("ro.sf.lcd_density", Integer.toString((int) (scale * 160)));   // before DisplayMetrics is there
        android.os.SystemProperties.set("ro.build.version.sdk", Integer.toString(version()));
        final String[] apps = folders.split("\n");
        width = w;
        height = h;
        density = scale;
        data = home + (isGame ? "/Library/Caches/android" : "/data");   // what Android's own apps keep beside a game needs no backup
        if (isGame) game = home + "/Library";
        Looper.prepareMainLooper();
        queue = Looper.myQueue();
        queue.inTurns = true;
        services.put("package", packages = new Packages());
        services.put("activity", activities = new Activities());
        services.put("window", windows = new Windows());
        services.put("input_method", typing = new Typing());
        services.put("textservices", new com.android.internal.textservice.ITextServicesManagerDefault());
        services.put("alarm", new Alarms());
        services.put("content", new Observers());
        services.put("mount", new Storage());
        // Answer "nothing" for now, and say once what was asked.
        services.put("accessibility", new android.view.accessibility.IAccessibilityManagerDefault());
        services.put("audio", new Sounds());
        services.put("notification", notices = new Notices());
        services.put("clipboard", new Device.Clipboard());
        services.put("power", new Device.Power());
        services.put("vibrator", new Device.Motor());
        services.put("search", new android.app.ISearchManagerDefault());
        services.put("connectivity", new Device.Network());
        services.put("phone", new com.android.internal.telephony.ITelephonyDefault());
        services.put("wallpaper", new Wallpaper());
        services.put("statusbar", bar = new Bar());
        services.put("wifi", new android.net.wifi.IWifiManagerDefault());
        services.put("usb", new android.hardware.usb.IUsbManagerDefault());
        services.put("uimode", new android.app.IUiModeManagerDefault());
        for (String app : apps) packages.add(app);
        // An app without an icon, such as the keyboard, has screens that another app opens.
        final Intent icon = intent.length() == 0 ? packages.launchIntent(apps[0]) : null;
        own = packages.named(apps[0]);
        recents = new Recents();
        activities.open(icon != null ? icon : Intent.parseUri(intent, Intent.URI_INTENT_SCHEME));
        android.app.ActivityThread.start();
    }

    static android.content.Context context() { return android.app.ActivityThread.currentActivityThread().getSystemContext(); }

    /** Where parts of Android itself keep their files. */
    public static java.io.File systemFolder() {
        final java.io.File folder = new java.io.File(data, "system");
        folder.mkdirs();
        return folder;
    }

    /** What is due on the main thread; not more than one picture. */
    public static void frame() {
        windows.drawn = false;
        for (int n = 0; n < 2000 && !windows.drawn; ++n) {
            final Message m = queue.next();
            if (m == null || m.getTarget() == null) break;
            m.getTarget().dispatchMessage(m);
            m.recycle();
        }
        windows.show();
    }

    public static void touch(int action, int pointer, float x, float y) { windows.touch(action, pointer, x, y); }
    public static boolean key(int code, boolean down) {
        if (code == android.view.KeyEvent.KEYCODE_HOME) {
            if (down) activities.home();
            return true;
        }
        if (code == android.view.KeyEvent.KEYCODE_APP_SWITCH) {
            try { if (down) bar.toggleRecentApps(); } catch (android.os.RemoteException e) { throw new RuntimeException(e); }
            return true;
        }
        return windows.key(code, down);
    }
    public static void pause() { activities.pause(); }
    public static void resume() { activities.resume(); }

    /** The player turns the phone as the app in front wants it. Whether that was another way than before. */
    static boolean orient(boolean portrait) {
        if (portrait == height >= width) return false;
        final int was = width;
        width = height;
        height = was;
        turn(portrait);
        windows.turned();
        return true;
    }

    public static int rotation() { return width > height ? 1 : 0; }

    static DisplayMetrics metrics() {
        final DisplayMetrics m = new DisplayMetrics();
        m.widthPixels = m.noncompatWidthPixels = width;
        m.heightPixels = m.noncompatHeightPixels = height;
        m.density = m.scaledDensity = m.noncompatDensity = m.noncompatScaledDensity = density;
        m.densityDpi = (int) (density * 160);
        m.xdpi = m.ydpi = m.noncompatXdpi = m.noncompatYdpi = density * 160;
        return m;
    }

    static Configuration configuration() {
        final Configuration c = new Configuration();
        c.setToDefaults();
        c.fontScale = 1;
        try {
            c.fontScale = Float.parseFloat(activities.settings().value("system", "font_scale"));
        } catch (NumberFormatException never) {}
        c.locale = Locale.getDefault();
        c.touchscreen = Configuration.TOUCHSCREEN_FINGER;
        c.keyboard = Configuration.KEYBOARD_NOKEYS;
        c.keyboardHidden = Configuration.KEYBOARDHIDDEN_YES;
        c.hardKeyboardHidden = Configuration.HARDKEYBOARDHIDDEN_YES;
        c.navigation = Configuration.NAVIGATION_NONAV;
        c.navigationHidden = Configuration.NAVIGATIONHIDDEN_YES;
        c.uiMode = Configuration.UI_MODE_TYPE_NORMAL | Configuration.UI_MODE_NIGHT_NO;
        c.orientation = width > height ? Configuration.ORIENTATION_LANDSCAPE : Configuration.ORIENTATION_PORTRAIT;
        c.screenWidthDp = c.compatScreenWidthDp = (int) (width / density);
        c.screenHeightDp = c.compatScreenHeightDp = (int) (height / density);
        c.smallestScreenWidthDp = c.compatSmallestScreenWidthDp = Math.min(c.screenWidthDp, c.screenHeightDp);
        final int small = c.smallestScreenWidthDp, big = Math.max(c.screenWidthDp, c.screenHeightDp);
        c.screenLayout = (small >= 720 ? Configuration.SCREENLAYOUT_SIZE_XLARGE : small >= 480 ? Configuration.SCREENLAYOUT_SIZE_LARGE : Configuration.SCREENLAYOUT_SIZE_NORMAL)
            | (big * 3 / 5 >= small - 1 ? Configuration.SCREENLAYOUT_LONG_YES : Configuration.SCREENLAYOUT_LONG_NO);
        return c;
    }

    static CompatibilityInfo compatibility() { return CompatibilityInfo.DEFAULT_COMPATIBILITY_INFO; }

    /** How large the home screen wants its background: wider than the screen, to move with its pages. */
    private static final class Wallpaper extends android.app.IWallpaperManagerDefault {
        // As Android's home screen asks for it. Another app that shows it runs in a program of its own, where nobody has asked.
        private int width = Math.max(Phone.width * 2, Phone.height), height = Math.max(Phone.width, Phone.height);
        @Override public void setDimensionHints(int w, int h) { width = w; height = h; }
        @Override public int getWidthHint() { return width; }
        @Override public int getHeightHint() { return height; }
        @Override public android.os.ParcelFileDescriptor getWallpaper(android.app.IWallpaperManagerCallback changed, Bundle out) { return null; }   // Android's own picture
        @Override public android.app.WallpaperInfo getWallpaperInfo() { return null; }   // no moving one
    }

    /** The picture that the player has chosen; WallpaperManager reads and writes it. */
    public static java.io.File wallpaper() { return new java.io.File(systemFolder(), "wallpaper"); }
    public static void wallpaperChanged() {
        windows.newWallpaper();
        context().sendBroadcast(new Intent(Intent.ACTION_WALLPAPER_CHANGED));
    }
}
