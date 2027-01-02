package com.hydrogenvm.android;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.Intent;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;
import android.view.View;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileOutputStream;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.IOException;
import java.util.ArrayList;
import java.util.List;

/** The apps that were open last, newest first, and how they looked. They run in programs of their own, so this is in files. */
final class Recents {
    private static File list() { return new File(Phone.systemFolder(), "recents.txt"); }
    /** HydrogenVM's app puts a game's picture there too (RunView.swift). */
    private static File picture(String app) { return new File(new File(Phone.systemFolder(), "recent"), app); }
    /** Games that the player has swiped away: one that still waits is not to go on. */
    private static File ended() { return new File(Phone.systemFolder(), "ended.txt"); }

    private final ArrayList<String> apps = new ArrayList<String>();
    Recents() {
        try {
            final BufferedReader in = new BufferedReader(new FileReader(list()));
            try { for (String app; (app = in.readLine()) != null; ) if (app.length() > 0) apps.add(app); } finally { in.close(); }
        } catch (java.io.FileNotFoundException none) {
        } catch (IOException e) { android.util.Log.e("Recents", "can't read them", e); }
    }
    private void keep() {
        try {
            final FileWriter out = new FileWriter(list());
            try { for (String app : apps) out.write(app + "\n"); } finally { out.close(); }
        } catch (IOException e) { android.util.Log.e("Recents", "can't keep them", e); }
    }

    void opened(String app) {
        apps.remove(app);
        apps.add(0, app);
        while (apps.size() > 20) picture(apps.remove(apps.size() - 1)).delete();
        keep();
    }

    /** How the app in front looks now, for when it is left. */
    void look(android.os.IBinder token) {
        final Activity front = android.app.ActivityThread.currentActivityThread().getActivity(token);
        if (front == null || front.getWindow() == null) return;
        final View all = front.getWindow().getDecorView();
        if (all.getWidth() == 0 || all.getHeight() == 0) return;
        final android.content.res.Resources r = front.getResources();
        final int w = r.getDimensionPixelSize(com.android.internal.R.dimen.thumbnail_width), h = r.getDimensionPixelSize(com.android.internal.R.dimen.thumbnail_height);
        final float scale = Math.max((float) w / all.getWidth(), (float) h / all.getHeight());
        final Bitmap small = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
        final Canvas on = new Canvas(small);
        on.drawColor(0xff000000);
        on.scale(scale, scale);
        all.draw(on);
        picture(Phone.own).getParentFile().mkdirs();
        try {
            final FileOutputStream out = new FileOutputStream(picture(Phone.own));
            try { small.compress(Bitmap.CompressFormat.PNG, 100, out); } finally { out.close(); }
        } catch (IOException e) { android.util.Log.e("Recents", "can't keep the picture", e); }
    }

    private static int number(String app) { return app.hashCode() & 0x7fffffff; }

    /** The app in front is the first; SystemUI leaves that one out. */
    List<ActivityManager.RecentTaskInfo> tasks(int most) throws android.os.RemoteException {
        final ArrayList<ActivityManager.RecentTaskInfo> out = new ArrayList<ActivityManager.RecentTaskInfo>();
        add(out, Phone.own);
        for (String app : apps) if (out.size() < most && !app.equals(Phone.own)) add(out, app);
        return out;
    }
    private static void add(ArrayList<ActivityManager.RecentTaskInfo> to, String app) throws android.os.RemoteException {
        final Intent icon = Phone.packages.getApplicationInfo(app, 0) == null ? null : Phone.context().getPackageManager().getLaunchIntentForPackage(app);
        if (icon == null && !to.isEmpty()) return;   // it has been removed
        final ActivityManager.RecentTaskInfo one = new ActivityManager.RecentTaskInfo();
        one.id = -1;   // it is started, which for a game that waits means that it goes on
        one.persistentId = number(app);
        one.baseIntent = icon == null ? new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME) : icon;
        to.add(one);
    }
    ActivityManager.TaskThumbnails pictures(int number) {
        final ActivityManager.TaskThumbnails out = new ActivityManager.TaskThumbnails();
        for (String app : apps) if (number(app) == number && picture(app).exists()) out.mainThumbnail = BitmapFactory.decodeFile(picture(app).getPath());
        return out;
    }
    boolean remove(int number) {
        for (String app : apps) if (number(app) == number) {
            apps.remove(app);
            picture(app).delete();
            keep();
            try {
                final FileWriter out = new FileWriter(ended(), true);
                try { out.write(app + "\n"); } finally { out.close(); }
            } catch (IOException e) { android.util.Log.e("Recents", "can't end " + app, e); }
            return true;
        }
        return false;
    }
}
