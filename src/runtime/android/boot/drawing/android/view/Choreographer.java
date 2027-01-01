package android.view;

import android.os.Handler;
import android.os.Looper;
import java.util.ArrayList;

/** HydrogenVM: the class of Android 4.1 that calls back once for each picture of the screen, over the thread's Handler. */
public final class Choreographer {
    public interface FrameCallback {
        void doFrame(long frameTimeNanos);
    }

    private static final long FRAME = 1000000000L / 60;
    private static final ThreadLocal<Choreographer> INSTANCES = new ThreadLocal<Choreographer>();

    private final Handler handler = new Handler();
    private ArrayList<FrameCallback> waiting = new ArrayList<FrameCallback>();
    private boolean planned;
    private long last;

    private final Runnable frame = new Runnable() {
        @Override public void run() {
            final ArrayList<FrameCallback> now;
            synchronized (Choreographer.this) {
                now = waiting;
                waiting = new ArrayList<FrameCallback>();
                planned = false;
                last = System.nanoTime();
            }
            for (int i = 0; i < now.size(); ++i) now.get(i).doFrame(last);
        }
    };

    private Choreographer() {}

    public static Choreographer getInstance() {
        if (Looper.myLooper() == null) throw new IllegalStateException("The current thread must have a looper!");
        Choreographer own = INSTANCES.get();
        if (own == null) INSTANCES.set(own = new Choreographer());
        return own;
    }

    public synchronized void postFrameCallback(FrameCallback callback) {
        if (callback == null) throw new IllegalArgumentException("callback must not be null");
        waiting.add(callback);
        if (planned) return;
        planned = true;
        handler.postDelayed(frame, Math.max(0, Math.min(FRAME, last + FRAME - System.nanoTime())) / 1000000);
    }

    public void postFrameCallbackDelayed(final FrameCallback callback, long delayMillis) {
        if (callback == null) throw new IllegalArgumentException("callback must not be null");
        if (delayMillis <= 0) {
            postFrameCallback(callback);
            return;
        }
        handler.postDelayed(new Later(this, callback), delayMillis);
    }

    public synchronized void removeFrameCallback(FrameCallback callback) {
        while (waiting.remove(callback)) {}
        handler.removeCallbacks(new Later(this, callback));
    }

    private static final class Later implements Runnable {
        private final Choreographer owner;
        private final FrameCallback callback;

        Later(Choreographer owner, FrameCallback callback) {
            this.owner = owner;
            this.callback = callback;
        }

        @Override public void run() { owner.postFrameCallback(callback); }
    }
}
