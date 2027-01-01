package hvm.screens;

import android.app.Activity;
import android.content.Context;
import android.content.res.ColorStateList;
import android.graphics.*;
import android.graphics.drawable.*;
import android.opengl.GLES20;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.*;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

/** How views draw themselves: on a Canvas here, and over a game's own picture (the lab looks at the screen). Built with Screens.java. */
public class Views extends Activity implements GLSurfaceView.Renderer {
    static final int RED = 0xFFFF0000, GREEN = 0xFF00FF00, BLUE = 0xFF0000FF, WHITE = 0xFFFFFFFF;
    static int count;

    static void say(boolean good) { Screens.check(++count, good); }

    static class Own extends View {
        int times;

        Own(Context c) { super(c); }

        @Override protected void onDraw(Canvas canvas) {
            super.onDraw(canvas);
            ++times;
            canvas.drawRect(0, 0, 5, 5, Draw.paint(GREEN));
        }
    }

    static class Pile extends FrameLayout {
        int after;

        Pile(Context c) { super(c); }

        @Override protected void dispatchDraw(Canvas canvas) {
            super.dispatchDraw(canvas);
            canvas.drawRect(0, 0, 3, 3, Draw.paint(WHITE));
        }

        @Override protected boolean drawChild(Canvas canvas, View child, long time) {
            ++after;
            return super.drawChild(canvas, child, time);
        }
    }

