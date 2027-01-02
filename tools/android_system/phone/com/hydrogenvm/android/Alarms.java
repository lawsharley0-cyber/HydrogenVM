package com.hydrogenvm.android;

import android.app.AlarmManager;
import android.app.IAlarmManagerDefault;
import android.app.PendingIntent;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import java.util.ArrayList;

/** Alarms go off while HydrogenVM runs; one whose time passed while it didn't is gone, as after a phone was off. */
final class Alarms extends IAlarmManagerDefault {
    private final class Alarm implements Runnable {
        int type;
        long at, every;
        PendingIntent what;

        private long now() { return type == AlarmManager.RTC || type == AlarmManager.RTC_WAKEUP ? System.currentTimeMillis() : SystemClock.elapsedRealtime(); }
        void wait_() { handler.postDelayed(this, Math.max(0, Math.min(at - now(), 60000))); }   // the clock can be set meanwhile
        @Override public void run() {
            synchronized (Alarms.this) {
                if (!all.contains(this)) return;
                final long late = now() - at;
                if (late < 0) {
                    wait_();
                    return;
                }
                if (every > 0) {
                    at += every * (late / every + 1);
                    wait_();
                } else {
                    all.remove(this);
                }
            }
            try {
                what.send();
            } catch (PendingIntent.CanceledException gone) {
                remove(what);
            }
        }
    }
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final ArrayList<Alarm> all = new ArrayList<Alarm>();

    @Override public void set(int type, long at, PendingIntent what) { setRepeating(type, at, 0, what); }
    @Override public void setInexactRepeating(int type, long at, long every, PendingIntent what) { setRepeating(type, at, every, what); }
    @Override public synchronized void setRepeating(int type, long at, long every, PendingIntent what) {
        if (what == null) return;
        remove(what);
        final Alarm a = new Alarm();
        a.type = type;
        a.at = at;
        a.every = every;
        a.what = what;
        all.add(a);
        a.wait_();
    }
    @Override public synchronized void remove(PendingIntent what) {
        for (int i = all.size(); --i >= 0; ) if (all.get(i).what.equals(what)) handler.removeCallbacks(all.remove(i));
    }
}
