package android.view.animation;

import android.content.Context;
import android.content.res.TypedArray;
import android.graphics.Path;
import android.graphics.PathMeasure;
import android.graphics.drawable.PathText;
import android.util.AttributeSet;
import android.view.InflateException;

/** Follows a curve from (0, 0) to (1, 1). */
public class PathInterpolator implements Interpolator {
    private static final int STEPS = 400;
    private final float[] x = new float[STEPS + 1], y = new float[STEPS + 1];

    public PathInterpolator(Path path) { init(path); }
    public PathInterpolator(float controlX, float controlY) {
        final Path path = new Path();
        path.quadTo(controlX, controlY, 1, 1);
        init(path);
    }
    public PathInterpolator(float controlX1, float controlY1, float controlX2, float controlY2) {
        final Path path = new Path();
        path.cubicTo(controlX1, controlY1, controlX2, controlY2, 1, 1);
        init(path);
    }
    /** From a file: pathData, or the points that the curve is pulled to. */
    public PathInterpolator(Context context, AttributeSet attrs) {
        final TypedArray a = context.obtainStyledAttributes(attrs, IDS);
        final String text = a.getString(4);
        final Path path = text != null ? PathText.read(text) : new Path();
        if (text == null) {
            if (!a.hasValue(0) || !a.hasValue(1)) throw new InflateException("pathInterpolator requires the controlX1 and controlY1 attributes");
            if (a.hasValue(2) != a.hasValue(3)) throw new InflateException("pathInterpolator requires both controlX2 and controlY2 for cubic Beziers.");
            final float x1 = a.getFloat(0, 0), y1 = a.getFloat(1, 0);
            if (a.hasValue(2)) path.cubicTo(x1, y1, a.getFloat(2, 0), a.getFloat(3, 0), 1, 1);
            else path.quadTo(x1, y1, 1, 1);
        }
        a.recycle();
        init(path);
    }
    private static final int[] IDS = {0x010103fc, 0x010103fd, 0x010103fe, 0x010103ff, 0x01010405};   // controlX1, controlY1, controlX2, controlY2, pathData

    private void init(Path path) {
        final PathMeasure measure = new PathMeasure(path, false);
        final float length = measure.getLength();
        final float[] at = new float[2];
        for (int i = 0; i <= STEPS; ++i) {
            measure.getPosTan(length * i / STEPS, at, null);
            x[i] = at[0];
            y[i] = at[1];
        }
        x[0] = y[0] = 0;
        x[STEPS] = y[STEPS] = 1;
    }
    @Override public float getInterpolation(float t) {
        if (t <= 0) return 0;
        if (t >= 1) return 1;
        int from = 0, to = STEPS;
        while (to - from > 1) {
            final int middle = (from + to) / 2;
            if (t < x[middle]) to = middle;
            else from = middle;
        }
        final float wide = x[to] - x[from];
        return wide == 0 ? y[from] : y[from] + (t - x[from]) / wide * (y[to] - y[from]);
    }
}
