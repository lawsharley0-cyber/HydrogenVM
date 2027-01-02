package android.graphics.drawable;

import android.content.res.ColorStateList;
import android.content.res.Resources;
import android.content.res.TypedArray;
import android.content.res.XmlResourceParser;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ColorFilter;
import android.graphics.LinearGradient;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PathMeasure;
import android.graphics.PixelFormat;
import android.graphics.PorterDuff;
import android.graphics.RadialGradient;
import android.graphics.Rect;
import android.graphics.Shader;
import android.graphics.SweepGradient;
import android.util.AttributeSet;
import android.util.TypedValue;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import org.xmlpull.v1.XmlPullParser;
import org.xmlpull.v1.XmlPullParserException;

/**
 * HydrogenVM: the pictures made of lines of Android 5 (<vector>), with their groups, clips, trimmed lines and gradients.
 * A colour that only a theme knows (?attr/…) counts as not given.
 */
public class VectorDrawable extends Drawable {
    private static final int LARGEST = 2048;

    private State state = new State();
    private ColorFilter filter;
    private Bitmap drawn;          // as large as it was last seen
    private int[] drawnState;
    private final Paint paint = new Paint(Paint.FILTER_BITMAP_FLAG);

    public VectorDrawable() {}

    /** What the file says. Nothing changes it after reading, except for alpha, which each picture has for itself after mutate(). */
    private static final class State extends ConstantState {
        float width, height, wide, high, opacity = 1;
        int alpha = 255;
        boolean mirrored;
        ColorStateList tint;
        PorterDuff.Mode mode = PorterDuff.Mode.SRC_IN;
        Group root = new Group();

        State() {}
        State(State of) {
            width = of.width; height = of.height; wide = of.wide; high = of.high; opacity = of.opacity; alpha = of.alpha;
            mirrored = of.mirrored; tint = of.tint; mode = of.mode; root = of.root;
        }
        private Drawable made() {
            VectorDrawable one = new VectorDrawable();
            one.state = this;
            one.settle();
            return one;
        }
        @Override public Drawable newDrawable() { return made(); }
        @Override public Drawable newDrawable(Resources r) { return made(); }
        @Override public int getChangingConfigurations() { return 0; }
    }

    private interface Part { void draw(Canvas canvas, Matrix above, int[] now); }

    private static final class Group implements Part {
        final Matrix place = new Matrix();
        final ArrayList<Part> parts = new ArrayList<Part>();

        @Override public void draw(Canvas canvas, Matrix above, int[] now) {
            final Matrix all = new Matrix(above);
            all.preConcat(place);
            final int saved = canvas.save();   // a <clip-path> holds for what follows in its group
            for (Part one : parts) one.draw(canvas, all, now);
            canvas.restoreToCount(saved);
        }
    }

    private static final class Clip implements Part {
        Path path;
        @Override public void draw(Canvas canvas, Matrix above, int[] now) {
            final Path at = new Path();
            path.transform(above, at);
            canvas.clipPath(at);
        }
    }

    private static final class Line implements Part {
        Path path;
        ColorStateList fill, stroke;
        Shader fillShade, strokeShade;
        float fillAlpha, strokeAlpha, width;
        final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

        @Override public void draw(Canvas canvas, Matrix above, int[] now) {
            final Path at = new Path();
            path.transform(above, at);
            if (ready(fill, fillShade, fillAlpha, above, now)) {
                paint.setStyle(Paint.Style.FILL);
                canvas.drawPath(at, paint);
            }
            if (width > 0 && ready(stroke, strokeShade, strokeAlpha, above, now)) {
                paint.setStyle(Paint.Style.STROKE);
                paint.setStrokeWidth(width * growth(above));
                canvas.drawPath(at, paint);
            }
        }

        private boolean ready(ColorStateList color, Shader shade, float alpha, Matrix above, int[] now) {
            if (color == null && shade == null) return false;
            final int one = shade != null ? 0xff000000 : color.getColorForState(now, color.getDefaultColor());
            if (shade != null) shade.setLocalMatrix(above);
            paint.setShader(shade);
            paint.setColor(one & 0xffffff | Math.round((one >>> 24) * Math.max(0, Math.min(1, alpha))) << 24);
            return paint.getAlpha() != 0;
        }

        /** How much wider lines get: by the direction that grows less, as Android has it. */
        private static float growth(Matrix m) {
            final float[] v = {0, 1, 1, 0};
            m.mapVectors(v);
            final float a = (float) Math.hypot(v[0], v[1]), b = (float) Math.hypot(v[2], v[3]), most = Math.max(a, b);
            return most > 0 ? Math.abs(v[0] * v[3] - v[1] * v[2]) / most : 0;
        }
    }

    // ---- reading ----

