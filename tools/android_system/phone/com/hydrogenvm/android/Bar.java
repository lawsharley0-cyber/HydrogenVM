package com.hydrogenvm.android;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.os.BatteryManager;
import android.os.Binder;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.RemoteException;
import com.android.internal.statusbar.*;
import java.util.List;

/** Between the apps and Android's own status bar, which is an app too (SystemUI) and runs beside the one in front. */
final class Bar extends IStatusBarServiceDefault {
    private static final String APP = "com.android.systemui";
    IStatusBar shown;
    boolean there;   // or it comes soon
    private final StatusBarIconList icons = new StatusBarIconList();
    private final Handler handler = new Handler(Looper.getMainLooper());
    private IBinder keyboard = new Binder();
    private int off, visibility, keyboardState, keyboardBack;
    private boolean menu;

    void start() throws RemoteException {
        there = Phone.packages.getApplicationInfo(APP, 0) != null;
        if (!there) return;
        icons.defineSlots(Phone.context().getResources().getStringArray(com.android.internal.R.array.config_statusBarIcons));
        Phone.activities.startService(null, new Intent().setComponent(new ComponentName(APP, APP + ".SystemUIService")), null);
        Phone.activities.broadcastIntent(null, new Intent(android.provider.Telephony.Intents.SPN_STRINGS_UPDATED_ACTION).putExtra(android.provider.Telephony.Intents.EXTRA_SHOW_PLMN, true)
            .putExtra(android.provider.Telephony.Intents.EXTRA_PLMN, "HydrogenVM"), null, null, 0, null, null, null, false, true);   // whose phone it is
        minute.run();
    }

    /** What the clock and the battery want to know. */
    private final Runnable minute = new Runnable() {
        @Override public void run() {
            handler.postDelayed(this, 60000 - System.currentTimeMillis() % 60000 + 5);
            final int level = Phone.battery() & 0xff;
            final boolean plugged = (Phone.battery() & 0x100) != 0;
            try {
                Phone.activities.broadcastIntent(null, new Intent(Intent.ACTION_BATTERY_CHANGED).putExtra(BatteryManager.EXTRA_LEVEL, level).putExtra(BatteryManager.EXTRA_SCALE, 100)
                    .putExtra(BatteryManager.EXTRA_PRESENT, true).putExtra(BatteryManager.EXTRA_PLUGGED, plugged ? BatteryManager.BATTERY_PLUGGED_USB : 0)
                    .putExtra(BatteryManager.EXTRA_STATUS, !plugged ? BatteryManager.BATTERY_STATUS_DISCHARGING : level == 100 ? BatteryManager.BATTERY_STATUS_FULL : BatteryManager.BATTERY_STATUS_CHARGING)
                    .putExtra(BatteryManager.EXTRA_HEALTH, BatteryManager.BATTERY_HEALTH_GOOD), null, null, 0, null, null, null, false, true);
                Phone.activities.broadcastIntent(null, new Intent(Intent.ACTION_TIME_TICK), null, null, 0, null, null, null, false, false);
            } catch (RemoteException e) { throw new RuntimeException(e); }
        }
    };

    @Override public void registerStatusBar(IStatusBar bar, StatusBarIconList into, List<IBinder> keys, List<StatusBarNotification> what, int[] switches, List<IBinder> binders) {
        shown = bar;
        into.copyFrom(icons);
        Phone.notices.fill(keys, what);
        switches[0] = off;
        switches[1] = visibility;
        switches[2] = menu ? 1 : 0;
        switches[3] = keyboardState;
        switches[4] = keyboardBack;
        binders.add(keyboard);
    }

    private int slot(String name) {
        final int at = icons.getSlotIndex(name);
        if (at < 0) throw new SecurityException("invalid status bar icon slot: " + name);
        return at;
    }
    @Override public void setIcon(String name, String from, int id, int level, String says) throws RemoteException {
        final int at = slot(name);
        final StatusBarIcon icon = new StatusBarIcon(from, id, level, 0, says);
        icons.setIcon(at, icon);
        if (shown != null) shown.setIcon(at, icon);
    }
    @Override public void setIconVisibility(String name, boolean visible) throws RemoteException {
        final int at = slot(name);
        final StatusBarIcon icon = icons.getIcon(at);
        if (icon == null || icon.visible == visible) return;
        icon.visible = visible;
        if (shown != null) shown.setIcon(at, icon);
    }
    @Override public void removeIcon(String name) throws RemoteException {
        final int at = slot(name);
        icons.removeIcon(at);
        if (shown != null) shown.removeIcon(at);
    }
    @Override public void disable(int what, IBinder by, String from) throws RemoteException {
        off = what;
        if (shown != null) shown.disable(what);
    }
    @Override public void setSystemUiVisibility(int now) throws RemoteException {
        if (visibility == now) return;
        visibility = now;
        if (shown != null) shown.setSystemUiVisibility(now);
    }
    @Override public void topAppWindowChanged(boolean now) throws RemoteException {
        menu = now;
        if (shown != null) shown.topAppWindowChanged(now);
    }
    @Override public void setImeWindowStatus(IBinder token, int state, int back) throws RemoteException {
        keyboard = token;
        keyboardState = state;
        keyboardBack = back;
        if (shown != null) shown.setImeWindowStatus(token, state, back);
    }
    @Override public void expand() throws RemoteException { if (shown != null) shown.animateExpand(); }
    @Override public void collapse() throws RemoteException { if (shown != null) shown.animateCollapse(); }
    @Override public void toggleRecentApps() throws RemoteException { if (shown != null) shown.toggleRecentApps(); }
    @Override public void onPanelRevealed() {}
    @Override public void onNotificationClick(String from, String tag, int id) throws RemoteException { Phone.notices.clicked(from, tag, id); }
    @Override public void onNotificationClear(String from, String tag, int id) throws RemoteException { Phone.notices.cleared(from, tag, id); }
    @Override public void onNotificationError(String from, String tag, int id, int uid, int pid, String why) throws RemoteException {
        android.util.Log.w("Bar", "a notification of " + from + " can't be shown: " + why);
        Phone.notices.failed(from, tag, id);
    }
    @Override public void onClearAllNotifications() throws RemoteException { Phone.notices.clear(); }
}
