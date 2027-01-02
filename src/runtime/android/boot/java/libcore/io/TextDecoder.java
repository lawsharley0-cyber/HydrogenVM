// HydrogenVM's own: the bytes of a character set to characters, step by step (java.nio.charset.CharsetDecoder).
package libcore.io;

import java.nio.ByteBuffer;
import java.nio.CharBuffer;
import java.nio.charset.Charset;
import java.nio.charset.CharsetDecoder;
import java.nio.charset.CoderResult;
import java.nio.charset.CodingErrorAction;

public final class TextDecoder extends CharsetDecoder {
    private final int kind;        // as TextEncoder.wide
    private final boolean marks;
    private final String upper;
    private boolean begun, low;    // low: the low byte first, as the mark at the start said

    private TextDecoder(Charset charset, int kind, boolean marks, String upper) {
        super(charset, kind < 2 ? 1 : kind < 4 ? .5f : .25f, kind < 4 ? 1 : 2);
        this.kind = kind;
        this.marks = marks;
        this.upper = upper;
    }
    public static TextDecoder of(Charset charset) {
        final int kind = TextEncoder.kind(charset.name());
        return new TextDecoder(charset, kind, charset.name().equals("UTF-16") || charset.name().equals("UTF-32"), kind == 0 ? TextEncoder.upper(charset.name()) : null);
    }
    private final byte[] kept = new byte[4];   // the start of a character whose end comes with the next part
    private int count;

    @Override protected void implReset() {
        begun = low = false;
        count = 0;
    }

    @Override protected CoderResult implFlush(CharBuffer out) {
        if (count == 0) return CoderResult.UNDERFLOW;
        final CoderResult result = wrong(out, CoderResult.malformedForLength(count));
        if (!result.isOverflow()) count = 0;
        return result;
    }
    /** What is done about bytes that CharsetDecoder itself can't skip, as they came with an earlier part. */
    private CoderResult wrong(CharBuffer out, CoderResult what) {
        if (malformedInputAction() == CodingErrorAction.REPORT) return what;
        if (malformedInputAction() == CodingErrorAction.REPLACE) {
            if (out.remaining() < replacement().length()) return CoderResult.OVERFLOW;
            out.put(replacement());
        }
        return CoderResult.UNDERFLOW;
    }

    @Override protected CoderResult decodeLoop(ByteBuffer in, CharBuffer out) {
        while (count > 0 && in.hasRemaining()) {   // one byte after the other until that character has ended
            kept[count++] = in.get();
            final ByteBuffer start = ByteBuffer.wrap(kept, 0, count);
            final CoderResult result = part(start, out);
            if (result.isOverflow()) {
                in.position(in.position() - 1);
                --count;
                return result;
            }
            if (result.isUnderflow()) {
                if (!start.hasRemaining()) count = 0;
                continue;
            }
            // Bad are those before the last one, which begins another; or it too, when nothing can go on with it.
            final int bad = result.length() < count ? 1 : 0;
            final CoderResult answer = wrong(out, result);
            in.position(in.position() - bad);
            if (answer.isOverflow()) {
                in.position(in.position() - 1 + bad);
                --count;
                return answer;
            }
            count = 0;
            if (answer.isError()) return answer;
        }
        final CoderResult result = part(in, out);
        if (result.isUnderflow()) while (in.hasRemaining()) kept[count++] = in.get();
        return result;
    }

