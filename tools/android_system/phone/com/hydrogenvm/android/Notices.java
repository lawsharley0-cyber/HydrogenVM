package com.hydrogenvm.android;

import android.app.INotificationManagerDefault;
import android.app.ITransientNotification;
import android.app.Notification;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.net.Uri;
import android.os.Binder;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.RemoteException;
import com.android.internal.statusbar.StatusBarNotification;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStreamWriter;
import java.util.ArrayList;
import java.util.List;

/** Notifications and the short messages at the bottom (Toast). Every app runs in a program of its own, so notifications are kept in a file too. */
final class Notices extends INotificationManagerDefault {
    static final class One extends Binder {
        StatusBarNotification what;
    }
    private final ArrayList<One> all = new ArrayList<One>();
    private final Handler handler = new Handler(Looper.getMainLooper());
    private boolean loaded;

    private static File file() { return new File(Phone.systemFolder(), "notifications.txt"); }
    private static String in(CharSequence text) { return text == null ? "-" : "=" + Uri.encode(text.toString()); }
    private static String out(String text) { return text.startsWith("=") ? Uri.decode(text.substring(1)) : null; }
    private static String nothing(String text) { return text == null ? "" : text; }

    private void keep() {
        final StringBuilder text = new StringBuilder();
        for (One one : all) {
            final Notification n = one.what.notification;
            final Messages.Sent opens = Phone.activities.sent(n.contentIntent);
            text.append(one.what.pkg).append('\t').append(in(one.what.tag)).append('\t').append(one.what.id).append('\t').append(n.when).append('\t').append(n.icon)
                .append('\t').append(n.iconLevel).append('\t').append(n.number).append('\t').append(n.flags).append('\t').append(in(n.tickerText)).append('\t')
                .append(in(n.title != null ? n.title : n.tickerText)).append('\t').append(in(n.text)).append('\t')
                .append(opens == null ? 0 : opens.type).append('\t').append(opens == null ? 0 : opens.request).append('\t').append(in(opens == null ? null : opens.intent)).append('\n');
        }
        try {
            final File made = new File(file() + ".new");
            final OutputStreamWriter to = new OutputStreamWriter(new FileOutputStream(made), "UTF-8");
            try { to.write(text.toString()); } finally { to.close(); }
            if (!made.renameTo(file())) throw new IOException("can't rename " + made);
        } catch (IOException e) { android.util.Log.e("Notices", "can't keep them", e); }
    }

    /** What other apps and games have left. */
    private void load() {
        if (loaded) return;
        loaded = true;
        try {
            final BufferedReader from = new BufferedReader(new InputStreamReader(new FileInputStream(file()), "UTF-8"));
            try {
                for (String line; (line = from.readLine()) != null; ) {
                    try { add(line.split("\t")); } catch (Exception bad) { android.util.Log.w("Notices", "left out: " + line, bad); }   // of an app that is gone, for one
                }
            } finally { from.close(); }
        } catch (java.io.FileNotFoundException none) {
        } catch (IOException e) { android.util.Log.e("Notices", "can't read them", e); }
    }
    private void add(String[] v) throws Exception {
        final Context its = Phone.context().createPackageContext(v[0], 0);
        final Notification n = new Notification(Integer.parseInt(v[4]), out(v[8]), Long.parseLong(v[3]));
        if (n.icon == 0) n.icon = its.getApplicationInfo().icon;
        if (n.icon == 0) n.icon = android.R.drawable.sym_def_app_icon;   // a game without one
        n.iconLevel = Integer.parseInt(v[5]);
        n.number = Integer.parseInt(v[6]);
        n.flags = Integer.parseInt(v[7]);
        final int type = Integer.parseInt(v[11]), request = Integer.parseInt(v[12]);
        final String uri = out(v[13]);
        final Intent opens = uri == null ? type == 0 ? its.getPackageManager().getLaunchIntentForPackage(v[0]) : null : Intent.parseUri(uri, Intent.URI_INTENT_SCHEME);
        final PendingIntent then = opens == null ? null : type == android.app.ActivityManagerNative.INTENT_SENDER_BROADCAST ? PendingIntent.getBroadcast(its, request, opens, 0)
            : type == android.app.ActivityManagerNative.INTENT_SENDER_SERVICE ? PendingIntent.getService(its, request, opens, 0) : PendingIntent.getActivity(its, request, opens, 0);
        n.setLatestEventInfo(its, nothing(out(v[9])), nothing(out(v[10])), then);
        final One one = new One();
        one.what = new StatusBarNotification(v[0], Integer.parseInt(v[2]), out(v[1]), 0, 0, n);
        one.what.priority = (n.flags & Notification.FLAG_ONGOING_EVENT) != 0 ? StatusBarNotification.PRIORITY_ONGOING : StatusBarNotification.PRIORITY_NORMAL;
        all.add(one);
    }

    synchronized void fill(List<IBinder> keys, List<StatusBarNotification> what) {
        load();
        for (One one : all) { keys.add(one); what.add(one.what); }
    }
    private One of(String from, String tag, int id) {
        load();
        for (One one : all) if (one.what.id == id && one.what.pkg.equals(from) && (tag == null ? one.what.tag == null : tag.equals(one.what.tag))) return one;
        return null;
    }

