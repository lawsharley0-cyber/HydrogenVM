// HydrogenVM's own: between characters and the bytes of a character set. The work is done in TextCodec.cpp.
package libcore.io;

public final class TextCodec {
    // The character set's own name for any of its names, or null if it isn't known.
    public static native String nameOf(String charset);

    // All names of a character set with its own one, or the own names of all that have a table for "". A space between them.
    public static native String namesOf(String charset);

    // Makes characters of the bytes and answers how many; used[0] becomes the number of bytes they took. What the bytes
    // end in the middle of stays unused, unless these are the last ones. A mark of the byte order is taken at the start only.
    public static native int decode(String charset, byte[] from, int at, int count, boolean start, boolean last, char[] to, int[] used);

    // What InputStreamReader and OutputStreamWriter call it: names from before java.nio.
    public static String historicalName(String charset) {
        if (charset.equals("UTF-8")) return "UTF8";
        if (charset.equals("US-ASCII")) return "ASCII";
        if (charset.startsWith("ISO-8859-")) return "ISO8859_" + charset.substring(9);
        if (charset.startsWith("windows-")) return "Cp" + charset.substring(8);
        if (charset.equals("UTF-16BE")) return "UnicodeBigUnmarked";
        if (charset.equals("UTF-16LE")) return "UnicodeLittleUnmarked";
        return charset;
    }
}
