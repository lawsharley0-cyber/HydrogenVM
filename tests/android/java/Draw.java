package hvm.screens;

import android.app.Activity;
import android.graphics.*;
import android.graphics.drawable.*;
import android.os.Bundle;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;

/** What android.graphics draws, pixel by pixel. Built with Screens.java. */
public class Draw extends Activity implements SurfaceHolder.Callback {
    static final int RED = 0xFFFF0000, GREEN = 0xFF00FF00, BLUE = 0xFF0000FF, BLACK = 0xFF000000, WHITE = 0xFFFFFFFF;
    static int count;

    static void say(boolean good) { Screens.check(++count, good); }

    static Paint paint(int color) {
        Paint p = new Paint();
        p.setColor(color);
        return p;
    }

    static Bitmap page(int w, int h) { return Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888); }

    static boolean same(RectF r, float left, float top, float right, float bottom) { return r.left == left && r.top == top && r.right == right && r.bottom == bottom; }

    static boolean near(float a, float b, float by) { return Math.abs(a - b) <= by; }

    static boolean near(int color, int other, int by) {
        for (int i = 0; i < 32; i += 8) if (Math.abs((color >>> i & 255) - (other >>> i & 255)) > by) return false;
        return true;
    }

    /** How much of the picture is covered, in whole pixels. */
    static float ink(Bitmap b) {
        int[] all = new int[b.getWidth() * b.getHeight()];
        b.getPixels(all, 0, b.getWidth(), 0, 0, b.getWidth(), b.getHeight());
        float sum = 0;
        for (int c : all) sum += (c >>> 24) / 255f;
        return sum;
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        matrices();
        bitmaps();
        shapes();
        modes();
        paths();
        texts();
        regions();
        files();
        drawables();
        lines();
        SurfaceView view = new SurfaceView(this);
        view.getHolder().addCallback(this);
        setContentView(view);
    }

    void matrices() {
        Matrix m = new Matrix();
        m.setRotate(90);
        m.postTranslate(10, 0);
        m.preScale(2, 3);
        float[] p = {1, 1};
        m.mapPoints(p);
        say(p[0] == 7 && p[1] == 2);   // (1,1) -> (2,3) -> (-3,2) -> (7,2)
        Matrix back = new Matrix();
        say(m.invert(back));
        back.mapPoints(p);
        RectF r = new RectF(0, 0, 1, 1);
        say(near(p[0], 1, .001f) && near(p[1], 1, .001f) && m.mapRect(r) && same(r, 7, 0, 10, 2));
        m.setRectToRect(new RectF(0, 0, 10, 10), new RectF(0, 0, 40, 20), Matrix.ScaleToFit.CENTER);
        float[] v = new float[9];
        m.getValues(v);
        say(v[Matrix.MSCALE_X] == 2 && v[Matrix.MSCALE_Y] == 2 && v[Matrix.MTRANS_X] == 10 && v[Matrix.MTRANS_Y] == 0);
        m.setPolyToPoly(new float[] {0, 0, 10, 0, 10, 10, 0, 10}, 0, new float[] {1, 1, 9, 3, 12, 14, -2, 9}, 0, 4);
        float[] q = {10, 10, 0, 10, 10, 0};
        m.mapPoints(q);
        say(near(q[0], 12, .01f) && near(q[1], 14, .01f) && near(q[2], -2, .01f) && near(q[3], 9, .01f) && near(q[4], 9, .01f) && near(q[5], 3, .01f));
        Camera eye = new Camera();
        eye.rotateY(60);
        eye.getMatrix(m);
        float[] s = {288, 0, -288, 0, 0, 100};
        m.mapPoints(s);   // half as wide, and the right side is further away
        say(near(s[0], 144 / (1 + .5f * .8660254f), .1f) && near(s[2], -144 / (1 - .5f * .8660254f), .1f) && near(s[5], 100, .01f));
        say(new Matrix().isIdentity() && new Matrix().equals(new Matrix()) && !m.equals(back));
    }

    void bitmaps() {
        Bitmap b = page(3, 2);
        b.setPixel(1, 0, 0x80FF0000);
        say(b.getPixel(1, 0) == 0x80FF0000 && b.getPixel(0, 0) == 0 && b.isMutable() && b.hasAlpha() && b.getRowBytes() == 12 && b.getByteCount() == 24);
        ByteBuffer bytes = ByteBuffer.allocate(24);
        b.copyPixelsToBuffer(bytes);
        bytes.rewind();
        Bitmap from = page(3, 2);
        from.copyPixelsFromBuffer(bytes);
        say(bytes.array()[4] == (byte) 128 && bytes.array()[7] == (byte) 128 && from.sameAs(b));   // as its alpha has made them
        int[] colors = {RED, GREEN, BLUE, WHITE, BLACK, 0xFF808080};
        Bitmap fixed = Bitmap.createBitmap(colors, 3, 2, Bitmap.Config.RGB_565);
        say(fixed.getPixel(0, 0) == RED && fixed.getPixel(2, 0) == BLUE && !fixed.isMutable() && !fixed.hasAlpha() && near(fixed.getPixel(2, 1), 0xFF808080, 8));
        try {
            fixed.setPixel(0, 0, 0);
            say(false);
        } catch (IllegalStateException e) { say(true); }
        Bitmap part = Bitmap.createBitmap(fixed, 1, 0, 2, 2);
        say(part.getWidth() == 2 && part.getPixel(0, 0) == GREEN && part.getPixel(1, 0) == BLUE);
        Matrix mirror = new Matrix();
        mirror.setScale(-1, 1);
        Bitmap turned = Bitmap.createBitmap(fixed, 0, 0, 3, 2, mirror, false);
        say(turned.getPixel(0, 0) == BLUE && turned.getPixel(2, 0) == RED);
        Bitmap large = Bitmap.createScaledBitmap(fixed, 6, 4, false);
        say(large.getWidth() == 6 && large.getPixel(1, 1) == RED && large.getPixel(2, 1) == GREEN && large.getPixel(5, 0) == BLUE);
        Bitmap same = b.copy(Bitmap.Config.ARGB_8888, true);
        boolean equal = same.sameAs(b);
        same.eraseColor(GREEN);
        say(equal && !same.sameAs(b) && same.getPixel(2, 1) == GREEN && b.getPixel(1, 0) == 0x80FF0000);
        same.recycle();
        say(same.isRecycled());
    }

    void shapes() {
        Bitmap b = page(20, 20);
        Canvas c = new Canvas(b);
        say(c.getWidth() == 20 && c.getHeight() == 20 && c.getSaveCount() == 1 && !c.isOpaque());
        c.drawRect(2, 3, 6, 8, paint(RED));
        say(b.getPixel(2, 3) == RED && b.getPixel(5, 7) == RED && b.getPixel(6, 7) == 0 && b.getPixel(1, 3) == 0 && ink(b) == 20);
        int before = c.save();
        c.translate(10, 10);
        c.scale(2, 2);
        c.clipRect(0, 0, 2, 2);
        say(before == 1 && c.getClipBounds().equals(new Rect(0, 0, 2, 2)) && c.quickReject(3, 3, 4, 4, Canvas.EdgeType.BW) && !c.quickReject(1, 1, 4, 4, Canvas.EdgeType.BW));
        c.drawColor(BLUE);
        c.restoreToCount(before);
        say(b.getPixel(10, 10) == BLUE && b.getPixel(13, 13) == BLUE && b.getPixel(14, 13) == 0 && b.getPixel(9, 10) == 0);
        b.eraseColor(0);
        Paint edge = paint(GREEN);
        edge.setStyle(Paint.Style.STROKE);
        edge.setStrokeWidth(2);
        c.drawRect(3, 3, 13, 13, edge);
        say(b.getPixel(2, 2) == GREEN && b.getPixel(3, 8) == GREEN && b.getPixel(4, 8) == 0 && b.getPixel(8, 8) == 0 && ink(b) == 80);
        b.eraseColor(0);
        edge.setStrokeWidth(0);
        c.drawLine(2.5f, 4.5f, 9.5f, 4.5f, edge);
        c.drawPoint(15.5f, 15.5f, edge);
        say(b.getPixel(5, 4) == GREEN && b.getPixel(5, 5) == 0 && b.getPixel(5, 3) == 0 && b.getPixel(15, 15) == GREEN);
        Bitmap small = Bitmap.createBitmap(new int[] {RED, GREEN, BLUE, WHITE}, 2, 2, Bitmap.Config.ARGB_8888);
        b.eraseColor(0);
        c.drawBitmap(small, 4, 5, null);
        c.drawBitmap(small, new Rect(1, 0, 2, 2), new Rect(10, 10, 14, 18), null);
        say(b.getPixel(4, 5) == RED && b.getPixel(5, 6) == WHITE && b.getPixel(6, 5) == 0 && b.getPixel(10, 13) == GREEN && b.getPixel(13, 17) == WHITE && b.getPixel(14, 17) == 0);
        small.setDensity(160);
        b.setDensity(320);
        c = new Canvas(b);
        b.eraseColor(0);
        c.drawBitmap(small, 2, 2, null);   // made for a screen with half as many pixels
        say(near(b.getPixel(2, 2), RED, 90) && ink(b) > 15.9f && small.getScaledWidth(c) == 4);
        b.eraseColor(0);
        c.drawBitmap(new int[] {RED, 0, BLUE, GREEN}, 0, 2, 1, 1, 2, 2, true, null);
        say(b.getPixel(1, 1) == RED && b.getPixel(2, 1) == 0 && b.getPixel(1, 2) == BLUE);
        b.eraseColor(0);
        Paint faint = new Paint();
        faint.setAlpha(128);
        c.drawBitmap(Bitmap.createBitmap(new int[] {WHITE}, 1, 1, Bitmap.Config.ARGB_8888), 0, 0, faint);
        say(near(b.getPixel(0, 0), 0x80FFFFFF, 1));
        b.eraseColor(0);
        small.setDensity(320);
        c.drawBitmapMesh(small, 1, 1, new float[] {0, 0, 10, 0, 0, 10, 10, 10}, 0, null, 0, null);
        say(b.getPixel(1, 1) == RED && b.getPixel(8, 1) == GREEN && b.getPixel(1, 8) == BLUE && b.getPixel(8, 8) == WHITE && ink(b) == 100);
        b.eraseColor(0);
        c.drawVertices(Canvas.VertexMode.TRIANGLE_STRIP, 8, new float[] {0, 0, 4, 0, 0, 4, 4, 4}, 0, null, 0, new int[] {RED, RED, RED, RED}, 0, null, 0, 0, new Paint());
        say(ink(b) == 16 && b.getPixel(3, 3) == RED);
    }

    void modes() {
        int[] half = new int[4];
        int i = 0;
        for (PorterDuff.Mode mode : new PorterDuff.Mode[] {PorterDuff.Mode.DST_IN, PorterDuff.Mode.XOR, PorterDuff.Mode.MULTIPLY, PorterDuff.Mode.ADD}) {
            Bitmap b = page(2, 1);
            Canvas c = new Canvas(b);
            c.drawColor(0xFFFF8000);
            Paint p = paint(mode == PorterDuff.Mode.MULTIPLY || mode == PorterDuff.Mode.ADD ? 0xFF808080 : 0x80000000);
            p.setXfermode(new PorterDuffXfermode(mode));
            c.drawRect(0, 0, 1, 1, p);
            half[i++] = b.getPixel(0, 0);
            if (b.getPixel(1, 0) != 0xFFFF8000) half[0] = 0;
        }
        say(near(half[0], 0x80FF8000, 2) && near(half[1], 0x7FFF8000, 2) && near(half[2], 0xFF804000, 2) && near(half[3], 0xFFFFFF80, 2));
        Bitmap b = page(4, 1);
        Canvas c = new Canvas(b);
        c.drawColor(BLACK);
        int at = c.saveLayerAlpha(0, 0, 2, 1, 128, Canvas.ALL_SAVE_FLAG);
        c.drawColor(WHITE);
        c.restoreToCount(at);
        say(near(b.getPixel(1, 0), 0xFF808080, 1) && b.getPixel(2, 0) == BLACK);
        // Without CLIP_TO_LAYER only what is drawn inside the layer's bounds goes to the layer, the rest past it: so a view fades its edge.
        c.drawColor(BLACK);
        at = c.saveLayer(2, 0, 4, 1, null, Canvas.HAS_ALPHA_LAYER_SAVE_FLAG);
        c.drawColor(GREEN);
        Paint away = new Paint();
        away.setXfermode(new PorterDuffXfermode(PorterDuff.Mode.DST_OUT));
        c.drawRect(3, 0, 4, 1, away);
        c.restoreToCount(at);
        say(b.getPixel(0, 0) == GREEN && b.getPixel(2, 0) == GREEN && b.getPixel(3, 0) == BLACK);
        c.drawColor(BLACK);
        Paint p = new Paint();
        p.setShader(new LinearGradient(0, 0, 4, 0, RED, BLUE, Shader.TileMode.CLAMP));
        c.drawPaint(p);
        say(near(b.getPixel(0, 0), 0xFFDF0020, 2) && near(b.getPixel(3, 0), 0xFF2000DF, 2));
        p.setShader(new BitmapShader(Bitmap.createBitmap(new int[] {RED, GREEN}, 2, 1, Bitmap.Config.ARGB_8888), Shader.TileMode.REPEAT, Shader.TileMode.CLAMP));
        c.drawPaint(p);
        say(b.getPixel(0, 0) == RED && b.getPixel(3, 0) == GREEN && b.getPixel(2, 0) == RED);
        p = paint(0xFF204060);
        p.setColorFilter(new PorterDuffColorFilter(GREEN, PorterDuff.Mode.SRC_IN));
        c.drawRect(0, 0, 1, 1, p);
        p.setColorFilter(new LightingColorFilter(0xFF8000, 0x10));
        c.drawRect(1, 0, 2, 1, p);
        ColorMatrix gray = new ColorMatrix();
        gray.setSaturation(0);
        p.setColor(RED);
        p.setColorFilter(new ColorMatrixColorFilter(gray));
        c.drawRect(2, 0, 3, 1, p);
        say(b.getPixel(0, 0) == GREEN && near(b.getPixel(1, 0), 0xFF202010, 1) && near(b.getPixel(2, 0), 0xFF363636, 1));
        float[] hsv = new float[3];
        Color.colorToHSV(0xFF408020, hsv);
        say(near(hsv[0], 100, .5f) && near(hsv[1], .75f, .01f) && near(hsv[2], .502f, .01f) && near(Color.HSVToColor(hsv), 0xFF408020, 1) && Color.parseColor("#102030") == 0xFF102030);
    }

    void paths() {
        Bitmap b = page(100, 100);
        Canvas c = new Canvas(b);
        Paint soft = new Paint(Paint.ANTI_ALIAS_FLAG);
        c.drawCircle(50, 50, 40, soft);
        say(near(ink(b), (float) Math.PI * 1600, 12) && b.getPixel(50, 50) == BLACK && b.getPixel(12, 12) == 0);
        Path p = new Path();
        p.addRect(10, 10, 90, 90, Path.Direction.CW);
        p.addCircle(50, 50, 20, Path.Direction.CW);
        b.eraseColor(0);
        c.drawPath(p, soft);
        boolean whole = b.getPixel(50, 50) == BLACK;
        p.setFillType(Path.FillType.EVEN_ODD);
        b.eraseColor(0);
        c.drawPath(p, soft);
        say(whole && b.getPixel(50, 50) == 0 && near(ink(b), 6400 - (float) Math.PI * 400, 8));
        RectF r = new RectF();
        p.computeBounds(r, true);
        say(same(r, 10, 10, 90, 90) && !p.isEmpty() && !p.isRect(r));
        Path line = new Path();
        line.moveTo(0, 0);
        line.lineTo(30, 0);
        line.rLineTo(0, 40);
        PathMeasure measure = new PathMeasure(line, false);
        float[] pos = new float[2], tan = new float[2];
        say(measure.getLength() == 70 && measure.getPosTan(50, pos, tan) && pos[0] == 30 && pos[1] == 20 && tan[1] == 1);
        b.eraseColor(0);
        Paint dashes = new Paint();
        dashes.setStyle(Paint.Style.STROKE);
        dashes.setStrokeWidth(4);
        dashes.setPathEffect(new DashPathEffect(new float[] {10, 5}, 0));
        Path flat = new Path();
        flat.moveTo(0, 50);
        flat.lineTo(60, 50);
        c.drawPath(flat, dashes);
        say(b.getPixel(5, 50) == BLACK && b.getPixel(12, 50) == 0 && b.getPixel(17, 50) == BLACK && near(ink(b), 160, 1));
        b.eraseColor(0);
        c.save();
        Path round = new Path();
        round.addOval(new RectF(20, 20, 60, 60), Path.Direction.CW);
        c.clipPath(round);
        c.drawColor(RED);
        c.restore();
        say(b.getPixel(40, 40) == RED && b.getPixel(22, 22) == 0 && near(ink(b), (float) Math.PI * 400, 8));
        b.eraseColor(0);
        Paint glow = new Paint();
        glow.setMaskFilter(new BlurMaskFilter(6, BlurMaskFilter.Blur.NORMAL));
        c.drawRect(30, 30, 70, 70, glow);
        int out = b.getPixel(27, 50) >>> 24, in = b.getPixel(33, 50) >>> 24;
        say(out > 10 && out < 128 && in > 128 && in < 250 && b.getPixel(50, 50) == BLACK && near(ink(b), 1600, 40));
    }

    void texts() {
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setTextSize(100);
        Paint.FontMetrics f = p.getFontMetrics();
        say(near(f.ascent, -92.8f, 1) && near(f.descent, 24.4f, 1) && f.top <= f.ascent && f.bottom >= f.descent && near(p.ascent(), f.ascent, .01f));
        float[] widths = new float[4];
        float all = p.measureText("Will");
        say(p.getTextWidths("Will", widths) == 4 && near(widths[0] + widths[1] + widths[2] + widths[3], all, .5f) && widths[0] > 3 * widths[2] && widths[2] == widths[3] && all > 120 && all < 220);
        Rect r = new Rect();
        p.getTextBounds("H", 0, 1, r);
        say(r.bottom == 0 && near(r.top, -71, 2) && r.left >= 4 && r.right < widths[0]);   // a capital is 0.711 high
        Bitmap b = page(120, 120);
        Canvas c = new Canvas(b);
        c.drawText("H", 10, 100, p);
        boolean stands = b.getPixel(10 + r.left + 3, 60) == BLACK && b.getPixel(10 + (r.left + r.right) / 2, 40) == 0 && b.getPixel(10 + r.left + 3, 102) == 0;
        float one = ink(b);
        b.eraseColor(0);
        p.setTextAlign(Paint.Align.RIGHT);
        c.drawText("H", 110, 100, p);
        say(stands && near(ink(b), one, 2) && b.getPixel(111, 60) == 0 && one > 1500);
        p.setTextAlign(Paint.Align.LEFT);
        p.setTypeface(Typeface.DEFAULT_BOLD);
        b.eraseColor(0);
        c.drawText("H", 10, 100, p);
        say(ink(b) > one * 1.2f && Typeface.DEFAULT_BOLD.isBold() && Typeface.create("sans-serif", Typeface.ITALIC).isItalic());
        float[] room = new float[1];
        p.setTypeface(null);
        say(p.breakText("Hello you", true, p.measureText("Hello") + 5, room) == 5 && room[0] == p.measureText("Hello"));
        b.eraseColor(0);
        p.setTextSize(40);
        c.drawText("\u4f60", 10, 80, p);   // a letter that Android 4's own font doesn't have
        say(p.measureText("\u200b") == 0 && p.measureText("\u4f60") > 10);
    }

    void regions() {
        Region a = new Region(0, 0, 10, 10);
        say(a.isRect() && a.op(new Rect(5, 5, 15, 15), Region.Op.DIFFERENCE) && a.isComplex() && a.contains(2, 2) && !a.contains(7, 7) && a.contains(7, 2));
        say(a.op(new Rect(5, 5, 10, 10), Region.Op.UNION) && a.isRect() && a.getBounds().equals(new Rect(0, 0, 10, 10)));
        Path p = new Path();
        p.addCircle(50, 50, 30, Path.Direction.CW);
        Region circle = new Region();
        say(circle.setPath(p, new Region(0, 0, 50, 100)) && circle.contains(30, 50) && !circle.contains(51, 50) && !circle.contains(22, 22) && circle.getBounds().right == 50);
        int area = 0;
        Rect r = new Rect();
        for (RegionIterator i = new RegionIterator(circle); i.next(r);) area += r.width() * r.height();
        say(near(area, (float) Math.PI * 450, 20));
    }

    void files() {
        Bitmap b = Bitmap.createBitmap(new int[] {RED, 0x8000FF00, 0, BLUE}, 2, 2, Bitmap.Config.ARGB_8888);
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        say(b.compress(Bitmap.CompressFormat.PNG, 100, out) && out.toByteArray()[1] == 'P');
        byte[] png = out.toByteArray();
        Bitmap again = BitmapFactory.decodeByteArray(png, 0, png.length);
        say(again.getPixel(0, 0) == RED && near(again.getPixel(1, 0), 0x8000FF00, 1) && again.getPixel(0, 1) == 0 && again.hasAlpha());
        BitmapFactory.Options o = new BitmapFactory.Options();
        o.inJustDecodeBounds = true;
        say(BitmapFactory.decodeStream(new ByteArrayInputStream(png), null, o) == null && o.outWidth == 2 && o.outHeight == 2 && o.outMimeType.equals("image/png"));
        say(BitmapFactory.decodeByteArray(new byte[] {1, 2, 3}, 0, 3) == null);
        Bitmap res = BitmapFactory.decodeResource(getResources(), R.drawable.four);   // for 160 dpi, and this screen has more
        float by = getResources().getDisplayMetrics().densityDpi / 160f;
        o = new BitmapFactory.Options();
        o.inScaled = false;
        Bitmap own = BitmapFactory.decodeResource(getResources(), R.drawable.four, o);
        say(res.getWidth() == (int) (4 * by + .5f) && own.getWidth() == 4 && own.getPixel(1, 0) == GREEN && own.getPixel(0, 1) == 0xFFFFFF00);
        o.inSampleSize = 2;
        Bitmap small = BitmapFactory.decodeResource(getResources(), R.drawable.four, o);
        say(small.getWidth() == 2 && small.getHeight() == 1);
    }

    void drawables() {
        Drawable d = getResources().getDrawable(R.drawable.button);
        Bitmap b = page(60, 40);
        Canvas c = new Canvas(b);
        d.setBounds(0, 0, 60, 40);
        d.draw(c);
        say(d instanceof StateListDrawable && d.getIntrinsicWidth() == 60 && b.getPixel(0, 0) == 0 && b.getPixel(0, 20) == GREEN && near(b.getPixel(4, 20), 0xFFEE0011, 12) && near(b.getPixel(55, 20), 0xFF1100EE, 12));
        Rect pad = new Rect();
        say(d.isStateful() && d.getPadding(pad) && pad.equals(new Rect(1, 2, 3, 4)) && d.setState(new int[] {android.R.attr.state_pressed}));
        d.draw(c);
        say(b.getPixel(0, 0) == 0xFF123456 && b.getPixel(30, 20) == 0xFF123456);
        d = getResources().getDrawable(R.drawable.frame);
        b.eraseColor(0);
        d.setBounds(10, 10, 30, 25);
        d.draw(c);
        say(d instanceof NinePatchDrawable && b.getPixel(11, 11) == RED && b.getPixel(12, 12) == BLUE && b.getPixel(27, 22) == BLUE && b.getPixel(28, 22) == RED && b.getPixel(29, 24) == RED && b.getPixel(30, 24) == 0
                && d.getPadding(pad) && pad.equals(new Rect(1, 1, 1, 1)));
        LayerDrawable layers = (LayerDrawable) getResources().getDrawable(R.drawable.layers);
        layers.setBounds(0, 0, 60, 40);
        layers.draw(c);
        say(layers.getNumberOfLayers() == 2 && layers.findDrawableByLayerId(R.id.dial) instanceof BitmapDrawable && b.getPixel(3, 0) == BLACK && b.getPixel(4, 0) == RED && b.getPixel(4, 3) == 0xFFFFFF00 && b.getPixel(11, 3) == 0xFFFFFF00 && b.getPixel(12, 3) == BLACK && b.getPixel(4, 4) == BLACK);
        say(getResources().getDrawable(R.drawable.four) != getResources().getDrawable(R.drawable.four)
                && ((BitmapDrawable) getResources().getDrawable(R.drawable.four)).getBitmap() == ((BitmapDrawable) getResources().getDrawable(R.drawable.four)).getBitmap());
        AnimationDrawable frames = new AnimationDrawable();
        frames.addFrame(new ColorDrawable(RED), 50);
        frames.addFrame(new ColorDrawable(BLUE), 50);
        frames.setBounds(0, 0, 5, 5);
        frames.draw(c);
        say(frames.getNumberOfFrames() == 2 && b.getPixel(1, 1) == RED);
    }

    /** <vector>: what the games built for Android 5 and later have for most of their signs. */
    void lines() {
        Drawable d = getResources().getDrawable(R.drawable.lines);
        float density = getResources().getDisplayMetrics().density;
        say(d.getIntrinsicWidth() == (int) (24 * density) && d.getIntrinsicHeight() == (int) (24 * density));
        Bitmap b = page(24, 24);
        d.setBounds(0, 0, 24, 24);
        d.draw(new Canvas(b));
        say(b.getPixel(1, 1) == RED && b.getPixel(4, 4) == 0 && near(b.getPixel(16, 4), GREEN, 2) && b.getPixel(12, 0) == 0);   // a hole, arcs
        say(b.getPixel(7, 16) == BLUE && b.getPixel(1, 13) == 0 && b.getPixel(13, 13) == BLACK && b.getPixel(18, 21) == 0 && b.getPixel(17, 14) == 0);   // turned, clipped
        say(b.getPixel(4, 21) == WHITE && b.getPixel(20, 21) == 0);   // a line, half of it
        say(near(b.getPixel(20, 12), 0xFFEF000F, 12) && near(b.getPixel(20, 19), 0xFF0F00EF, 12));   // a gradient
        d = d.mutate();
        d.setColorFilter(0xFF102030, PorterDuff.Mode.SRC_IN);
        d.setAlpha(128);
        b.eraseColor(0);
        d.draw(new Canvas(b));
        say(near(b.getPixel(1, 1), 0x80102030, 3) && b.getPixel(4, 4) == 0);
        b.eraseColor(0);
        d = getResources().getDrawable(R.drawable.moving);   // stands still, but is there
        d.setBounds(0, 0, 24, 24);
        d.draw(new Canvas(b));
        say(b.getPixel(1, 1) == RED);
    }

    // A game that draws on its surface without OpenGL.
    @Override public void surfaceCreated(SurfaceHolder h) {}

    @Override public void surfaceDestroyed(SurfaceHolder h) { }

    @Override public void surfaceChanged(SurfaceHolder h, int format, int w, int height) {
        Canvas c = h.lockCanvas();
        say(c != null && c.getWidth() == w && c.getHeight() == height && c.isOpaque() && h.lockCanvas() == null);
        c.drawColor(0xFF2040C0);
        Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
        p.setColor(WHITE);
        p.setTextSize(height / 8f);
        p.setTextAlign(Paint.Align.CENTER);
        c.drawText("Drawn on a Canvas", w / 2f, height / 2f, p);
        c.translate(50, 50);
        h.unlockCanvasAndPost(c);
        boolean again = h.lockCanvas(new Rect(0, 0, 10, 10)).getClipBounds().equals(new Rect(0, 0, 10, 10));
        c.drawColor(RED);
        h.unlockCanvasAndPost(c);
        say(again);
        try {
            h.unlockCanvasAndPost(c);
            say(false);
        } catch (IllegalStateException e) { say(true); }
        Screens.check(0, count == 76);
    }
}
