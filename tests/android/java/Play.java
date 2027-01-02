package hvm.screens;

import android.app.Activity;
import android.content.Context;
import android.graphics.Rect;
import android.os.Bundle;
import android.os.Handler;
import android.view.GestureDetector;
import android.view.Gravity;
import android.view.MotionEvent;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.VelocityTracker;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewTreeObserver;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.CompoundButton;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import javax.microedition.khronos.egl.EGL10;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.egl.EGLContext;
import javax.microedition.khronos.egl.EGLDisplay;
import javax.microedition.khronos.egl.EGLSurface;

/** Where a game's views are, when its surfaces come, which view a finger reaches. Built with Screens.java. */
public class Play extends Activity implements SurfaceHolder.Callback {
    static int count;
    static final StringBuilder told = new StringBuilder();
    final Handler handler = new Handler();
    int pressed, width, height;
    SurfaceView surface;

    static void say(boolean good) { Screens.check(++count, good); }

    /** Half as wide as it may be and as high as wide. */
    static class Square extends View {
        int sizes;

        Square(Context c) { super(c); }

        @Override protected void onMeasure(int w, int h) { setMeasuredDimension(MeasureSpec.getSize(w) / 2, MeasureSpec.getSize(w) / 2); }

        @Override protected void onSizeChanged(int w, int h, int oldW, int oldH) { sizes = sizes * 1000 + w; }
    }

    /** Its children side by side, 10 apart: a layout of the game's own. */
    static class Row extends ViewGroup {
        Row(Context c) { super(c); }

        @Override protected void onMeasure(int w, int h) {
            measureChildren(w, h);
            setMeasuredDimension(resolveSize(300, w), resolveSize(40, h));
        }

        @Override protected void onLayout(boolean changed, int l, int t, int r, int b) {
            for (int i = 0, x = 0; i < getChildCount(); ++i) {
                View v = getChildAt(i);
                v.layout(x, 0, x + v.getMeasuredWidth(), v.getMeasuredHeight());
                x += v.getMeasuredWidth() + 10;
            }
        }
    }

    /** Writes down what it is touched with. */
    static class Pad extends View {
        final String name;

        Pad(Context c, String n) {
            super(c);
            name = n;
        }

        @Override public boolean onTouchEvent(MotionEvent e) {
            told.append(name).append(e.getActionMasked()).append(e.getPointerCount()).append(' ');
            return true;
        }
    }

    static boolean at(View v, int l, int t, int w, int h) {
        return v.getLeft() == l && v.getTop() == t && v.getWidth() == w && v.getHeight() == h && v.getRight() == l + w && v.getBottom() == t + h;
    }

    void send(View to, int action, float x, float y, long time) {
        MotionEvent e = MotionEvent.obtain(1000, 1000 + time, action, x, y, 0);
        to.dispatchTouchEvent(e);
        e.recycle();
    }

    void places() {
        say(at(findViewById(R.id.a), width - 10 - 5 - 100, 10, 100, 50) && at(findViewById(R.id.b), width - 10 - 5 - 100 - 40, 10 + 50 + 7, 40, 30));
        say(at(findViewById(R.id.c), width / 2 - 10, height / 2 - 10, 20, 20) && at(findViewById(R.id.d), 10, height - 10 - 12, width - 10 - 5 - 100 - 40 - 10, 12));
        View press = findViewById(R.id.press);
        View root = (View) press.getParent();
        send(root, MotionEvent.ACTION_DOWN, 20, 20, 0);
        say(pressed == 0 && press.isPressed());
        send(root, MotionEvent.ACTION_UP, 21, 20, 50);
        say(pressed == 1 && !press.isPressed());                           // its android:onClick
        send(root, MotionEvent.ACTION_DOWN, 20, 20, 0);
        send(root, MotionEvent.ACTION_MOVE, 300, 300, 20);
        send(root, MotionEvent.ACTION_UP, 300, 300, 40);
        send(root, MotionEvent.ACTION_DOWN, 300, 100, 0);
        say(pressed == 1);
        int[] where = new int[2];
        press.getLocationOnScreen(where);
        Rect r = new Rect();
        press.getHitRect(r);
        say(where[0] == 10 && where[1] == 10 && r.right == 70 && r.top == 10);
    }

