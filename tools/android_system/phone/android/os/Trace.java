package android.os;

/** Marks for a developer's measurements; apps for newer versions call it without asking. Nobody measures here. */
public final class Trace {
    public static final long TRACE_TAG_APP = 1 << 12;   // libraries look these two up by name
    public static boolean isTagEnabled(long tag) { return false; }
    private Trace() {}
    public static boolean isEnabled() { return false; }
    public static void beginSection(String name) {}
    public static void endSection() {}
    public static void beginAsyncSection(String name, int cookie) {}
    public static void endAsyncSection(String name, int cookie) {}
    public static void setCounter(String name, long value) {}
}
