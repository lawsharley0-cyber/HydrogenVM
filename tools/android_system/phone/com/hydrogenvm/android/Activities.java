package com.hydrogenvm.android;

import android.app.*;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.content.pm.ProviderInfo;
import android.content.pm.ResolveInfo;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.net.Uri;
import android.os.Bundle;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;
import android.os.RemoteException;
import android.util.Log;
import java.util.ArrayList;
import java.util.Collections;

/** Which screen (activity) is in front. One program holds them all, and Android's own ActivityThread runs them. */
final class Activities extends Services {
    private static final class Record extends android.os.Binder {
        Intent intent;
        ActivityInfo info;
        Record askedBy;
        int request = -1, orientation;
        Bundle state;
        boolean opened, running, leaving, stopped, portrait;   // and how the screen was when it was last seen
        int code;
        Intent answer;
    }
    private final ArrayList<Record> stack = new ArrayList<Record>();
    private Record next;    // waits until the one in front has paused
    private Record first;
    private Record other;   // another app's, opened once the one in front has stopped
    private int count;

    private Record top() { return stack.isEmpty() ? null : stack.get(stack.size() - 1); }

    void open(Intent intent) { first = made(intent); }

    private Record made(Intent intent) {
        final ResolveInfo found = Phone.packages.resolveIntent(intent, intent.getType(), PackageManager.GET_META_DATA);
        if (found == null) return null;
        final Record r = new Record();
        r.info = found.activityInfo;
        r.intent = new Intent(intent).setComponent(new ComponentName(r.info.packageName, r.info.name));
        r.orientation = r.info.screenOrientation;
        return r;
    }

    @Override public void attachApplication(IApplicationThread thread) throws RemoteException {
        final ApplicationInfo info = first.info.applicationInfo;
        thread.bindApplication(info.processName, info, Phone.packages.providers(info.packageName), null, null, null, false, null, null, IApplicationThread.DEBUG_OFF, false, false,
            Phone.configuration(), Phone.compatibility(), null, new Bundle());
        attached(thread);
        launch(first);
        Phone.bar.start();
        broadcastIntent(null, new Intent(Intent.ACTION_BOOT_COMPLETED), null, null, 0, null, null, null, false, false);
        if (Phone.own.equals("com.android.launcher")) Shortcuts.update(ActivityThread.currentActivityThread().getSystemContext());
    }

    private final SettingsStore store = new SettingsStore();
    SettingsStore settings() { return store; }
    private ContentProviderHolder settings;
    @Override public synchronized ContentProviderHolder getContentProvider(IApplicationThread caller, String name) throws RemoteException {
        if (name.equals(android.provider.Settings.AUTHORITY)) {
            if (settings == null) {
                final ContentProviderHolder one = new ContentProviderHolder(SettingsStore.info());
                store.attachInfo(ActivityThread.currentActivityThread().getSystemContext(), one.info);
                one.provider = store.getIContentProvider();
                one.noReleaseNeeded = true;
                settings = one;
            }
            return settings;
        }
        final ProviderInfo info = Phone.packages.provider(name);
        if (info == null) Phone.missing("content provider " + name);
        return info == null ? null : new ContentProviderHolder(info);   // ActivityThread makes it, here in this program
    }

    /** To the home screen, if there is one. */
    void home() {
        try { closeSystemDialogs("homekey"); } catch (RemoteException e) { throw new RuntimeException(e); }
        final Intent intent = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        try {
            if (Phone.packages.resolveIntent(intent, null, 0) != null) startActivity(null, intent, null, null, 0, null, null, -1, false, false, null, null, false);
        } catch (RemoteException e) { throw new RuntimeException(e); }
    }
    @Override public void closeSystemDialogs(String why) throws RemoteException {
        Phone.windows.closeSystemDialogs(why);
        broadcastIntent(null, new Intent(Intent.ACTION_CLOSE_SYSTEM_DIALOGS).putExtra("reason", why), null, null, 0, null, null, null, false, false);
    }
    private static void open(Record r) {
        if (!r.intent.hasCategory(Intent.CATEGORY_HOME) && !r.info.packageName.equals("com.hydrogenvm.leave")) Phone.recents.opened(r.info.packageName);
        Phone.open(r.info.applicationInfo.sourceDir, r.intent.toUri(Intent.URI_INTENT_SCHEME));
    }
    /** Another app opens in a program of its own, unless it was handed objects, as the Clock is for an alarm that goes off: those can't leave this one. */
    private static boolean others(Record r) { return !r.info.packageName.equals(Phone.own) && !(Packages.runs(r.info.applicationInfo) && handed(r.intent)); }
    private static boolean handed(Intent intent) {
        final Bundle extras = intent.getExtras();
        if (extras != null) for (String name : extras.keySet()) {
            final Object it = extras.get(name);
            if (it != null && !(it instanceof String || it instanceof Number || it instanceof Boolean || it instanceof Character)) return true;
        }
        return false;
    }

