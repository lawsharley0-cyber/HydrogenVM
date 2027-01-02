package com.hydrogenvm.android;

import android.media.AudioManager;
import android.media.AudioSystem;
import android.media.IAudioServiceDefault;
import android.provider.Settings;

/** How loud each kind of sound is, kept with the settings. The iPhone's own keys set how loud all of it is. */
final class Sounds extends IAudioServiceDefault {
    private static final int[] MOST = { 5, 7, 7, 15, 7, 7, 15, 7, 15, 15 };   // as Android's AudioService
    private static android.content.ContentResolver settings() { return Phone.context().getContentResolver(); }
    private static boolean real(int stream) { return stream >= 0 && stream < Settings.System.VOLUME_SETTINGS.length; }

    @Override public int getStreamMaxVolume(int stream) { return stream >= 0 && stream < MOST.length ? MOST[stream] : 0; }
    @Override public int getStreamVolume(int stream) { return real(stream) ? Settings.System.getInt(settings(), Settings.System.VOLUME_SETTINGS[stream], AudioManager.DEFAULT_STREAM_VOLUME[stream]) : 0; }
    @Override public void setStreamVolume(int stream, int index, int flags) {
        if (real(stream)) Settings.System.putInt(settings(), Settings.System.VOLUME_SETTINGS[stream], Math.max(0, Math.min(index, MOST[stream])));
    }
    @Override public void adjustStreamVolume(int stream, int direction, int flags) { setStreamVolume(stream, getStreamVolume(stream) + direction, flags); }
    @Override public int getRingerMode() { return AudioManager.RINGER_MODE_NORMAL; }
    @Override public int getMode() { return AudioSystem.MODE_NORMAL; }
    @Override public boolean shouldVibrate(int type) { return false; }
}