    private CoderResult part(ByteBuffer in, CharBuffer out) {
        final boolean own = in.hasArray(), its = out.hasArray();
        final byte[] from = own ? in.array() : new byte[in.remaining()];
        if (!own) in.duplicate().get(from);
        final int start = own ? in.arrayOffset() + in.position() : 0, end = start + in.remaining();
        final char[] to = its ? out.array() : new char[out.remaining()];
        final int first = its ? out.arrayOffset() + out.position() : 0, last = first + out.remaining();
        int i = start, o = first;
        CoderResult result = CoderResult.UNDERFLOW;
        while (i < end) {
            final int b = from[i] & 255;
            if (kind >= 4) {
                if (end - i < 4) break;
                int point = 0;
                for (int n = 0; n < 4; ++n) point = point << 8 | from[kind == 5 || low ? i + 3 - n : i + n] & 255;
                if (!begun && (point == 0xfeff || marks && point == 0xfffe0000)) {
                    begun = true;
                    low = kind == 5 || point != 0xfeff;
                    i += 4;
                    continue;
                }
                begun = true;
                if (point < 0 || point > 0x10ffff || point >= 0xd800 && point < 0xe000) { result = CoderResult.malformedForLength(4); break; }
                if (last - o < Character.charCount(point)) { result = CoderResult.OVERFLOW; break; }
                o += Character.toChars(point, to, o);
                i += 4;
                continue;
            }
            if (kind >= 2) {
                if (end - i < 2) break;
                final int next = from[i + 1] & 255;
                if (marks && !begun) {
                    begun = true;
                    if (b == 0xfe && next == 0xff || b == 0xff && next == 0xfe) {
                        low = b == 0xff;
                        i += 2;
                        continue;
                    }
                }
                final boolean lowFirst = kind == 3 || low;
                final char c = (char) (lowFirst ? next << 8 | b : b << 8 | next);
                if (!begun && c == '\ufffe') { begun = true; result = CoderResult.malformedForLength(2); break; }   // the other order's mark
                begun = true;
                if (c >= 0xd800 && c < 0xe000) {
                    if (c >= 0xdc00) { result = CoderResult.malformedForLength(2); break; }
                    if (end - i < 4) break;
                    final int third = from[i + 2] & 255, fourth = from[i + 3] & 255;
                    final char other = (char) (lowFirst ? fourth << 8 | third : third << 8 | fourth);
                    if ((other & 0xfc00) != 0xdc00) { result = CoderResult.malformedForLength(2); break; }
                    if (last - o < 2) { result = CoderResult.OVERFLOW; break; }
                    to[o++] = c;
                    to[o++] = other;
                    i += 4;
                    continue;
                }
                if (o == last) { result = CoderResult.OVERFLOW; break; }
                to[o++] = c;
                i += 2;
                continue;
            }
            if (b < 0x80 || kind == 0) {
                final char c = b < 0x80 ? (char) b : upper.charAt(b - 128);
                if (c == '\ufffd') { result = CoderResult.unmappableForLength(1); break; }
                if (o == last) { result = CoderResult.OVERFLOW; break; }
                to[o++] = c;
                ++i;
                continue;
            }
            final int more = b >= 0xc2 && b < 0xe0 ? 1 : b >= 0xe0 && b < 0xf0 ? 2 : b >= 0xf0 && b < 0xf5 ? 3 : 0;
            if (more == 0) { result = CoderResult.malformedForLength(1); break; }
            int point = b & 0x3f >> more, least = b == 0xe0 ? 0xa0 : b == 0xf0 ? 0x90 : 0x80, most = b == 0xf4 ? 0x8f : b == 0xed ? 0x9f : 0xbf, n = 1;
            for (; n <= more && i + n < end; ++n, least = 0x80, most = 0xbf) {
                final int next = from[i + n] & 255;
                if (next < least || next > most) break;
                point = point << 6 | next & 0x3f;
            }
            if (n <= more) {
                if (i + n < end) result = CoderResult.malformedForLength(n);   // else the rest comes with the next part
                break;
            }
            if (last - o < (point < 0x10000 ? 1 : 2)) { result = CoderResult.OVERFLOW; break; }
            if (point < 0x10000) {
                to[o++] = (char) point;
            } else {
                to[o++] = (char) (0xd7c0 + (point >> 10));
                to[o++] = (char) (0xdc00 | point & 0x3ff);
            }
            i += n;
        }
        in.position(in.position() + i - start);
        if (its) out.position(out.position() + o - first);
        else out.put(to, 0, o - first);
        return result;
    }
}
