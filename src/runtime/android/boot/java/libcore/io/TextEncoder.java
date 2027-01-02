// HydrogenVM's own: characters to the bytes of a character set, step by step (java.nio.charset.CharsetEncoder).
package libcore.io;

import java.nio.ByteBuffer;
import java.nio.CharBuffer;
import java.nio.charset.Charset;
import java.nio.charset.CharsetEncoder;
import java.nio.charset.CoderResult;

public final class TextEncoder extends CharsetEncoder {
    private final int wide;        // 0: one byte each, 1: UTF-8, 2: UTF-16 with the high byte first, 3: with the low one first, 4 and 5: UTF-32 in the same two ways
    private final boolean marks;   // starts with a mark of the byte order
    private final String upper;    // the characters of the bytes from 0x80 on
    private boolean begun;

    private TextEncoder(Charset charset, int wide, boolean marks, String upper, byte[] instead) {
        super(charset, wide == 0 ? 1 : wide == 1 ? 1.1f : wide < 4 ? 2 : 4, wide == 0 ? 1 : wide == 1 ? 3 : (marks ? 2 : 1) * (wide < 4 ? 2 : 4), instead);
        this.wide = wide;
        this.marks = marks;
        this.upper = upper;
    }
    public static TextEncoder of(Charset charset) {
        final String name = charset.name();
        final int wide = kind(name);
        return new TextEncoder(charset, wide, name.equals("UTF-16"), wide == 0 ? upper(name) : null,
            wide < 2 ? new byte[] {'?'} : wide == 2 ? new byte[] {(byte) 0xff, (byte) 0xfd} : wide == 3 ? new byte[] {(byte) 0xfd, (byte) 0xff}
                : wide == 4 ? new byte[] {0, 0, (byte) 0xff, (byte) 0xfd} : new byte[] {(byte) 0xfd, (byte) 0xff, 0, 0});
    }
    static int kind(String name) {
        return name.equals("UTF-16BE") || name.equals("UTF-16") ? 2 : name.equals("UTF-16LE") ? 3 : name.equals("UTF-32BE") || name.equals("UTF-32") ? 4 : name.equals("UTF-32LE") ? 5
            : name.equals("US-ASCII") || name.equals("windows-1252") || name.startsWith("ISO-8859-1") ? 0 : 1;   // as TextCodec.cpp: UTF-8 for those without a table
    }
    static String upper(String name) {
        final byte[] all = new byte[128];
        for (int i = 0; i < 128; i++) all[i] = (byte) (i + 128);
        final char[] out = new char[128];
        TextCodec.decode(name, all, 0, 128, true, true, out, new int[1]);
        return new String(out);
    }

    @Override protected void implReset() { begun = false; }

    private int upperByte(char c) {
        final int at = c == '\ufffd' ? -1 : upper.indexOf(c);
        return at < 0 ? -1 : at + 128;
    }

    @Override protected CoderResult encodeLoop(CharBuffer in, ByteBuffer out) {
        final boolean own = in.hasArray(), its = out.hasArray();
        final char[] from = own ? in.array() : new char[in.remaining()];
        if (!own) in.duplicate().get(from);
        final int start = own ? in.arrayOffset() + in.position() : 0, end = start + in.remaining();
        final byte[] to = its ? out.array() : new byte[out.remaining()];
        final int first = its ? out.arrayOffset() + out.position() : 0, last = first + out.remaining();
        int i = start, o = first;
        CoderResult result = CoderResult.UNDERFLOW;
        if (marks && !begun && i < end) {
            if (last - o < 2) return CoderResult.OVERFLOW;
            to[o++] = (byte) 0xfe;
            to[o++] = (byte) 0xff;
        }
        if (i < end) begun = true;
        while (i < end) {
            final char c = from[i];
            if (c < 0x80 && wide < 2) {
                if (o == last) { result = CoderResult.OVERFLOW; break; }
                to[o++] = (byte) c;
                ++i;
                continue;
            }
            int point = c, taken = 1;
            if (c >= 0xd800 && c < 0xe000) {
                if (c >= 0xdc00) { result = CoderResult.malformedForLength(1); break; }
                if (i + 1 == end) break;   // the other half comes with the next part
                if ((from[i + 1] & 0xfc00) != 0xdc00) { result = CoderResult.malformedForLength(1); break; }
                point = Character.toCodePoint(c, from[i + 1]);
                taken = 2;
            }
            if (wide == 0) {
                final int made = taken == 2 ? -1 : upperByte(c);
                if (made < 0) { result = CoderResult.unmappableForLength(taken); break; }
                if (o == last) { result = CoderResult.OVERFLOW; break; }
                to[o++] = (byte) made;
            } else if (wide == 1) {
                final int size = point < 0x800 ? 2 : point < 0x10000 ? 3 : 4;
                if (last - o < size) { result = CoderResult.OVERFLOW; break; }
                to[o++] = (byte) (size == 2 ? 0xc0 | point >> 6 : size == 3 ? 0xe0 | point >> 12 : 0xf0 | point >> 18);
                if (size == 4) to[o++] = (byte) (0x80 | point >> 12 & 63);
                if (size > 2) to[o++] = (byte) (0x80 | point >> 6 & 63);
                to[o++] = (byte) (0x80 | point & 63);
            } else if (wide >= 4) {
                if (last - o < 4) { result = CoderResult.OVERFLOW; break; }
                for (int n = 0; n < 4; ++n) to[o++] = (byte) (point >> 8 * (wide == 5 ? n : 3 - n));
            } else {
                if (last - o < 2 * taken) { result = CoderResult.OVERFLOW; break; }
                for (int n = 0; n < taken; ++n) {
                    final char part = from[i + n];
                    to[o++] = (byte) (wide == 2 ? part >> 8 : part);
                    to[o++] = (byte) (wide == 2 ? part : part >> 8);
                }
            }
            i += taken;
        }
        in.position(in.position() + i - start);
        if (its) out.position(out.position() + o - first);
        else out.put(to, 0, o - first);
        return result;
    }
}