    public void pressed(View v) { pressed += v.getId() == R.id.press ? 1 : 100; }

    Square square;
    LinearLayout column;
    View first, second, last, low;
    Row row;
    CheckBox box;
    ScrollView scroll;

    void lines() {
        column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        column.addView(first = new View(this), new LinearLayout.LayoutParams(60, 100));
        LinearLayout.LayoutParams rest = new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1);
        rest.setMargins(4, 6, 8, 2);
        column.addView(second = new View(this), rest);
        LinearLayout.LayoutParams thrice = new LinearLayout.LayoutParams(30, 0, 3);
        thrice.gravity = Gravity.RIGHT;
        column.addView(last = new View(this), thrice);
        FrameLayout frame = new FrameLayout(this);
        frame.addView(column);
        frame.addView(square = new Square(this), new FrameLayout.LayoutParams(200, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        frame.addView(row = new Row(this), new FrameLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.BOTTOM | Gravity.RIGHT));
        row.addView(new View(this), new ViewGroup.LayoutParams(50, 20));
        row.addView(box = new CheckBox(this), new ViewGroup.LayoutParams(70, 20));
        scroll = new ScrollView(this);
        scroll.addView(low = new View(this), new FrameLayout.LayoutParams(50, 5000));
        low.setMinimumHeight(5000);                                         // a ScrollView asks how high it likes to be
        frame.addView(scroll, new FrameLayout.LayoutParams(80, 300, Gravity.RIGHT));
        setContentView(frame);
        say(first.getWidth() == 0);                                         // not before Android has laid them out
        after(new Runnable() {
            public void run() {
                int part = (height - 100 - 8) / 4;
                say(at(first, 0, 0, 60, 100) && at(second, 4, 106, width - 12, part));
                say(at(last, width - 30, 106 + part + 2, 30, height - 108 - part));
                say(at(square, (width - 100) / 2, (height - 100) / 2, 100, 100) && square.sizes == 100);
                say(at(row, width - 300, height - 40, 300, 40) && at(box, 60, 0, 70, 20));
                say(at(scroll, width - 80, 0, 80, 300) && low.getHeight() == 5000);
                final boolean[] heard = new boolean[1];
                box.setOnCheckedChangeListener(new CompoundButton.OnCheckedChangeListener() {
                    public void onCheckedChanged(CompoundButton b, boolean on) { heard[0] = on; }
                });
                send(row, MotionEvent.ACTION_DOWN, 70, 5, 0);
                send(row, MotionEvent.ACTION_UP, 70, 5, 10);
                say(box.isChecked() && heard[0]);
                first.setVisibility(View.GONE);
                after(new Runnable() {
                    public void run() {
                        say(second.getTop() == 6);                          // it moved up
                        gestures();
                        surfaces();
                    }
                });
            }
        });
    }

    void after(final Runnable next) {                                       // the next layout
        final View decor = getWindow().getDecorView();   // its observer is another one once it is in a window
        decor.getViewTreeObserver().addOnGlobalLayoutListener(new ViewTreeObserver.OnGlobalLayoutListener() {
            public void onGlobalLayout() {
                decor.getViewTreeObserver().removeGlobalOnLayoutListener(this);
                next.run();
            }
        });
    }

