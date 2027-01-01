package android.graphics.drawable;

import android.content.res.ColorStateList;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;

/**
 * HydrogenVM: the button look of Android 5. Its colour lies over the content while a finger is on it, without the wave
 * that runs from the finger.
 */
public class RippleDrawable extends LayerDrawable {
    public static final int RADIUS_AUTO = -1;

    private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Drawable mask;
    private ColorStateList color;
    private int radius = RADIUS_AUTO;
    private boolean touched;

    public RippleDrawable(ColorStateList color, Drawable content, Drawable mask) {
        super(content == null ? new Drawable[0] : new Drawable[] {content});
        if (color == null) throw new IllegalArgumentException("RippleDrawable requires a non-null color");
        this.color = color;
        this.mask = mask;
    }

    public void setColor(ColorStateList color) {
        this.color = color;
        invalidateSelf();
    }

    public void setRadius(int radius) {
        this.radius = radius;
        invalidateSelf();
    }

    public int getRadius() { return radius; }

    @Override public boolean isStateful() { return true; }

    @Override protected boolean onStateChange(int[] state) {
        boolean enabled = false, pressed = false;
        for (int one : state) {
            enabled |= one == android.R.attr.state_enabled;
            pressed |= one == android.R.attr.state_pressed || one == android.R.attr.state_focused;
        }
        final boolean was = touched;
        touched = enabled && pressed;
        if (was != touched) invalidateSelf();
        return super.onStateChange(state) || was != touched;
    }

    @Override protected void onBoundsChange(Rect bounds) {
        super.onBoundsChange(bounds);
        if (mask != null) mask.setBounds(bounds);
    }

    @Override public void draw(Canvas canvas) {
        super.draw(canvas);
        if (!touched) return;
        paint.setColor(color.getColorForState(getState(), color.getDefaultColor()));
        final Rect at = getBounds();
        if (mask == null && getNumberOfLayers() == 0) {   // no edge: a circle around the middle
            final float half = radius != RADIUS_AUTO ? radius : (float) Math.sqrt(at.width() * at.width() + at.height() * at.height()) / 2;
            canvas.drawCircle(at.exactCenterX(), at.exactCenterY(), half, paint);
            return;
        }
        canvas.drawRect(at, paint);
    }
}
