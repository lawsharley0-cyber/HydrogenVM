package hvm.screens;

import android.app.Activity;
import android.content.Context;
import android.graphics.*;
import android.graphics.drawable.*;
import android.opengl.Matrix;
import android.os.Bundle;
import android.os.SystemClock;
import android.text.*;
import android.text.style.*;
import android.view.Choreographer;
import android.view.Gravity;
import android.view.Menu;
import android.view.View;
import android.view.ViewGroup;
import android.widget.*;
import java.lang.reflect.Method;
import java.util.Arrays;

/** Android's text classes, and the parts of views that the libraries over them (AppCompat, Material, ConstraintLayout) ask for. Built with Screens.java. */
public class Words extends Activity {
    static int count;

    static void say(boolean good) { Screens.check(++count, good); }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        texts();
        lines();
        beside();
        groups();
        small();
        newer();
        shapes();
        room();
        setContentView(new FrameLayout(this));
        frames();   // the last ones come from the frame callbacks
    }

    void texts() {
        say(TextUtils.isEmpty(null) && TextUtils.isEmpty("") && !TextUtils.isEmpty(" "));
        say(TextUtils.join("-", new Object[] {"a", 2, 'c'}).equals("a-2-c") && TextUtils.join("", Arrays.asList()).equals(""));
        say(Arrays.toString(TextUtils.split("x,y,,z", ",")).equals("[x, y, , z]") && TextUtils.split("", ",").length == 0);
        say(TextUtils.equals(new StringBuilder("ab"), "ab") && !TextUtils.equals("ab", "ac") && TextUtils.equals(null, null));
        say(TextUtils.htmlEncode("<a & 'b'>").equals("&lt;a &amp; &#39;b&#39;&gt;") && TextUtils.isDigitsOnly("0123") && !TextUtils.isDigitsOnly("1a"));
        say(TextUtils.getTrimmedLength("  ab ") == 2 && TextUtils.indexOf("hello", 'l') == 2 && TextUtils.lastIndexOf("hello", 'l') == 3);
        SpannableString s = new SpannableString("red and bold");
        ForegroundColorSpan red = new ForegroundColorSpan(Views.RED);
        StyleSpan bold = new StyleSpan(Typeface.BOLD);
        s.setSpan(red, 0, 3, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        s.setSpan(bold, 8, 12, Spanned.SPAN_INCLUSIVE_INCLUSIVE);
        say(s.length() == 12 && s.getSpanStart(red) == 0 && s.getSpanEnd(red) == 3 && s.getSpans(0, 12, Object.class).length == 2 && s.getSpans(4, 7, Object.class).length == 0);
        say(s.getSpans(0, 12, StyleSpan.class)[0] == bold && s.nextSpanTransition(0, 12, Object.class) == 3 && s.toString().equals("red and bold"));
        SpannableStringBuilder b = new SpannableStringBuilder(s);
        b.insert(0, "so ").append("!").delete(6, 10);
        say(b.toString().equals("so red bold!") && b.getSpanStart(red) == 3 && b.getSpanEnd(red) == 6 && b.getSpanStart(bold) == 7 && b.getSpanEnd(bold) == 12);
        Spanned part = (Spanned) b.subSequence(3, 8);
        say(part.toString().equals("red b") && part.getSpanEnd(red) == 3 && part.getSpanStart(bold) == 4);
        final StringBuilder heard = new StringBuilder();
        b.setSpan(new TextWatcher() {
            public void beforeTextChanged(CharSequence t, int start, int n, int after) { heard.append("b").append(start).append(n).append(after); }
            public void onTextChanged(CharSequence t, int start, int n, int after) { heard.append("o"); }
            public void afterTextChanged(Editable t) { heard.append("a").append(t.length()); }
        }, 0, b.length(), Spanned.SPAN_INCLUSIVE_INCLUSIVE);
        b.replace(0, 2, "now");
        say(heard.toString().equals("b023oa13") && b.toString().startsWith("now red"));
        b.setFilters(new InputFilter[] {new InputFilter.LengthFilter(15)});
        b.append("?????");
        say(b.length() == 15);
        say(new SpannedString(s).getSpans(0, 3, ForegroundColorSpan.class)[0].getForegroundColor() == Views.RED && TextUtils.concat("a", s).length() == 13);
    }

    void lines() {
        TextPaint p = new TextPaint();
        p.setTextSize(20);
        p.setColor(Views.RED);
        String text = "one two three four five six seven eight nine ten";
        StaticLayout all = new StaticLayout(text, p, 120, Layout.Alignment.ALIGN_NORMAL, 1, 0, false);
        boolean fit = all.getLineCount() > 3;
        for (int i = 0; i < all.getLineCount(); ++i) fit &= all.getLineMax(i) <= 120 && all.getLineStart(i) < all.getLineEnd(i) && (i == 0 || text.charAt(all.getLineStart(i) - 1) == ' ');
        say(fit && all.getLineEnd(all.getLineCount() - 1) == text.length() && all.getHeight() == all.getLineTop(all.getLineCount()));
        say(new StaticLayout("a\nb\n\nc", p, 120, Layout.Alignment.ALIGN_NORMAL, 1, 0, false).getLineCount() == 4);
        Bitmap page = Draw.page(130, all.getHeight());
        all.draw(new Canvas(page));
        int first = all.getLineBottom(0);
        say(Views.count(page, Views.RED, 0, 0, 130, first) > 10 && Views.count(page, Views.RED, 0, first, 130, all.getLineBottom(1)) > 10 && Views.count(page, Views.RED, 121, 0, 130, page.getHeight()) == 0);
        StaticLayout middle = new StaticLayout("hi", p, 120, Layout.Alignment.ALIGN_CENTER, 1, 0, false);
        say(Math.abs(middle.getLineLeft(0) - (120 - p.measureText("hi")) / 2) <= 1 && middle.getLineForOffset(1) == 0 && Layout.getDesiredWidth("hi", p) >= p.measureText("hi"));
        SpannableString s = new SpannableString("big small");
        s.setSpan(new RelativeSizeSpan(3), 0, 3, 0);
        s.setSpan(new BackgroundColorSpan(Views.GREEN), 4, 9, 0);
        StaticLayout styled = new StaticLayout(s, p, 400, Layout.Alignment.ALIGN_NORMAL, 1, 0, false);
        page = Draw.page(400, styled.getHeight());
        styled.draw(new Canvas(page));
        say(styled.getHeight() > 2 * middle.getHeight() && Views.count(page, Views.GREEN, 0, 0, 400, page.getHeight()) > 200);
        StaticLayout mixed = new StaticLayout("ab \u05D0\u05D1 12", p, 400, Layout.Alignment.ALIGN_NORMAL, 1, 0, false);
        say(mixed.getParagraphDirection(0) == 1 && mixed.getPrimaryHorizontal(1) > 0 && mixed.getPrimaryHorizontal(6) < mixed.getPrimaryHorizontal(4) && mixed.getPrimaryHorizontal(6) > mixed.getPrimaryHorizontal(2) && new StaticLayout("\u05D0b", p, 400, Layout.Alignment.ALIGN_NORMAL, 1, 0, false).getParagraphDirection(0) == -1);
        CharSequence cut = TextUtils.ellipsize(text, p, 100, TextUtils.TruncateAt.END);
        say(cut.length() < text.length() && cut.toString().startsWith("one") && cut.toString().endsWith("\u2026") && p.measureText(cut.toString()) <= 100);
        BoringLayout.Metrics plain = BoringLayout.isBoring("plain", p);
        say(plain != null && plain.width >= (int) p.measureText("plain") && BoringLayout.isBoring("two\nlines", p) == null);
    }

    static Drawable block(int color, int w, int h) {
        GradientDrawable d = new GradientDrawable();
        d.setColor(color);
        d.setSize(w, h);
        return d;
    }

    void beside() {
        TextView t = new TextView(this);
        t.setText("wide words");
        int any = View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED);
        t.measure(any, any);
        int w = t.getMeasuredWidth(), h = t.getMeasuredHeight();
        Drawable left = block(Views.GREEN, 30, 10), below = block(Views.RED, 20, 40);
        t.setCompoundDrawablesWithIntrinsicBounds(left, null, null, below);
        t.setCompoundDrawablePadding(5);
        t.measure(any, any);
        say(t.getMeasuredWidth() == w + 35 && t.getMeasuredHeight() == h + 45);
        say(t.getCompoundDrawables()[0] == left && t.getCompoundDrawables()[1] == null && t.getCompoundDrawables()[3] == below && t.getCompoundPaddingLeft() == 35 && t.getCompoundPaddingBottom() == 45);
        Bitmap b = Views.shot(t, w + 35, h + 45);
        say(Views.count(b, Views.GREEN, 0, 0, 30, h) == 300 && Views.count(b, Views.RED, 35, h + 5, b.getWidth(), h + 45) == 20 * 40);
        left.setBounds(0, 0, 4, 4);
        t.setCompoundDrawables(left, null, null, null);
        t.measure(any, any);
        say(t.getMeasuredWidth() == w + 9 && t.getMeasuredHeight() == h);
        ProgressBar bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setProgressDrawable(new ClipDrawable(new ColorDrawable(Views.RED), Gravity.LEFT, ClipDrawable.HORIZONTAL));
        bar.setProgress(25);
        say(Views.count(Views.shot(bar, 100, 10), Views.RED, 0, 0, 100, 10) == 250);
        ProgressBar own = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        own.setProgress(100);
        ((LayerDrawable) own.getProgressDrawable()).findDrawableByLayerId(android.R.id.progress).setColorFilter(Views.GREEN, PorterDuff.Mode.SRC_IN);
        say(Views.count(Views.shot(own, 100, 20), Views.GREEN, 0, 0, 100, 20) > 200);
    }

    static class Sides extends ViewGroup.MarginLayoutParams {
        int told = -1;

        Sides() { super(5, 5); }

        public void resolveLayoutDirection(int direction) { told = direction; }
    }

    static class Asks extends FrameLayout {
        boolean wanted;

        Asks(Context c) { super(c); }

        @Override protected void onMeasure(int w, int h) {
            super.onMeasure(w, h);
            wanted |= getChildAt(0).isLayoutRequested();
        }
    }

    static Asks asks;

    void groups() {
        FrameLayout all = new FrameLayout(this);
        final StringBuilder heard = new StringBuilder();
        all.setOnHierarchyChangeListener(new ViewGroup.OnHierarchyChangeListener() {
            public void onChildViewAdded(View parent, View child) { heard.append("+").append(((ViewGroup) parent).getChildCount()); }
            public void onChildViewRemoved(View parent, View child) { heard.append("-").append(((ViewGroup) parent).getChildCount()); }
        });
        View one = new View(this), two = new View(this);
        all.addView(one);
        all.addView(two, 0);
        all.removeView(one);
        all.removeAllViews();
        say(heard.toString().equals("+1+2-1-0"));
        Sides sides = new Sides();
        all.addView(one, sides);
        boolean once = sides.told == 0;
        one.setLayoutParams(sides = new Sides());
        say(once && sides.told == 0);
        boolean thrown = false;
        try { one.setLayoutParams(null); } catch (NullPointerException expected) { thrown = true; }
        say(thrown && one.getLayoutParams() == sides);
        final StringBuilder menus = new StringBuilder();
        Activity other = new Activity() {
            @Override public boolean onCreateOptionsMenu(Menu menu) { menus.append("c"); return true; }
            @Override public boolean onPrepareOptionsMenu(Menu menu) { menus.append("p"); return false; }   // nobody asks without a menu
        };
        say(other.onCreatePanelMenu(0, null) && other.onPreparePanel(0, null, null) && !other.onCreatePanelMenu(3, null) && menus.toString().equals("c"));
    }

    volatile int whole;
    volatile long wide;
    /** What Java and later versions of Android have, and libraries use wherever they run. */
    void newer() {
        java.util.regex.Matcher m = java.util.regex.Pattern.compile("([a-z])(\\d)").matcher("a1 b2 c3");
        StringBuffer out = new StringBuffer();
        while (m.find()) m.appendReplacement(out, "$2$1");
        say(m.appendTail(out).toString().equals("1a 2b 3c"));
        m.reset();
        m.region(3, 5);
        boolean there = m.lookingAt();
        java.util.regex.MatchResult kept = m.toMatchResult();
        m.reset();
        m.find();
        say(there && kept.group(1).equals("b") && kept.start() == 3 && m.group().equals("a1") && m.regionStart() == 0 && m.regionEnd() == 8);
        say("x".replaceAll("x", java.util.regex.Matcher.quoteReplacement("$1\\")).equals("$1\\") && m.pattern().toString().equals("([a-z])(\\d)"));
        java.util.concurrent.atomic.AtomicIntegerFieldUpdater<Words> ints = java.util.concurrent.atomic.AtomicIntegerFieldUpdater.newUpdater(Words.class, "whole");
        java.util.concurrent.atomic.AtomicLongFieldUpdater<Words> longs = java.util.concurrent.atomic.AtomicLongFieldUpdater.newUpdater(Words.class, "wide");
        say(ints.getAndAdd(this, 5) == 0 && ints.incrementAndGet(this) == 6 && ints.getAndSet(this, 2) == 6 && ints.decrementAndGet(this) == 1 && whole == 1
            && longs.addAndGet(this, 1L << 40) == 1L << 40 && longs.getAndIncrement(this) == 1L << 40 && wide == (1L << 40) + 1);
        char[] smile = {'a', 0xD83D, 0xDE00, 'b'};
        say(Character.codePointAt(smile, 1) == 0x1F600 && Character.codePointAt(smile, 1, 2) == 0xD83D && Character.codePointBefore(smile, 3) == 0x1F600
            && Character.codePointCount(smile, 0, 4) == 3 && Character.offsetByCodePoints(smile, 0, 4, 1, 1) == 3);
        ColorDrawable red = new ColorDrawable(0xFFFF0000);
        Bitmap b = Bitmap.createBitmap(1, 1, Bitmap.Config.ARGB_8888);
        call(red, "setTint", 0xFF00FF00);   // by name: this is built for an older Android
        red.setBounds(0, 0, 1, 1);
        red.draw(new Canvas(b));
        say(b.getPixel(0, 0) == 0xFF00FF00 && call(b, "getAllocationByteCount").equals(4) && call(b, "isPremultiplied").equals(true));
        Object builder = null;
        try {
            builder = Class.forName("android.text.StaticLayout$Builder").getMethod("obtain", CharSequence.class, int.class, int.class, TextPaint.class, int.class).invoke(null, "one\ntwo", 0, 7, new TextPaint(), 500);
        } catch (Exception e) { e.printStackTrace(); }
        call(builder, "setAlignment", Layout.Alignment.ALIGN_CENTER);
        call(builder, "setMaxLines", 5);
        StaticLayout two = (StaticLayout) call(builder, "build");
        say(two.getLineCount() == 2 && two.getWidth() == 500 && two.getAlignment() == Layout.Alignment.ALIGN_CENTER);
        boolean toTheLeft = false;
        try {
            Object by = Class.forName("android.text.TextDirectionHeuristics").getField("FIRSTSTRONG_LTR").get(null);
            Method rtl = Class.forName("android.text.TextDirectionHeuristic").getMethod("isRtl", CharSequence.class, int.class, int.class);
            toTheLeft = rtl.invoke(by, "\u05D0", 0, 1).equals(true) && rtl.invoke(by, "a", 0, 1).equals(false);
        } catch (Exception e) { e.printStackTrace(); }
        say(toTheLeft && call(new TextPaint(), "getLetterSpacing").equals(0f));
    }
    static Object call(Object on, String name, Object... with) {
        for (Method m : on.getClass().getMethods())
            if (m.getName().equals(name) && m.getParameterTypes().length == with.length)
                try { return m.invoke(on, with); } catch (Exception e) { throw new RuntimeException(e); }
        throw new IllegalStateException(name);
    }

    void small() {
        View v = new View(this);
        v.layout(10, 20, 30, 50);
        v.offsetLeftAndRight(5);
        v.offsetTopAndBottom(-5);
        say(v.getLeft() == 15 && v.getRight() == 35 && v.getTop() == 15 && v.getBottom() == 45);
        v.setMinimumWidth(7);
        int most = View.MeasureSpec.makeMeasureSpec(50, View.MeasureSpec.AT_MOST);
        say(View.resolveSizeAndState(40, most, 0) == 40 && View.resolveSizeAndState(60, most, 0) == (50 | View.MEASURED_STATE_TOO_SMALL) && View.combineMeasuredStates(1, 2) == 3);
        say(v.getMatrix().isIdentity());
        v.setPivotX(0);
        v.setPivotY(0);
        v.setScaleX(2);
        v.setTranslationX(3);
        float[] at = {4, 4};
        v.getMatrix().mapPoints(at);
        say(at[0] == 11 && at[1] == 4);
        v.setContentDescription("what it is");
        say("what it is".equals(v.getContentDescription()) && !v.isInEditMode());
        TextView t = new TextView(this);
        t.setEllipsize(TextUtils.TruncateAt.END);
        say(t.getEllipsize() == TextUtils.TruncateAt.END && t.getTransformationMethod() == null);
        t.setText("iii");
        int any = View.MeasureSpec.makeMeasureSpec(0, View.MeasureSpec.UNSPECIFIED);
        t.measure(any, any);
        int narrow = t.getMeasuredWidth();
        t.setAllCaps(true);
        t.measure(any, any);
        say(t.getMeasuredWidth() > narrow && t.getText().toString().equals("iii"));
        setTitle("Mine");
        say("Mine".equals(getTitle().toString()) && new Activity().getTitle() != null);
    }

    /** What is newer than Android 4.0. */
    void shapes() {
        boolean good = false;
        try {
            Path a = new Path(), b = new Path();
            a.addRect(0, 0, 20, 20, Path.Direction.CW);
            b.addRect(10, 10, 30, 30, Path.Direction.CW);
            Class<?> op = Class.forName("android.graphics.Path$Op");
            Method put = Path.class.getMethod("op", Path.class, op);
            Object cut = op.getField("DIFFERENCE").get(null);
            good = (Boolean) put.invoke(a, b, cut);
            Bitmap page = Draw.page(40, 40);
            new Canvas(page).drawPath(a, Draw.paint(Views.RED));
            good &= Views.count(page, Views.RED, 0, 0, 40, 40) == 300 && page.getPixel(15, 15) != Views.RED;
        } catch (Exception bad) { System.out.println(bad); good = false; }
        say(good);
        {
            RippleDrawable d = new RippleDrawable(android.content.res.ColorStateList.valueOf(Views.RED), new ColorDrawable(Views.BLUE), null);
            good = d.isStateful();
            d.setBounds(0, 0, 10, 10);
            Bitmap page = Draw.page(10, 10);
            d.draw(new Canvas(page));
            good &= page.getPixel(5, 5) == Views.BLUE;
            d.setState(new int[] {android.R.attr.state_enabled, android.R.attr.state_pressed});
            d.draw(new Canvas(page));
            good &= page.getPixel(5, 5) == Views.RED;
        }
        say(good);
        say(Marked.class.isAnnotationPresent(Mark.class) && !Heir.class.isAnnotationPresent(Mark.class) && !Words.class.isAnnotationPresent(Mark.class)
            && !Marked.class.isAnnotationPresent(Quiet.class) && Heir.class.isAnnotationPresent(Passed.class));
        try {
            good = Marked.class.getDeclaredMethod("one").isAnnotationPresent(Mark.class) && !Marked.class.getDeclaredMethod("two").isAnnotationPresent(Mark.class)
                && Marked.class.getDeclaredField("three").isAnnotationPresent(Mark.class) && !Marked.class.getDeclaredField("four").isAnnotationPresent(Mark.class);
        } catch (Exception bad) { System.out.println(bad); good = false; }
        say(good);
        try {
            good = ((Integer) Words.class.getDeclaredMethod("longWork", int.class).invoke(null, 600000)) == 600000;   // more steps than an engine may give a small task
        } catch (Exception bad) { System.out.println(bad); good = false; }
        say(good);
        {
            Canvas moved = new Canvas(Draw.page(40, 40));
            moved.save();
            moved.clipRect(5, 5, 30, 30);
            moved.save();
            Bitmap small = Draw.page(10, 10);
            moved.setBitmap(small);
            android.graphics.Rect at = moved.getClipBounds();
            good = at.equals(new android.graphics.Rect(5, 5, 10, 10));
            moved.restore();
            moved.restore();
            good &= moved.getClipBounds().equals(new android.graphics.Rect(0, 0, 10, 10));   // not the 40 by 40 of the first bitmap
            moved.drawColor(Views.RED);
            good &= small.getPixel(9, 9) == Views.RED;
        }
        say(good);
        say(new String(new byte[] {72, 105}, 0).equals("Hi") && new String(new byte[] {72, 105, 33}, 1, 1, 2).equals("\u0169\u0121"));
    }

    @java.lang.annotation.Retention(java.lang.annotation.RetentionPolicy.RUNTIME) @interface Mark {}
    @interface Quiet {}   // stays in the file only
    @java.lang.annotation.Inherited @java.lang.annotation.Retention(java.lang.annotation.RetentionPolicy.RUNTIME) @interface Passed {}
    @Mark @Quiet @Passed static class Marked {
        @Mark void one() {}
        @Quiet void two() {}
        @Mark int three;
        int four;
    }
    static class Heir extends Marked {}
    static int longWork(int rounds) {
        int out = 0;
        for (int i = 0; i < rounds; ++i) out += i >= 0 ? 1 : 0;
        return out;
    }

    static int frames;
    static long last;

    /** What a game in Java works out its places in space with, and the clocks. */
    void room() {
        float[] move = new float[18], turn = new float[16], both = new float[16], point = {1, 0, 0, 1}, moved = new float[4];
        Matrix.setIdentityM(move, 2);
        Matrix.translateM(move, 2, 5, 6, 7);
        Matrix.setRotateM(turn, 0, 90, 0, 0, 1);
        Matrix.multiplyMM(both, 0, move, 2, turn, 0);   // turned first, then moved
        Matrix.multiplyMV(moved, 0, both, 0, point, 0);
        say(near(moved, 5, 7, 7, 1));
        float[] back = new float[16];
        say(Matrix.invertM(back, 0, both, 0));
        Matrix.multiplyMM(back, 0, back, 0, both, 0);
        Matrix.multiplyMV(moved, 0, back, 0, moved, 0);   // over one of its own
        say(near(moved, 5, 7, 7, 1));
        boolean refused = false;
        try { Matrix.multiplyMM(both, 1, both, 0, both, 0); } catch (IllegalArgumentException e) { refused = true; }
        say(refused);
        long up = SystemClock.uptimeMillis(), real = SystemClock.elapsedRealtime(), used = SystemClock.currentThreadTimeMillis();
        say(real >= up && real - up < 2000 && used >= 0 && used <= real);
    }
    static boolean near(float[] is, float... wanted) {
        for (int i = 0; i < wanted.length; i++) if (Math.abs(is[i] - wanted[i]) > 1e-4f) return false;
        return true;
    }

    void frames() {
        asks = new Asks(this);
        asks.addView(new View(this));
        setContentView(asks);
        Choreographer.getInstance().postFrameCallback(new Choreographer.FrameCallback() {
            public void doFrame(long now) {
                if (frames == 0 || now > last) ++frames;
                last = now;
                if (frames < 5) { Choreographer.getInstance().postFrameCallback(this); return; }
                say(frames == 5);
                say(asks.wanted);   // while a parent measures, its children still want it
                Screens.check(0, count == 61);
            }
        });
    }
}
