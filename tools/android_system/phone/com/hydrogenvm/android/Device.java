package com.hydrogenvm.android;

import android.content.ClipData;
import android.content.ClipDescription;
import android.content.IClipboardDefault;
import android.content.IOnPrimaryClipChangedListener;
import android.net.ConnectivityManager;
import android.net.IConnectivityManagerDefault;
import android.net.NetworkInfo;
import android.os.IBinder;
import android.os.IPowerManagerDefault;
import android.os.IVibratorServiceDefault;
import android.os.RemoteException;
import android.os.WorkSource;
import android.provider.Settings;
import java.util.ArrayList;

/** The phone itself: its screen, motor, clipboard and network. */
final class Device {
    private Device() {}

    /** The screen is on as long as anything here runs, so nobody has to hold it awake. */
    static final class Power extends IPowerManagerDefault {
        @Override public boolean isScreenOn() { return true; }
        @Override public void acquireWakeLock(int flags, IBinder lock, String tag, WorkSource source) {}
        @Override public void updateWakeLockWorkSource(IBinder lock, WorkSource source) {}
        @Override public void releaseWakeLock(IBinder lock, int flags) {}
        @Override public int getSupportedWakeLockFlags() { return 0x1f; }   // partial, dim, bright and full
        @Override public void userActivity(long when, boolean noChangeLights) {}
        @Override public void userActivityWithForce(long when, boolean noChangeLights, boolean force) {}
    }

    /** What Vibrator asks for, when the player has vibration on. */
    static final class Motor extends IVibratorServiceDefault {
        private static final int LONGEST = 60000;   // a game that means "until I say stop" asks for more than that

        @Override public boolean hasVibrator() { return Phone.hasMotor(); }
        @Override public void vibrate(long ms, IBinder token) { if (ms > 0) Phone.buzz(new int[] {0, (int) Math.min(ms, LONGEST)}, -1); }
        @Override public void vibratePattern(long[] pattern, int repeat, IBinder token) {
            final int[] all = new int[Math.min(pattern.length, 1000)];
            boolean lasts = false, buzzes = false;
            for (int i = 0; i < all.length; i++) {
                all[i] = (int) Math.max(0, Math.min(pattern[i], LONGEST));
                lasts |= all[i] > 0;
                buzzes |= all[i] > 0 && i % 2 == 1;
            }
            if (!lasts) return;   // Android doesn't play one without any length
            Phone.buzz(buzzes ? all : new int[0], repeat < all.length ? repeat : -1);   // pauses alone silence what buzzed before
        }
        @Override public void cancelVibrate(IBinder token) { Phone.buzz(new int[0], -1); }

        /** The short tick of a key or a long press. */
        static boolean tick(boolean always) {
            if (!Phone.hasMotor()) return false;
            if (!always && Settings.System.getInt(Phone.context().getContentResolver(), Settings.System.HAPTIC_FEEDBACK_ENABLED, 0) == 0) return false;
            Phone.buzz(new int[] {0, 20}, -1);
            return true;
        }
    }

    /** What was copied stays until this program ends. */
    static final class Clipboard extends IClipboardDefault {
        private final ArrayList<IOnPrimaryClipChangedListener> listeners = new ArrayList<IOnPrimaryClipChangedListener>();
        private ClipData clip;

        @Override public void setPrimaryClip(ClipData now) throws RemoteException {
            if (now != null && now.getItemCount() == 0) throw new IllegalArgumentException("No items");
            final ArrayList<IOnPrimaryClipChangedListener> told;
            synchronized (this) {
                clip = now;
                told = new ArrayList<IOnPrimaryClipChangedListener>(listeners);
            }
            for (IOnPrimaryClipChangedListener to : told) to.dispatchPrimaryClipChanged();
        }
        @Override public synchronized ClipData getPrimaryClip(String app) { return clip; }
        @Override public synchronized ClipDescription getPrimaryClipDescription() { return clip == null ? null : clip.getDescription(); }
        @Override public synchronized boolean hasPrimaryClip() { return clip != null; }
        @Override public synchronized boolean hasClipboardText() {
            final CharSequence text = clip == null ? null : clip.getItemAt(0).getText();
            return text != null && text.length() > 0;
        }
        @Override public synchronized void addPrimaryClipChangedListener(IOnPrimaryClipChangedListener to) { listeners.add(to); }
        @Override public synchronized void removePrimaryClipChangedListener(IOnPrimaryClipChangedListener to) {
            for (int i = listeners.size(); --i >= 0; ) if (listeners.get(i).asBinder() == to.asBinder()) listeners.remove(i);
        }
    }

    /** One Wi-Fi: connected when the player lets the game use the internet. */
    static final class Network extends IConnectivityManagerDefault {
        private static NetworkInfo wifi() {
            final boolean online = Phone.online();
            final NetworkInfo info = new NetworkInfo(ConnectivityManager.TYPE_WIFI, 0, "WIFI", "");
            info.setIsAvailable(online);
            info.setDetailedState(online ? NetworkInfo.DetailedState.CONNECTED : NetworkInfo.DetailedState.DISCONNECTED, null, null);
            return info;
        }
        @Override public boolean isNetworkSupported(int type) { return type == ConnectivityManager.TYPE_WIFI; }
        @Override public NetworkInfo getActiveNetworkInfo() { return Phone.online() ? wifi() : null; }
        @Override public NetworkInfo getNetworkInfo(int type) { return isNetworkSupported(type) ? wifi() : null; }
        @Override public NetworkInfo[] getAllNetworkInfo() { return new NetworkInfo[] {wifi()}; }
        @Override public int getNetworkPreference() { return ConnectivityManager.TYPE_WIFI; }
        @Override public boolean getMobileDataEnabled() { return false; }
        @Override public android.net.ProxyProperties getProxy() { return null; }
        @Override public android.net.ProxyProperties getGlobalProxy() { return null; }
    }
}