    /** An activity that there is to be only one of gets the intent instead of being made again. */
    private boolean known(Record wanted) throws RemoteException {
        final int mode = wanted.info.launchMode;
        final boolean one = mode == ActivityInfo.LAUNCH_SINGLE_TASK || mode == ActivityInfo.LAUNCH_SINGLE_INSTANCE || (wanted.intent.getFlags() & Intent.FLAG_ACTIVITY_CLEAR_TOP) != 0;
        if (!one && mode != ActivityInfo.LAUNCH_SINGLE_TOP && (wanted.intent.getFlags() & Intent.FLAG_ACTIVITY_SINGLE_TOP) == 0) return false;
        for (int i = stack.size(); --i >= (one ? 0 : stack.size() - 1); ) {
            final Record r = stack.get(i);
            if (!r.intent.getComponent().equals(wanted.intent.getComponent()) || r.leaving) continue;
            while (top() != r) {
                final Record above = top();
                if (above.running) app.schedulePauseActivity(above, true, false, 0);
                above.leaving = true;
                above.running = false;
                gone(above);
            }
            if (r.opened) app.scheduleNewIntent(Collections.singletonList(wanted.intent), r);
            else r.intent = wanted.intent;
            bring(r);
            return true;
        }
        return false;
    }

    private void launch(Record r) throws RemoteException {
        next = null;
        if (others(r)) {
            open(r);
            return;
        }
        if (!stack.contains(r)) stack.add(r);
        r.opened = r.running = true;
        turn(r);
        app.scheduleLaunchActivity(r.intent, r, ++count, r.info, Phone.configuration(), Phone.compatibility(), r.state, null, null, false, true, null, null, false);
    }

    @Override public void publishContentProviders(IApplicationThread caller, java.util.List<ContentProviderHolder> made) {}   // ActivityThread, the only one who asks, has them

    @Override public int startActivity(IApplicationThread caller, Intent intent, String type, Uri[] granted, int mode, IBinder resultTo, String who, int request,
            boolean onlyIfNeeded, boolean debug, String profile, ParcelFileDescriptor fd, boolean stop) throws RemoteException {
        final Record r = made(intent), before = top();
        if (r == null) return intent.getComponent() != null ? START_CLASS_NOT_FOUND : START_INTENT_NOT_RESOLVED;
        if (!others(r) && known(r)) return START_DELIVERED_TO_TOP;
        if (request >= 0 && others(r)) Phone.missing("an answer from another app, " + r.info.packageName);
        else if (request >= 0 && resultTo instanceof Record) {
            r.askedBy = (Record) resultTo;
            r.request = request;
        }
        if (before != null && before.running) {
            if (others(r) && !Phone.own.equals("com.android.launcher")) Phone.recents.look(before);
            next = r;
            app.schedulePauseActivity(before, false, true, 0);
        } else {
            launch(r);
        }
        return START_SUCCESS;
    }

    /** The last one opens. The others lie under it, and are made when the player comes back to them. */
    @Override public int startActivities(IApplicationThread caller, Intent[] intents, String[] types, IBinder resultTo) throws RemoteException {
        final Record before = top();
        int at = stack.size();
        for (int i = 0; i < intents.length - 1; ++i) {
            final Record r = made(intents[i]);
            if (r == null) return START_CLASS_NOT_FOUND;
            if (!others(r)) stack.add(at++, r);
        }
        final Intent last = intents[intents.length - 1];
        final Record r = made(last);
        if (r == null) return START_CLASS_NOT_FOUND;
        if (before != null && before.running) {
            next = r;
            app.schedulePauseActivity(before, false, true, 0);
        } else {
            launch(r);
        }
        return START_SUCCESS;
    }

    @Override public boolean finishActivity(IBinder token, int code, Intent data) throws RemoteException {
        final Record r = (Record) token;
        if (r.leaving) return true;
        r.leaving = true;
        r.code = code;
        r.answer = data;
        if (r == top() && r.running) app.schedulePauseActivity(r, true, false, 0);
        else gone(r);
        return true;
    }

    private void gone(Record r) throws RemoteException {
        stack.remove(r);
        if (r.opened) app.scheduleDestroyActivity(r, true, 0);
        if (r.askedBy != null && stack.contains(r.askedBy))
            app.scheduleSendResult(r.askedBy, Collections.singletonList(new ResultInfo(null, r.request, r.code, r.answer)));
    }

    @Override public void activityPaused(IBinder token) throws RemoteException {
        final Record r = (Record) token;
        r.running = false;
        if (r.leaving) {
            gone(r);
            final Record below = top();
            if (next != null) launch(next);
            else if (below != null) bring(below);   // else see activityDestroyed
        } else if (next != null) {
            if (others(next)) other = next;
            else launch(next);
            next = null;
            r.stopped = true;
            app.scheduleStopActivity(r, false, 0);   // it saves what it wants to keep
        }
    }