    /** What the view shows when it is w by h large. */
    static Bitmap shot(View v, int w, int h) {
        v.measure(View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.EXACTLY));
        v.layout(0, 0, w, h);
        Bitmap b = Draw.page(w, h);
        v.draw(new Canvas(b));
        return b;
    }

    /** How many pixels there have just this colour. */
    static int count(Bitmap b, int color, int left, int top, int right, int bottom) {
        int n = 0;
        for (int y = top; y < bottom; ++y) for (int x = left; x < right; ++x) if (b.getPixel(x, y) == color) ++n;
        return n;
    }

    static View at(ViewGroup parent, View v, int left, int top, int w, int h) {
        FrameLayout.LayoutParams p = new FrameLayout.LayoutParams(w, h, Gravity.TOP | Gravity.LEFT);
        p.leftMargin = left;
        p.topMargin = top;
        parent.addView(v, p);
        return v;
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        trees();
        letters();
        images();
        fromLayout();
        FrameLayout all = new FrameLayout(this);
        GLSurfaceView game = new GLSurfaceView(this);
        game.setEGLContextClientVersion(2);
        game.setRenderer(this);
        all.addView(game);
        int w = getResources().getDisplayMetrics().widthPixels, h = getResources().getDisplayMetrics().heightPixels;
        View red = new View(this), pale = new View(this);
        red.setBackgroundColor(RED);
        pale.setBackgroundColor(0x800000FF);
        at(all, red, 0, 0, w / 2, h / 2);
        at(all, pale, w / 2, h / 2, w - w / 2, h - h / 2);
        final Restless restless = new Restless(this);
        at(all, restless, 0, 0, 2, 2);
        setContentView(all);
        all.postDelayed(new Runnable() {
            @Override public void run() {
                say(restless.times >= 1 && restless.times <= 6);   // a second later
                Screens.check(0, count == 35);
            }
        }, 1000);
    }

    /** Asks to be placed again each time it is placed, as some libraries do: Android doesn't go on with that in every frame. */
    static class Restless extends FrameLayout {
        int times;
        Restless(Context context) {
            super(context);
            addView(new View(context));
        }
        @Override protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
            super.onLayout(changed, left, top, right, bottom);
            ++times;
            getChildAt(0).requestLayout();
        }
    }

    @Override public void onSurfaceCreated(GL10 gl, EGLConfig config) {}
    @Override public void onSurfaceChanged(GL10 gl, int w, int h) {}
    @Override public void onDrawFrame(GL10 gl) {
        GLES20.glClearColor(0, 1, 0, 1);
        GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT);
    }

    void trees() {
        FrameLayout box = new FrameLayout(this);
        box.setBackgroundColor(BLUE);
        say(box.getBackground() instanceof ColorDrawable && shot(box, 20, 20).getPixel(19, 19) == BLUE);
        Own own = new Own(this);
        at(box, own, 10, 4, 8, 8);
        Bitmap b = shot(box, 20, 20);
        say(own.times == 1 && b.getPixel(10, 4) == GREEN && b.getPixel(14, 8) == GREEN && b.getPixel(15, 4) == BLUE && b.getPixel(9, 4) == BLUE);
        own.setVisibility(View.INVISIBLE);
        say(shot(box, 20, 20).getPixel(10, 4) == BLUE && own.times == 1);
        own.setVisibility(View.VISIBLE);
        own.setAlpha(0.5f);
        say(Draw.near(shot(box, 20, 20).getPixel(11, 5), 0xFF008080, 2));
        own.setAlpha(1);
        own.setTranslationX(-10);
        own.setTranslationY(2);
        b = shot(box, 20, 20);
        say(b.getPixel(0, 6) == GREEN && b.getPixel(10, 6) == BLUE && own.getX() == 0 && own.getY() == 6);
        own.setTranslationX(0);
        own.setTranslationY(0);
        own.setScaleX(2);
        own.setPivotX(0);
        b = shot(box, 20, 20);
        say(b.getPixel(19, 4) == GREEN && own.getScaleX() == 2 && own.getScaleY() == 1);
        own.setScaleX(1);
        box.scrollTo(4, 0);
        FrameLayout around = new FrameLayout(this);   // who holds it moves what is in it
        around.addView(box);
        b = shot(around, 20, 20);
        say(b.getPixel(6, 4) == GREEN && b.getPixel(11, 4) == BLUE && b.getPixel(19, 19) == BLUE);

        Pile pile = new Pile(this);   // what a game draws after its children
        View over = new View(this);
        over.setBackgroundColor(RED);
        at(pile, over, 0, 0, 10, 10);
        b = shot(pile, 20, 20);
        say(pile.after == 1 && b.getPixel(1, 1) == WHITE && b.getPixel(5, 5) == RED && b.getPixel(15, 15) == 0);
        pile.setForeground(new ColorDrawable(GREEN));
        say(shot(pile, 20, 20).getPixel(1, 1) == GREEN);

        StateListDrawable states = new StateListDrawable();   // another look while a finger is on it
        states.addState(new int[] {android.R.attr.state_pressed}, new ColorDrawable(RED));
        states.addState(new int[] {}, new ColorDrawable(BLUE));
        Button button = new Button(this);
        button.setBackgroundDrawable(states);
        say(shot(button, 30, 30).getPixel(2, 2) == BLUE);
        button.setPressed(true);
        say(shot(button, 30, 30).getPixel(2, 2) == RED);
        own.setDrawingCacheEnabled(true);
        Bitmap kept = own.getDrawingCache();
        say(kept != null && kept.getWidth() == 8 && kept.getPixel(0, 0) == GREEN);
    }

    void letters() {
        TextView t = new TextView(this);
        t.setText("MMMM");
        t.setTextColor(RED);
        t.setTextSize(20);
        say(t.getTextSize() == 20 * getResources().getDisplayMetrics().scaledDensity && t.getPaint() != null && t.getCurrentTextColor() == RED);
        t.measure(0, 0);
        float wide = t.getPaint().measureText("MMMM");
        say(t.getMeasuredWidth() == (int) Math.ceil(wide) && t.getMeasuredHeight() > 40 && t.getMeasuredHeight() < 60);
        Bitmap b = shot(t, 400, 200);
        int left = count(b, RED, 0, 0, 200, 60);
        say(left > 100 && count(b, RED, 200, 0, 400, 200) == 0 && count(b, RED, 0, 60, 400, 200) == 0);
        t.setGravity(Gravity.BOTTOM | Gravity.RIGHT);
        b = shot(t, 400, 200);
        say(count(b, RED, 200, 140, 400, 200) == left && count(b, RED, 0, 0, 200, 200) == 0);
        t.setGravity(Gravity.CENTER);
        b = shot(t, 400, 200);
        say(count(b, RED, 100, 60, 300, 140) == left);
        t.setGravity(Gravity.TOP | Gravity.LEFT);
        t.setText("MM MM MM");   // a narrow place: one word a line
        b = shot(t, (int) t.getPaint().measureText("MM M"), 300);
        say(count(b, RED, 0, 0, b.getWidth(), 50) > 50 && count(b, RED, 0, 50, b.getWidth(), 97) > 50 && count(b, RED, 0, 97, b.getWidth(), 150) > 50 && count(b, RED, 0, 150, b.getWidth(), 300) == 0);
        t.setSingleLine();
        say(count(shot(t, 90, 300), RED, 0, 50, 90, 300) == 0);
        t.setText("");
        t.setHint("MM");
        t.setHintTextColor(GREEN);
        say(count(shot(t, 200, 60), GREEN, 0, 0, 200, 60) > 50);
        t.setTextColor(new ColorStateList(new int[][] {{-android.R.attr.state_enabled}, {}}, new int[] {BLUE, WHITE}));
        t.setText("MM");
        say(count(shot(t, 200, 60), WHITE, 0, 0, 200, 60) > 50);
        t.setEnabled(false);
        say(count(shot(t, 200, 60), BLUE, 0, 0, 200, 60) > 50);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        say(t.getTypeface().isBold() && count(shot(t, 200, 60), BLUE, 0, 0, 200, 60) > 60);
    }

    void images() {
        Bitmap two = Draw.page(2, 1);
        two.setPixel(0, 0, RED);
        two.setPixel(1, 0, GREEN);
        ImageView v = new ImageView(this);
        v.setImageBitmap(two);
        two.setDensity(Bitmap.DENSITY_NONE);
        v.setScaleType(ImageView.ScaleType.CENTER);
        v.setImageDrawable(new BitmapDrawable(null, two));
        Bitmap b = shot(v, 20, 20);
        int all = 0;
        for (int y = 0; y < 20; ++y) for (int x = 0; x < 20; ++x) if (b.getPixel(x, y) != 0) ++all;
        say(all >= 2 && all <= 8 && b.getPixel(0, 0) == 0);
        v.setScaleType(ImageView.ScaleType.FIT_XY);
        b = shot(v, 20, 20);
        say(b.getPixel(0, 0) == RED && b.getPixel(19, 19) == GREEN);
        v.setScaleType(ImageView.ScaleType.FIT_CENTER);
        b = shot(v, 20, 20);
        say(b.getPixel(0, 2) == 0 && b.getPixel(0, 10) == RED && b.getPixel(19, 10) == GREEN && b.getPixel(0, 17) == 0);
        v.setScaleType(ImageView.ScaleType.FIT_START);
        b = shot(v, 20, 20);
        say(b.getPixel(0, 2) == RED && b.getPixel(0, 12) == 0);
        v.setScaleType(ImageView.ScaleType.CENTER_CROP);
        b = shot(v, 20, 20);
        say(Draw.near(b.getPixel(0, 0), RED, 16) && Draw.near(b.getPixel(0, 19), RED, 16) && Draw.near(b.getPixel(19, 0), GREEN, 16));
        Matrix m = new Matrix();
        m.setScale(5, 5);
        v.setScaleType(ImageView.ScaleType.MATRIX);
        v.setImageMatrix(m);
        b = shot(v, 20, 20);
        say(b.getPixel(0, 0) == RED && b.getPixel(0, 15) == 0 && v.getImageMatrix().equals(m));
        v.setScaleType(ImageView.ScaleType.FIT_XY);
        v.setPadding(5, 0, 0, 0);
        b = shot(v, 20, 20);
        say(b.getPixel(4, 0) == 0 && b.getPixel(5, 0) == RED);
    }

    void fromLayout() {
        FrameLayout all = (FrameLayout) getLayoutInflater().inflate(R.layout.drawn, null);
        float d = getResources().getDisplayMetrics().density;
        int w = (int) (120 * d), step = (int) (40 * d);
        Bitmap b = shot(all, w, 3 * step);
        say(b.getPixel(0, 0) == WHITE && b.getPixel(w - 1, 0) == BLUE && count(b, GREEN, 0, 0, w, step) > 100);   // the style's ground, size and colour
        say(count(b, WHITE, 0, step, w, 2 * step) > 50 && b.getPixel(0, step + 1) == BLUE);
        say(b.getPixel((int) (39 * d), (int) (99 * d)) == RED && b.getPixel((int) (39 * d), (int) (81 * d)) == RED && b.getPixel((int) (10 * d), (int) (90 * d)) == BLUE);
        all.findViewById(R.id.two).setPressed(true);
        say(count(shot(all, w, 3 * step), RED, 0, step, w, 2 * step) > 50);
    }

    /** A menu without OpenGL: nothing but views, on the theme's own ground. */
    public static class Menu extends Activity {
        @Override public void onCreate(Bundle state) {
            super.onCreate(state);
            FrameLayout all = new FrameLayout(this);
            int w = getResources().getDisplayMetrics().widthPixels, h = getResources().getDisplayMetrics().heightPixels;
            View red = new View(this);
            red.setBackgroundColor(RED);
            at(all, red, 0, 0, w / 2, h / 2);
            getWindow().setBackgroundDrawable(new ColorDrawable(BLUE));
            setContentView(all);
            Screens.check(1, true);
            Screens.check(0, true);
        }
    }
}
