package android.graphics.drawable;

import android.view.Gravity;

/** HydrogenVM: the three layers of a ProgressBar's picture, with the numbers Android gives them, in plain colours. */
public final class PlainBar extends LayerDrawable {
    private static Drawable color(int color) {   // one that a game can tint, unlike a ColorDrawable
        final GradientDrawable made = new GradientDrawable();
        made.setColor(color);
        return made;
    }

    public PlainBar() {
        super(new Drawable[] {
            color(0x55888888),
            new ClipDrawable(color(0x5533B5E5), Gravity.LEFT, ClipDrawable.HORIZONTAL),
            new ClipDrawable(color(0xFF33B5E5), Gravity.LEFT, ClipDrawable.HORIZONTAL)});
        setId(0, android.R.id.background);
        setId(1, android.R.id.secondaryProgress);
        setId(2, android.R.id.progress);
    }
}
