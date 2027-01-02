package android.os;

/** Lets one thread ask another to stop what it does. */
public final class CancellationSignal {
    public interface OnCancelListener { void onCancel(); }
    private boolean cancelled;
    private OnCancelListener listener;
    public synchronized boolean isCanceled() { return cancelled; }
    public void throwIfCanceled() { if (isCanceled()) throw new OperationCanceledException(); }
    public void cancel() {
        final OnCancelListener one;
        synchronized (this) {
            if (cancelled) return;
            cancelled = true;
            one = listener;
        }
        if (one != null) one.onCancel();
    }
    public void setOnCancelListener(OnCancelListener one) {
        synchronized (this) {
            listener = one;
            if (!cancelled || one == null) return;
        }
        one.onCancel();
    }
}