    void gestures() {
        final int[] seen = new int[3];
        GestureDetector found = new GestureDetector(this, new GestureDetector.SimpleOnGestureListener() {
            @Override public boolean onSingleTapUp(MotionEvent e) { return ++seen[0] > 0; }

            @Override public boolean onFling(MotionEvent a, MotionEvent b, float vx, float vy) {
                seen[1] = Math.round(vx);
                return true;
            }
        });
        VelocityTracker speed = VelocityTracker.obtain();
        for (int i = 0; i <= 6; ++i) {
            MotionEvent e = MotionEvent.obtain(2000, 2000 + i * 10, i == 0 ? MotionEvent.ACTION_DOWN : i == 6 ? MotionEvent.ACTION_UP : MotionEvent.ACTION_MOVE, 100 + i * 20, 50, 0);
            speed.addMovement(e);
            found.onTouchEvent(e);
        }
        speed.computeCurrentVelocity(1000);
        say(Math.round(speed.getXVelocity()) == 2000 && speed.getYVelocity() == 0 && seen[1] == 2000 && seen[0] == 0);
        found.onTouchEvent(MotionEvent.obtain(9000, 9000, MotionEvent.ACTION_DOWN, 10, 10, 0));
        found.onTouchEvent(MotionEvent.obtain(9000, 9040, MotionEvent.ACTION_UP, 10, 10, 0));
        say(seen[0] == 1);
    }

    final StringBuilder life = new StringBuilder();

