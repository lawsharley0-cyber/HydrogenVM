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
        boolean running, leaving, stopped;
        int code;
        Intent answer;
    }
    private final ArrayList<Record> stack = new ArrayList<Record>();
    private Record next;    // waits until the one in front has paused
    private Record first;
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
        broadcastIntent(null, new Intent(Intent.ACTION_BOOT_COMPLETED), null, null, 0, null, null, null, false, false);
    }

    private ContentProviderHolder settings;
    @Override public synchronized ContentProviderHolder getContentProvider(IApplicationThread caller, String name) throws RemoteException {
        if (name.equals(android.provider.Settings.AUTHORITY)) {
            if (settings == null) {
                final SettingsStore store = new SettingsStore();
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

    private void launch(Record r) throws RemoteException {
        next = null;
        if (!stack.contains(r)) stack.add(r);
        r.running = true;
        app.scheduleLaunchActivity(r.intent, r, ++count, r.info, Phone.configuration(), Phone.compatibility(), r.state, null, null, false, true, null, null, false);
    }

    @Override public void publishContentProviders(IApplicationThread caller, java.util.List<ContentProviderHolder> made) {}   // ActivityThread, the only one who asks, has them

    @Override public int startActivity(IApplicationThread caller, Intent intent, String type, Uri[] granted, int mode, IBinder resultTo, String who, int request,
            boolean onlyIfNeeded, boolean debug, String profile, ParcelFileDescriptor fd, boolean stop) throws RemoteException {
        final Record r = made(intent), before = top();
        if (r == null) return intent.getComponent() != null ? START_CLASS_NOT_FOUND : START_INTENT_NOT_RESOLVED;
        if (request >= 0 && resultTo instanceof Record) {
            r.askedBy = (Record) resultTo;
            r.request = request;
        }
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
        app.scheduleDestroyActivity(r, true, 0);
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
            else if (below == null) Phone.exit();
            else bring(below);
        } else if (next != null) {
            launch(next);
            r.stopped = true;
            app.scheduleStopActivity(r, false, 0);
        }
    }

    private void bring(Record r) throws RemoteException {
        if (r.running) return;
        r.running = true;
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
    @Override public void activityStopped(IBinder token, Bundle state, Bitmap picture, CharSequence text) { ((Record) token).state = state; }
    @Override public void activityDestroyed(IBinder token) {}
    @Override public boolean willActivityBeVisible(IBinder token) { return next == null && token == top(); }
    @Override public ComponentName getActivityClassForToken(IBinder token) { return ((Record) token).intent.getComponent(); }
    @Override public String getPackageForToken(IBinder token) { return ((Record) token).info.packageName; }
    @Override public ComponentName getCallingActivity(IBinder token) { final Record by = ((Record) token).askedBy; return by == null ? null : by.intent.getComponent(); }
    @Override public String getCallingPackage(IBinder token) { final Record by = ((Record) token).askedBy; return by == null ? null : by.info.packageName; }
    @Override public int getRequestedOrientation(IBinder token) { return ((Record) token).orientation; }
    @Override public void setRequestedOrientation(IBinder token, int orientation) { ((Record) token).orientation = orientation; }
    @Override public Configuration getConfiguration() { return Phone.configuration(); }
    @Override public boolean testIsSystemReady() { return true; }
    @Override public void overridePendingTransition(IBinder token, String name, int in, int out) {}
}