    /** Android's own numbers, also those that came after Android 4. */
    private static final class attr {
        static final int
            tint = 0x01010121, height = 0x01010155, width = 0x01010159, startColor = 0x0101019d, endColor = 0x0101019e, type = 0x010101a1,
            centerX = 0x010101a2, centerY = 0x010101a3, gradientRadius = 0x010101a4, color = 0x010101a5, pivotX = 0x010101b5,
            pivotY = 0x010101b6, tileMode = 0x01010201, centerColor = 0x0101020b, alpha = 0x0101031f, scaleX = 0x01010324,
            scaleY = 0x01010325, rotation = 0x01010326, autoMirrored = 0x010103ea, tintMode = 0x010103fb, viewportWidth = 0x01010402,
            viewportHeight = 0x01010403, fillColor = 0x01010404, pathData = 0x01010405, strokeColor = 0x01010406, strokeWidth = 0x01010407,
            trimPathStart = 0x01010408, trimPathEnd = 0x01010409, trimPathOffset = 0x0101040a, strokeLineCap = 0x0101040b,
            strokeLineJoin = 0x0101040c, strokeMiterLimit = 0x0101040d, translateX = 0x0101045a, translateY = 0x0101045b,
            strokeAlpha = 0x010104cb, fillAlpha = 0x010104cc, startX = 0x01010510, startY = 0x01010511, endX = 0x01010512,
            endY = 0x01010513, offset = 0x01010514, fillType = 0x0101051e;
    }

    /** The attributes of one tag, asked for by their number. */
    private static final class Values {
        private static final int[] IDS = {   // in their order: they are looked up by halving
            attr.tint, attr.height, attr.width, attr.startColor, attr.endColor, attr.type, attr.centerX, attr.centerY, attr.gradientRadius,
            attr.color, attr.pivotX, attr.pivotY, attr.tileMode, attr.centerColor, attr.alpha, attr.scaleX, attr.scaleY, attr.rotation,
            attr.autoMirrored, attr.tintMode, attr.viewportWidth, attr.viewportHeight, attr.fillColor, attr.pathData, attr.strokeColor,
            attr.strokeWidth, attr.trimPathStart, attr.trimPathEnd, attr.trimPathOffset, attr.strokeLineCap, attr.strokeLineJoin,
            attr.strokeMiterLimit, attr.translateX, attr.translateY, attr.strokeAlpha, attr.fillAlpha, attr.startX, attr.startY, attr.endX,
            attr.endY, attr.offset, attr.fillType};

        private final Resources r;
        private final TypedArray a;
        Values(Resources r, AttributeSet attrs) { this.r = r; a = r.obtainAttributes(attrs, IDS); }

        private TypedValue at(int id) {
            final TypedValue v = new TypedValue();
            return a.getValue(Arrays.binarySearch(IDS, id), v) && v.type != TypedValue.TYPE_NULL && v.type != TypedValue.TYPE_ATTRIBUTE ? v : null;
        }
        boolean has(int id) { return at(id) != null; }
        float number(int id, float other) { return at(id) == null ? other : a.getFloat(Arrays.binarySearch(IDS, id), other); }
        int whole(int id, int other) { return at(id) == null ? other : a.getInt(Arrays.binarySearch(IDS, id), other); }
        int color(int id) { return at(id) == null ? 0 : a.getColor(Arrays.binarySearch(IDS, id), 0); }
        float size(int id) { return at(id) == null ? 0 : a.getDimension(Arrays.binarySearch(IDS, id), 0); }
        String text(int id) { return a.getString(Arrays.binarySearch(IDS, id)); }
        boolean yes(int id) { return at(id) != null && a.getBoolean(Arrays.binarySearch(IDS, id), false); }
        /** A gradient, or null if it is a colour. */
        Shader shade(int id) throws XmlPullParserException, IOException {
            final TypedValue v = at(id);
            if (v == null || v.type != TypedValue.TYPE_STRING || v.resourceId == 0 || !v.string.toString().endsWith(".xml")) return null;
            final XmlResourceParser file = r.getXml(v.resourceId);
            try {
                for (int type; (type = file.next()) != XmlPullParser.START_TAG;) if (type == XmlPullParser.END_DOCUMENT) return null;
                return file.getName().equals("gradient") ? gradient(r, file, file) : null;
            } finally { file.close(); }
        }
        ColorStateList colors(int id) { return at(id) == null ? null : a.getColorStateList(Arrays.binarySearch(IDS, id)); }
        void done() { a.recycle(); }
    }