    /** The screen as an activity wants it: upright unless it asks for the other way. */
    private void turn(Record r) throws RemoteException {
        int wanted = r.orientation;
        for (int i = stack.indexOf(r); wanted == ActivityInfo.SCREEN_ORIENTATION_BEHIND && --i >= 0; ) wanted = stack.get(i).orientation;
        final boolean across = wanted == ActivityInfo.SCREEN_ORIENTATION_LANDSCAPE || wanted == ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
            || wanted == ActivityInfo.SCREEN_ORIENTATION_REVERSE_LANDSCAPE;
        r.portrait = !across;
        if (Phone.orient(!across)) app.scheduleConfigurationChanged(Phone.configuration());
    }
    /** The same for one that has been on the screen before. Whether it was started anew for that. */
    private boolean turnAgain(Record r) throws RemoteException {
        final boolean was = r.portrait;
        turn(r);
        if (r.portrait == was) return false;
        final int change = ActivityInfo.CONFIG_ORIENTATION | ActivityInfo.CONFIG_SCREEN_SIZE;
        if ((r.info.getRealConfigChanged() & change) == change) {
            app.scheduleActivityConfigurationChanged(r);
            return false;
        }
        app.scheduleRelaunchActivity(r, null, null, change, false, Phone.configuration());
        return true;
    }

    private void bring(Record r) throws RemoteException {
        if (r.running) return;
        if (!r.opened) {
            launch(r);
            return;
        }
        r.running = true;
        if (turnAgain(r)) {
            r.stopped = false;
            return;
        }
        if (r.stopped) app.scheduleWindowVisibility(r, true);
        r.stopped = false;
        app.scheduleResumeActivity(r, true);
    }

    void pause() {
        try {
            final Record r = top();
            if (r != null && r.running && app != null) app.schedulePauseActivity(r, false, true, 0);
        } catch (RemoteException e) { throw new RuntimeException(e); }
    }
    void resume() {
        try {
            if (top() != null && app != null) bring(top());
        } catch (RemoteException e) { throw new RuntimeException(e); }
    }

    @Override public void activityIdle(IBinder token, Configuration config, boolean stop) {}
    @Override public void activityStopped(IBinder token, Bundle state, Bitmap picture, CharSequence text) {
        ((Record) token).state = state;
        if (other != null) open(other);
        other = null;
    }
    @Override public void activityDestroyed(IBinder token) {
        if (!stack.isEmpty() || next != null || other != null) return;
        final Record home = made(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME));
        if (home != null && others(home)) open(home);
        else Phone.exit();
    }
    @Override public boolean willActivityBeVisible(IBinder token) { return next == null && token == top(); }
    @Override public ComponentName getActivityClassForToken(IBinder token) { return ((Record) token).intent.getComponent(); }
    @Override public String getPackageForToken(IBinder token) { return ((Record) token).info.packageName; }
    @Override public ComponentName getCallingActivity(IBinder token) { final Record by = ((Record) token).askedBy; return by == null ? null : by.intent.getComponent(); }
    @Override public String getCallingPackage(IBinder token) { final Record by = ((Record) token).askedBy; return by == null ? null : by.info.packageName; }
    @Override public int getRequestedOrientation(IBinder token) { return ((Record) token).orientation; }
    @Override public void setRequestedOrientation(IBinder token, int orientation) throws RemoteException {
        final Record r = (Record) token;
        r.orientation = orientation;
        if (r == top() && r.running) turnAgain(r);
    }
    /** Settings chose another size of letters. */
    @Override public void updatePersistentConfiguration(Configuration wanted) throws RemoteException {
        android.provider.Settings.System.putFloat(Phone.context().getContentResolver(), android.provider.Settings.System.FONT_SCALE, wanted.fontScale);
        app.scheduleConfigurationChanged(Phone.configuration());
        final Record front = top();
        for (Record r : stack) r.portrait = r != front && r.portrait;
        if (front != null && front.running) {
            turn(front);
            app.scheduleRelaunchActivity(front, null, null, ActivityInfo.CONFIG_FONT_SCALE, false, Phone.configuration());
        }
    }
    @Override public java.util.List<ActivityManager.RecentTaskInfo> getRecentTasks(int most, int flags) throws RemoteException { return Phone.recents.tasks(most); }
    @Override public ActivityManager.TaskThumbnails getTaskThumbnails(int id) { return Phone.recents.pictures(id); }
    @Override public boolean removeTask(int id, int flags) { return Phone.recents.remove(id); }
    @Override public int checkPermission(String permission, int pid, int uid) { return Phone.packages.may(permission) ? 0 : -1; }
    @Override public Configuration getConfiguration() { return Phone.configuration(); }
    @Override public boolean testIsSystemReady() { return true; }
    @Override public void overridePendingTransition(IBinder token, String name, int in, int out) {}

    @Override public android.content.pm.ConfigurationInfo getDeviceConfigurationInfo() {
        final android.content.pm.ConfigurationInfo info = new android.content.pm.ConfigurationInfo();
        info.reqTouchScreen = android.content.res.Configuration.TOUCHSCREEN_FINGER;
        info.reqGlEsVersion = 0x20000;
        return info;
    }
    @Override public void getMemoryInfo(ActivityManager.MemoryInfo out) {
        out.availMem = 512L << 20;   // as the engine tells libraries
        out.threshold = 64L << 20;
        out.lowMemory = false;
    }
}
