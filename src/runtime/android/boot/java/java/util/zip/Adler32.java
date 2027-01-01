// HydrogenVM's own: a checksum that zlib computes: EngineFiles.cpp.
package java.util.zip;

import libcore.io.EngineDigest;

public class Adler32 implements Checksum {
    private int sum = 1;
    private final byte[] one = new byte[1];

    public long getValue() { return sum & 0xffffffffL; }
    public void reset() { sum = 1; }
    public void update(byte[] from) { update(from, 0, from.length); }

    public void update(int value) {
        one[0] = (byte) value;
        sum = EngineDigest.adler32(sum, one, 0, 1);
    }

    public void update(byte[] from, int at, int count) {
        if ((at | count) < 0 || at > from.length || from.length - at < count) throw new ArrayIndexOutOfBoundsException();
        sum = EngineDigest.adler32(sum, from, at, count);
    }
}