    private static Shader gradient(Resources r, XmlPullParser parser, AttributeSet attrs) throws XmlPullParserException, IOException {
        final Values v = new Values(r, attrs);
        final int kind = v.whole(attr.type, 0), tile = v.whole(attr.tileMode, 0);
        final float x = v.number(attr.centerX, 0), y = v.number(attr.centerY, 0), radius = v.number(attr.gradientRadius, 0);
        final float x0 = v.number(attr.startX, 0), y0 = v.number(attr.startY, 0), x1 = v.number(attr.endX, 0), y1 = v.number(attr.endY, 0);
        int[] colors = v.has(attr.centerColor) ? new int[] {v.color(attr.startColor), v.color(attr.centerColor), v.color(attr.endColor)}
                                               : new int[] {v.color(attr.startColor), v.color(attr.endColor)};
        v.done();
        float[] places = null;
        final ArrayList<float[]> items = new ArrayList<float[]>();
        final ArrayList<Integer> found = new ArrayList<Integer>();
        final int depth = parser.getDepth();
        for (int type; (type = parser.next()) != XmlPullParser.END_DOCUMENT && (type != XmlPullParser.END_TAG || parser.getDepth() > depth);) {
            if (type != XmlPullParser.START_TAG || !parser.getName().equals("item")) continue;
            final Values one = new Values(r, attrs);
            items.add(new float[] {one.number(attr.offset, 0)});
            found.add(one.color(attr.color));
            one.done();
        }
        if (!found.isEmpty()) {
            final int n = Math.max(2, found.size());   // one colour: all over
            colors = new int[n];
            places = new float[n];
            for (int i = 0; i < n; i++) {
                colors[i] = found.get(Math.min(i, found.size() - 1));
                places[i] = i < items.size() ? items.get(i)[0] : 1;
            }
        }
        final Shader.TileMode mode = tile == 1 ? Shader.TileMode.REPEAT : tile == 2 ? Shader.TileMode.MIRROR : Shader.TileMode.CLAMP;
        if (kind == 2) return new SweepGradient(x, y, colors, places);
        if (kind != 1) return new LinearGradient(x0, y0, x1, y1, colors, places, mode);
        if (radius <= 0) throw new XmlPullParserException(parser.getPositionDescription() + ": <gradient> tag requires 'gradientRadius' attribute with radial type");
        return new RadialGradient(x, y, radius, colors, places, mode);
    }

    @Override public void inflate(Resources r, XmlPullParser parser, AttributeSet attrs) throws XmlPullParserException, IOException {
        final State s = new State();
        Values v = new Values(r, attrs);
        s.width = v.size(attr.width);
        s.height = v.size(attr.height);
        s.wide = v.number(attr.viewportWidth, 0);
        s.high = v.number(attr.viewportHeight, 0);
        s.opacity = v.number(attr.alpha, 1);
        s.mirrored = v.yes(attr.autoMirrored);
        s.tint = v.colors(attr.tint);
        s.mode = mode(v.whole(attr.tintMode, 5));
        v.done();
        if (s.width <= 0 || s.height <= 0) throw new XmlPullParserException(parser.getPositionDescription() + ": <vector> tag requires width and height > 0");
        if (s.wide <= 0 || s.high <= 0) throw new XmlPullParserException(parser.getPositionDescription() + ": <vector> tag requires viewportWidth and viewportHeight > 0");
        final ArrayList<Group> open = new ArrayList<Group>();
        open.add(s.root);
        final int depth = parser.getDepth();
        for (int type; (type = parser.next()) != XmlPullParser.END_DOCUMENT && (type != XmlPullParser.END_TAG || parser.getDepth() > depth);) {
            final String tag = parser.getName();
            if (type == XmlPullParser.END_TAG && tag.equals("group")) open.remove(open.size() - 1);
            if (type != XmlPullParser.START_TAG) continue;
            final ArrayList<Part> parts = open.get(open.size() - 1).parts;
            v = new Values(r, attrs);
            if (tag.equals("group")) {
                final Group one = new Group();
                final float x = v.number(attr.pivotX, 0), y = v.number(attr.pivotY, 0);
                one.place.postTranslate(-x, -y);
                one.place.postScale(v.number(attr.scaleX, 1), v.number(attr.scaleY, 1));
                one.place.postRotate(v.number(attr.rotation, 0));
                one.place.postTranslate(v.number(attr.translateX, 0) + x, v.number(attr.translateY, 0) + y);
                parts.add(one);
                open.add(one);
            } else if (tag.equals("clip-path")) {
                final Clip one = new Clip();
                one.path = PathText.read(v.text(attr.pathData));
                parts.add(one);
            } else if (tag.equals("path")) {
                parts.add(line(v));
            }
            v.done();
        }
        state = s;
        settle();
    }