    @Override public void enqueueNotification(String from, int id, Notification n, int[] got) throws RemoteException { enqueueNotificationWithTag(from, null, id, n, got); }
    @Override public void enqueueNotificationWithTag(String from, String tag, int id, Notification n, int[] got) throws RemoteException {
        enqueueNotificationWithTagPriority(from, tag, id, (n.flags & Notification.FLAG_ONGOING_EVENT) != 0 ? StatusBarNotification.PRIORITY_ONGOING : StatusBarNotification.PRIORITY_NORMAL, n, got);
    }
    @Override public synchronized void enqueueNotificationWithTagPriority(String from, String tag, int id, int priority, Notification n, int[] got) throws RemoteException {
        if (n.icon != 0 && n.contentView == null) throw new IllegalArgumentException("contentView required: pkg=" + from + " id=" + id + " notification=" + n);
        if ((n.flags & Notification.FLAG_FOREGROUND_SERVICE) != 0) n.flags |= Notification.FLAG_ONGOING_EVENT | Notification.FLAG_NO_CLEAR;
        got[0] = id;
        One one = of(from, tag, id);
        if (n.icon == 0) {
            if (one != null) remove(one, false);
            return;
        }
        final boolean known = one != null;
        if (!known) all.add(one = new One());
        one.what = new StatusBarNotification(from, id, tag, 0, 0, n);
        one.what.priority = priority;
        keep();
        if (Phone.bar.shown == null) return;
        if (known) Phone.bar.shown.updateNotification(one, one.what);
        else Phone.bar.shown.addNotification(one, one.what);
    }
    private void remove(One one, boolean tell) throws RemoteException {
        all.remove(one);
        keep();
        if (Phone.bar.shown != null) Phone.bar.shown.removeNotification(one);
        final PendingIntent then = one.what.notification.deleteIntent;
        if (tell && then != null) try { then.send(); } catch (PendingIntent.CanceledException gone) {}
    }
    @Override public void cancelNotification(String from, int id) throws RemoteException { cancelNotificationWithTag(from, null, id); }
    @Override public synchronized void cancelNotificationWithTag(String from, String tag, int id) throws RemoteException {
        final One one = of(from, tag, id);
        if (one != null && (one.what.notification.flags & Notification.FLAG_FOREGROUND_SERVICE) == 0) remove(one, false);
    }
    @Override public synchronized void cancelAllNotifications(String from) throws RemoteException {
        load();
        for (One one : new ArrayList<One>(all)) if (one.what.pkg.equals(from) && (one.what.notification.flags & Notification.FLAG_FOREGROUND_SERVICE) == 0) remove(one, false);
    }

    // ----- what the player does with them -----

    synchronized void clicked(String from, String tag, int id) throws RemoteException {
        final One one = of(from, tag, id);
        if (one != null && (one.what.notification.flags & (Notification.FLAG_AUTO_CANCEL | Notification.FLAG_FOREGROUND_SERVICE)) == Notification.FLAG_AUTO_CANCEL) remove(one, false);
    }
    synchronized void cleared(String from, String tag, int id) throws RemoteException {
        final One one = of(from, tag, id);
        if (one != null && one.what.isClearable()) remove(one, true);
    }
    synchronized void failed(String from, String tag, int id) throws RemoteException {
        final One one = of(from, tag, id);
        if (one != null) remove(one, false);
    }
    synchronized void clear() throws RemoteException {
        for (One one : new ArrayList<One>(all)) if (one.what.isClearable()) remove(one, true);
    }

    // ----- Toast -----

    private final class Brief implements Runnable {
        ITransientNotification it;
        int length;
        @Override public void run() { end(this); }   // its time is over
    }
    private final ArrayList<Brief> toasts = new ArrayList<Brief>();

    @Override public synchronized void enqueueToast(String from, ITransientNotification it, int length) throws RemoteException {
        for (Brief one : toasts) if (one.it.asBinder() == it.asBinder()) {
            one.length = length;
            if (one == toasts.get(0)) show();
            return;
        }
        final Brief one = new Brief();
        one.it = it;
        one.length = length;
        toasts.add(one);
        if (toasts.size() == 1) show();
    }
    @Override public synchronized void cancelToast(String from, ITransientNotification it) {
        for (Brief one : new ArrayList<Brief>(toasts)) if (one.it.asBinder() == it.asBinder()) end(one);
    }
    private void show() throws RemoteException {
        final Brief one = toasts.get(0);
        handler.removeCallbacks(one);
        one.it.show();
        handler.postDelayed(one, one.length == android.widget.Toast.LENGTH_LONG ? 3500 : 2000);
    }
    private synchronized void end(Brief one) {
        handler.removeCallbacks(one);
        final boolean first = toasts.indexOf(one) == 0;
        toasts.remove(one);
        if (!first) return;
        try {
            one.it.hide();
            if (!toasts.isEmpty()) show();
        } catch (RemoteException e) { throw new RuntimeException(e); }
    }
}
