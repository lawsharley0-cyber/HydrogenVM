package android.graphics;

/** A simple shape: a rectangle, with round corners or not, or a path. */
public final class Outline {
    private final Rect rect = new Rect();
    private float radius, alpha;
    private boolean empty = true;
    public Outline() {}
    public Outline(Outline from) { set(from); }
    public void set(Outline from) { rect.set(from.rect); radius = from.radius; alpha = from.alpha; empty = from.empty; }
    public void setEmpty() { empty = true; rect.setEmpty(); radius = 0; }
    public boolean isEmpty() { return empty; }
    public boolean canClip() { return !empty; }
    public void setAlpha(float value) { alpha = value; }
    public float getAlpha() { return alpha; }
    public void setRect(int left, int top, int right, int bottom) { setRoundRect(left, top, right, bottom, 0); }
    public void setRect(Rect r) { setRect(r.left, r.top, r.right, r.bottom); }
    public void setRoundRect(int left, int top, int right, int bottom, float round) {
        if (left >= right || top >= bottom) { setEmpty(); return; }
        empty = false;
        rect.set(left, top, right, bottom);
        radius = round;
    }
    public void setRoundRect(Rect r, float round) { setRoundRect(r.left, r.top, r.right, r.bottom, round); }
    public void setOval(int left, int top, int right, int bottom) { setRoundRect(left, top, right, bottom, Math.min(right - left, bottom - top) / 2f); }
    public void setOval(Rect r) { setOval(r.left, r.top, r.right, r.bottom); }
    public void setConvexPath(Path path) {
        final RectF bounds = new RectF();
        path.computeBounds(bounds, true);
        setRect((int) bounds.left, (int) bounds.top, (int) bounds.right, (int) bounds.bottom);
    }
    public void offset(int dx, int dy) { rect.offset(dx, dy); }
}