    private static Line line(Values v) throws XmlPullParserException, IOException {
        final Line one = new Line();
        one.path = trimmed(PathText.read(v.text(attr.pathData)), v.number(attr.trimPathStart, 0), v.number(attr.trimPathEnd, 1), v.number(attr.trimPathOffset, 0));
        if (v.whole(attr.fillType, 0) == 1) one.path.setFillType(Path.FillType.EVEN_ODD);
        one.fillShade = v.shade(attr.fillColor);
        if (one.fillShade == null) one.fill = v.colors(attr.fillColor);
        one.strokeShade = v.shade(attr.strokeColor);
        if (one.strokeShade == null) one.stroke = v.colors(attr.strokeColor);
        one.fillAlpha = v.number(attr.fillAlpha, 1);
        one.strokeAlpha = v.number(attr.strokeAlpha, 1);
        one.width = v.number(attr.strokeWidth, 0);
        final int cap = v.whole(attr.strokeLineCap, 0), join = v.whole(attr.strokeLineJoin, 0);
        one.paint.setStrokeCap(cap == 1 ? Paint.Cap.ROUND : cap == 2 ? Paint.Cap.SQUARE : Paint.Cap.BUTT);
        one.paint.setStrokeJoin(join == 1 ? Paint.Join.ROUND : join == 2 ? Paint.Join.BEVEL : Paint.Join.MITER);
        one.paint.setStrokeMiter(v.number(attr.strokeMiterLimit, 4));
        return one;
    }

    private static Path trimmed(Path path, float start, float end, float offset) {
        if (start == 0 && end == 1) return path;
        final PathMeasure measure = new PathMeasure(path, false);
        final Path part = new Path();
        final float length = measure.getLength(), from = (start + offset) % 1 * length, to = (end + offset) % 1 * length;
        if (from > to) {
            measure.getSegment(from, length, part, true);
            measure.getSegment(0, to, part, true);
        } else measure.getSegment(from, to, part, true);
        part.rLineTo(0, 0);
        return part;
    }

    private static PorterDuff.Mode mode(int number) {
        switch (number) {
            case 3: return PorterDuff.Mode.SRC_OVER;
            case 9: return PorterDuff.Mode.SRC_ATOP;
            case 14: return PorterDuff.Mode.MULTIPLY;
            case 15: return PorterDuff.Mode.SCREEN;
            case 16: return PorterDuff.Mode.ADD;
            default: return PorterDuff.Mode.SRC_IN;
        }
    }

    // ---- the picture ----

    private void settle() {
        drawn = null;
        setAutoMirrored(state.mirrored);
        if (state.tint != null) {
            setTintMode(state.mode);
            setTintList(state.tint);
        }
    }

    @Override public void draw(Canvas canvas) {
        final Rect at = getBounds();
        if (at.isEmpty() || state.wide <= 0) return;
        final float[] m = new float[9];
        canvas.getMatrix().getValues(m);
        float x = (float) Math.hypot(m[Matrix.MSCALE_X], m[Matrix.MSKEW_Y]), y = (float) Math.hypot(m[Matrix.MSKEW_X], m[Matrix.MSCALE_Y]);
        if (!(x > 0) || !(y > 0)) x = y = 1;
        final int wide = Math.max(1, Math.min(LARGEST, Math.round(at.width() * x))), high = Math.max(1, Math.min(LARGEST, Math.round(at.height() * y)));
        final int[] now = getState();
        if (drawn == null || drawn.getWidth() != wide || drawn.getHeight() != high || !Arrays.equals(drawnState, now)) {
            final Bitmap made = Bitmap.createBitmap(wide, high, Bitmap.Config.ARGB_8888);
            final Matrix all = new Matrix();
            all.setScale(wide / state.wide, high / state.high);
            state.root.draw(new Canvas(made), all, now);
            drawn = made;
            drawnState = now.clone();
        }
        paint.setAlpha(Math.round(state.alpha * state.opacity));
        paint.setColorFilter(filter);
        final int saved = canvas.save();
        if (isAutoMirrored() && getLayoutDirection() == 1) canvas.scale(-1, 1, at.exactCenterX(), at.exactCenterY());
        canvas.drawBitmap(drawn, null, at, paint);
        canvas.restoreToCount(saved);
    }

    @Override public int getIntrinsicWidth() { return state.width > 0 ? Math.max(1, (int) state.width) : -1; }
    @Override public int getIntrinsicHeight() { return state.height > 0 ? Math.max(1, (int) state.height) : -1; }
    @Override public int getOpacity() { return PixelFormat.TRANSLUCENT; }
    @Override public int getAlpha() { return state.alpha; }
    @Override public void setAlpha(int alpha) {
        if (state.alpha == alpha) return;
        state.alpha = alpha;
        invalidateSelf();
    }
    @Override public ColorFilter getColorFilter() { return filter; }
    @Override public void setColorFilter(ColorFilter filter) {
        this.filter = filter;
        invalidateSelf();
    }
    @Override public boolean isStateful() { return super.isStateful() || state.tint != null && state.tint.isStateful(); }
    @Override public ConstantState getConstantState() { return state; }
    @Override public Drawable mutate() {
        state = new State(state);
        return this;
    }
}
