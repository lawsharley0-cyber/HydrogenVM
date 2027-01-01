// HydrogenVM's own: a character set by its name. Strings, readers and writers ask libcore.io.TextCodec for the characters.
package java.nio.charset;

import java.nio.ByteBuffer;
import java.nio.CharBuffer;
import libcore.io.TextCodec;

public class Charset implements Comparable<Charset> {
    private final String name;

    private Charset(String name) { this.name = name; }
    protected Charset(String name, String[] aliases) { this(name); }

    private static String find(String name) {
        if (name == null) throw new IllegalArgumentException("charsetName == null");
        if (name.length() == 0) throw new IllegalCharsetNameException(name);
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            boolean letter = c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c >= '0' && c <= '9';
            if (!letter && (i == 0 || "-.:_+".indexOf(c) < 0)) throw new IllegalCharsetNameException(name);
        }
        return TextCodec.nameOf(name);
    }

    public static Charset forName(String name) {
        String own = find(name);
        if (own == null) throw new UnsupportedCharsetException(name);
        return new Charset(own);
    }

    public static boolean isSupported(String name) { return find(name) != null; }
    public static Charset defaultCharset() { return Charsets.UTF_8; }

    public final String name() { return name; }
    public String displayName() { return name; }
    public String displayName(java.util.Locale locale) { return name; }
    public final boolean isRegistered() { return true; }
    public boolean canEncode() { return true; }

    public final ByteBuffer encode(String text) { return ByteBuffer.wrap(text.getBytes(this)); }
    public final ByteBuffer encode(CharBuffer text) {
        ByteBuffer out = encode(text.toString());
        text.position(text.limit());
        return out;
    }
    public final CharBuffer decode(ByteBuffer from) {
        byte[] bytes = new byte[from.remaining()];
        from.get(bytes);
        return CharBuffer.wrap(new String(bytes, this).toCharArray());
    }

    public final int compareTo(Charset other) { return name.compareToIgnoreCase(other.name); }
    @Override public final boolean equals(Object other) { return other instanceof Charset && name.equals(((Charset) other).name); }
    @Override public final int hashCode() { return name.hashCode(); }
    @Override public final String toString() { return getClass().getName() + "[" + name + "]"; }
}
