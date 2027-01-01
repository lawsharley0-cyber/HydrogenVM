// HydrogenVM's own: the part of Android's class that the files here use.
package libcore.io;

import java.nio.ByteOrder;

public final class Memory {
    private static long peek(byte[] from, int at, int bytes, ByteOrder order) {
        long out = 0;
        for (int i = 0; i < bytes; i++) out = out << 8 | from[order == ByteOrder.BIG_ENDIAN ? at + i : at + bytes - 1 - i] & 0xff;
        return out;
    }

    private static void poke(byte[] to, int at, int bytes, long value, ByteOrder order) {
        for (int i = 0; i < bytes; i++, value >>= 8) to[order == ByteOrder.BIG_ENDIAN ? at + bytes - 1 - i : at + i] = (byte) value;
    }

    public static int peekInt(byte[] from, int at, ByteOrder order) { return (int) peek(from, at, 4, order); }
    public static long peekLong(byte[] from, int at, ByteOrder order) { return peek(from, at, 8, order); }
    public static short peekShort(byte[] from, int at, ByteOrder order) { return (short) peek(from, at, 2, order); }
    public static void pokeInt(byte[] to, int at, int value, ByteOrder order) { poke(to, at, 4, value, order); }
    public static void pokeLong(byte[] to, int at, long value, ByteOrder order) { poke(to, at, 8, value, order); }
    public static void pokeShort(byte[] to, int at, short value, ByteOrder order) { poke(to, at, 2, value, order); }
}
