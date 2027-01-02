package android.util;

public final class Size {
    private final int width, height;
    public Size(int width, int height) { this.width = width; this.height = height; }
    public int getWidth() { return width; }
    public int getHeight() { return height; }
    public static Size parseSize(String text) {
        final int at = Math.max(text.indexOf('*'), text.indexOf('x'));
        if (at < 0) throw new NumberFormatException("Invalid Size: \"" + text + "\"");
        return new Size(Integer.parseInt(text.substring(0, at)), Integer.parseInt(text.substring(at + 1)));
    }
    @Override public boolean equals(Object o) { return o instanceof Size && ((Size) o).width == width && ((Size) o).height == height; }
    @Override public int hashCode() { return height ^ (width << 16 | width >>> 16); }
    @Override public String toString() { return width + "x" + height; }
}
