package android.view;

import android.graphics.Rect;

/** How much of a view the status bar and the keyboard cover. */
public final class WindowInsets {
    public static final WindowInsets CONSUMED = new WindowInsets(new Rect(), true);   // hidden in Android 5, but apps reach for it
    private final Rect system;
    private final boolean consumed;
    WindowInsets(Rect system) { this(system, false); }
    private WindowInsets(Rect system, boolean consumed) { this.system = new Rect(system); this.consumed = consumed; }
    public WindowInsets(WindowInsets other) { this(other.system, other.consumed); }
    public int getSystemWindowInsetLeft() { return system.left; }
    public int getSystemWindowInsetTop() { return system.top; }
    public int getSystemWindowInsetRight() { return system.right; }
    public int getSystemWindowInsetBottom() { return system.bottom; }
    public int getStableInsetLeft() { return system.left; }
    public int getStableInsetTop() { return system.top; }
    public int getStableInsetRight() { return system.right; }
    public int getStableInsetBottom() { return system.bottom; }
    public boolean isVisible(int kinds) { return true; }
    public boolean hasSystemWindowInsets() { return system.left != 0 || system.top != 0 || system.right != 0 || system.bottom != 0; }
    public boolean hasStableInsets() { return hasSystemWindowInsets(); }
    public boolean hasInsets() { return hasSystemWindowInsets(); }
    public boolean isConsumed() { return consumed; }
    public boolean isRound() { return false; }
    public WindowInsets consumeSystemWindowInsets() { return CONSUMED; }
    public WindowInsets consumeStableInsets() { return this; }
    public WindowInsets replaceSystemWindowInsets(int left, int top, int right, int bottom) { return new WindowInsets(new Rect(left, top, right, bottom), false); }
    public WindowInsets replaceSystemWindowInsets(Rect insets) { return new WindowInsets(insets, false); }
}
