// HydrogenVM's own: the part of Android's class that the files here use.
package libcore.io;

public final class IoUtils {
    public static void closeQuietly(java.io.Closeable c) {
        if (c == null) return;
        try {
            c.close();
        } catch (RuntimeException e) {
            throw e;
        } catch (Exception ignored) {
        }
    }
}
