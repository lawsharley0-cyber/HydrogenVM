package android.util;

public final class SizeF {
    private final float width, height;
    public SizeF(float width, float height) { this.width = width; this.height = height; }
    public float getWidth() { return width; }
    public float getHeight() { return height; }
    public static SizeF parseSizeF(String text) {
        final int at = Math.max(text.indexOf('*'), text.indexOf('x'));
        if (at < 0) throw new NumberFormatException("Invalid SizeF: \"" + text + "\"");
        return new SizeF(Float.parseFloat(text.substring(0, at)), Float.parseFloat(text.substring(at + 1)));
    }
    @Override public boolean equals(Object o) { return o instanceof SizeF && ((SizeF) o).width == width && ((SizeF) o).height == height; }
    @Override public int hashCode() { return Float.floatToIntBits(width) ^ Float.floatToIntBits(height); }
    @Override public String toString() { return width + "x" + height; }
}