    void surfaces() {
        surface = new SurfaceView(this);
        surface.getHolder().addCallback(this);
        LinearLayout pads = new LinearLayout(this);
        pads.addView(new Pad(this, "a"), new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1));
        pads.addView(new Pad(this, "b"), new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.MATCH_PARENT, 1));
        FrameLayout frame = new FrameLayout(this);
        frame.addView(surface);
        frame.addView(pads);
        setContentView(frame);
        say(life.length() == 0 && !surface.getHolder().getSurface().isValid());
    }

    public void surfaceCreated(SurfaceHolder h) { life.append(h == surface.getHolder() && h.getSurface().isValid() ? "created " : "wrong "); }

    public void surfaceDestroyed(SurfaceHolder h) { life.append("destroyed "); }

    public void surfaceChanged(SurfaceHolder h, int format, int w, int hh) {
        life.append(w == width && hh == height ? "changed " : w == 320 && hh == 200 ? "fixed " : w + "x" + hh + " ");
        if (life.toString().equals("created changed ")) {
            surface.getHolder().setFixedSize(320, 200);
        } else if (life.toString().equals("created changed fixed ")) {
            say(h.getSurfaceFrame().right == 320);
            EGL10 egl = (EGL10) EGLContext.getEGL();                       // OpenGL draws that large too
            EGLDisplay display = egl.eglGetDisplay(EGL10.EGL_DEFAULT_DISPLAY);
            EGLConfig[] some = new EGLConfig[1];
            int[] value = new int[1];
            egl.eglInitialize(display, new int[2]);
            egl.eglChooseConfig(display, new int[] {EGL10.EGL_RED_SIZE, 8, EGL10.EGL_NONE}, some, 1, value);
            EGLSurface small = egl.eglCreateWindowSurface(display, some[0], h, null);
            boolean wide = egl.eglQuerySurface(display, small, EGL10.EGL_WIDTH, value) && value[0] == 320;
            say(wide && egl.eglQuerySurface(display, small, EGL10.EGL_HEIGHT, value) && value[0] == 200);
            egl.eglDestroySurface(display, small);
            surface.setVisibility(View.INVISIBLE);
            handler.postDelayed(new Runnable() {
                public void run() {
                    say(life.toString().equals("created changed fixed destroyed "));
                    surface.getHolder().setSizeFromLayout();
                    surface.setVisibility(View.VISIBLE);
                }
            }, 100);
        } else {
            say(life.toString().equals("created changed fixed destroyed created changed "));
            new Thread() {
                @Override public void run() { draw(); }
            }.start();
        }
    }

    /** A game's own drawing thread. */
    void draw() {
        EGL10 egl = (EGL10) EGLContext.getEGL();
        EGLDisplay display = egl.eglGetDisplay(EGL10.EGL_DEFAULT_DISPLAY);
        int[] version = new int[2], number = new int[1], value = new int[1];
        say(display != EGL10.EGL_NO_DISPLAY && egl.eglInitialize(display, version) && version[0] == 1);
        EGLConfig[] all = new EGLConfig[8];
        int[] want = {EGL10.EGL_RED_SIZE, 8, EGL10.EGL_DEPTH_SIZE, 16, EGL10.EGL_NONE};
        say(egl.eglChooseConfig(display, want, all, 8, number) && number[0] > 0 && all[0] != null
                && egl.eglGetConfigAttrib(display, all[0], EGL10.EGL_RED_SIZE, value) && value[0] >= 8);
        EGLContext context = egl.eglCreateContext(display, all[0], EGL10.EGL_NO_CONTEXT, new int[] {0x3098, 2, EGL10.EGL_NONE});
        EGLSurface window = egl.eglCreateWindowSurface(display, all[0], surface.getHolder(), null);
        say(context != EGL10.EGL_NO_CONTEXT && window != EGL10.EGL_NO_SURFACE && egl.eglMakeCurrent(display, window, window, context)
                && egl.eglGetCurrentContext().equals(context));
        say(egl.eglQuerySurface(display, window, EGL10.EGL_WIDTH, value) && value[0] == width);
        android.opengl.GLES20.glClearColor(0, 1, 0, 1);
        android.opengl.GLES20.glClear(android.opengl.GLES20.GL_COLOR_BUFFER_BIT);
        ByteBuffer pixel = ByteBuffer.allocateDirect(4).order(ByteOrder.nativeOrder());
        android.opengl.GLES20.glReadPixels(5, 5, 1, 1, 0x1908, 0x1401, pixel);
        say(pixel.get(0) == 0 && pixel.get(1) == -1 && egl.eglSwapBuffers(display, window) && egl.eglGetError() == EGL10.EGL_SUCCESS);
        egl.eglMakeCurrent(display, EGL10.EGL_NO_SURFACE, EGL10.EGL_NO_SURFACE, EGL10.EGL_NO_CONTEXT);
        say(egl.eglDestroySurface(display, window) && egl.eglDestroyContext(display, context));
        // OpenGL ES 3 says so, and a package without PVRTC pictures is offered ETC1 and not PVRTC.
        context = egl.eglCreateContext(display, all[0], EGL10.EGL_NO_CONTEXT, new int[] {0x3098, 3, EGL10.EGL_NONE});
        window = egl.eglCreateWindowSurface(display, all[0], surface.getHolder(), null);
        egl.eglMakeCurrent(display, window, window, context);
        String offers = " " + android.opengl.GLES20.glGetString(0x1F03) + " ";
        android.opengl.GLES20.glGetIntegerv(0x821D, value, 0);
        say(android.opengl.GLES20.glGetString(0x1F02).startsWith("OpenGL ES 3.0") && value[0] == offers.trim().split(" ").length);
        say(offers.contains(" GL_OES_compressed_ETC1_RGB8_texture ") && !offers.contains("pvrtc"));
        egl.eglMakeCurrent(display, EGL10.EGL_NO_SURFACE, EGL10.EGL_NO_SURFACE, EGL10.EGL_NO_CONTEXT);
        egl.eglDestroySurface(display, window);
        egl.eglDestroyContext(display, context);
        handler.post(new Runnable() {
            public void run() { fingers(0); }
        });
    }

    /** What the player's fingers did: one on the left half, one on the right half, the first moves, both leave. */
    void fingers(final int tries) {
        if (!told.toString().contains("a1") && tries < 100) {
            handler.postDelayed(new Runnable() {
                public void run() { fingers(tries + 1); }
            }, 50);
            return;
        }
        android.util.Log.i("Play", told.toString());
        say(told.toString().startsWith("a01 ") && told.toString().contains("b01 ") && told.toString().contains("b11 ") && told.toString().endsWith("a11 "));
        Screens.check(0, count == 30);
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        width = getResources().getDisplayMetrics().widthPixels;
        height = getResources().getDisplayMetrics().heightPixels;
        setContentView(R.layout.places);
        after(new Runnable() {
            public void run() {
                places();
                lines();
            }
        });
    }
}
