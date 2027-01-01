// HydrogenVM's own: a checksum (MD5, SHA-1, SHA-256, SHA-384 or SHA-512) that the engine computes: EngineFiles.cpp.
package libcore.io;

import java.security.MessageDigestSpi;
import java.security.NoSuchAlgorithmException;

public final class EngineDigest extends MessageDigestSpi implements Cloneable {
    private Object state;
    private final byte[] one = new byte[1];

    private static native Object open(String algorithm);
    private static native Object copy(Object state);
    private static native int length(Object state);
    private static native void add(Object state, byte[] from, int at, int count);
    private static native byte[] end(Object state);   // and begins again

    public static native int crc32(int sum, byte[] from, int at, int count);   // goes on from sum
    public static native int adler32(int sum, byte[] from, int at, int count);

    public EngineDigest(String algorithm) throws NoSuchAlgorithmException {
        state = open(algorithm);
        if (state == null) throw new NoSuchAlgorithmException(algorithm);
    }

    @Override protected int engineGetDigestLength() { return length(state); }
    @Override protected void engineUpdate(byte input) { one[0] = input; add(state, one, 0, 1); }
    @Override protected void engineUpdate(byte[] input, int at, int count) {
        if (at < 0 || count < 0 || count > input.length - at) throw new IndexOutOfBoundsException();
        add(state, input, at, count);
    }
    @Override protected byte[] engineDigest() { return end(state); }
    @Override protected void engineReset() { end(state); }

    @Override public Object clone() throws CloneNotSupportedException {
        EngineDigest out = (EngineDigest) super.clone();
        out.state = copy(state);
        return out;
    }
}
