// HydrogenVM's own: where System.out and System.err write, as on a phone: a line at a time into the log.
package libcore.io;

public final class LogOutput extends java.io.OutputStream {
    private byte[] line = new byte[128];
    private int length;

    private static native void log(String line);

    @Override public synchronized void write(int letter) {
        if (letter == '\n' || length == 4000) put();
        if (letter == '\n') return;
        if (length == line.length) line = java.util.Arrays.copyOf(line, length * 2);
        line[length++] = (byte) letter;
    }

    @Override public synchronized void write(byte[] from, int at, int count) {
        for (int i = 0; i < count; i++) write(from[at + i]);
    }

    private void put() {
        log(new String(line, 0, length));
        length = 0;
    }
}
