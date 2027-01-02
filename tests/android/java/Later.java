package hvm.screens;

import android.Manifest;
import android.app.Activity;
import android.app.AlarmManager;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.pm.FeatureInfo;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.content.res.Configuration;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.PorterDuff;
import android.graphics.drawable.ColorDrawable;
import android.graphics.drawable.Drawable;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.LayerDrawable;
import android.hardware.Camera;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.net.ConnectivityManager;
import android.net.TrafficStats;
import android.opengl.ETC1;
import android.opengl.GLES30;
import android.opengl.GLSurfaceView;
import android.os.Bundle;
import android.os.Debug;
import android.os.Handler;
import android.os.Message;
import android.os.ParcelFileDescriptor;
import android.os.PowerManager;
import android.os.Vibrator;
import android.text.Html;
import android.text.Spanned;
import android.view.ContextThemeWrapper;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.WindowManager;
import android.widget.ArrayAdapter;
import android.widget.CheckBox;
import android.widget.CheckedTextView;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ListView;
import android.widget.PopupWindow;
import android.widget.TextView;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.nio.IntBuffer;
import javax.microedition.khronos.egl.EGLConfig;
import javax.microedition.khronos.opengles.GL10;

/** What games built for newer Androids ask of Android's own framework ("Boot into Android"), up to Android 8's. Built with Screens.java. */
public class Later extends Activity implements GLSurfaceView.Renderer {
    static int count;

    static synchronized void say(boolean good) { Screens.check(++count, good); }

    static int pixel(Drawable d, int x, int y) {
        Bitmap b = Bitmap.createBitmap(20, 20, Bitmap.Config.ARGB_8888);
        d.setBounds(0, 0, 20, 20);
        d.draw(new Canvas(b));
        return b.getPixel(x, y);
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        try {
            tints();
            drawings();
            services();
            layouts();
            others();
            phone();
        } catch (Throwable e) {
            android.util.Log.e("Later", "stopped", e);
            say(false);
        }
        requestPermissions(new String[] {Manifest.permission.VIBRATE, "hvm.not.MINE"}, 7);
        say(answered == 0);   // later, never before this returns
        opengl();
    }

    volatile int answered;

    @Override public void onRequestPermissionsResult(int code, String[] permissions, int[] answers) {
        ++answered;
        say(code == 7 && permissions.length == 2 && answers.length == 2 && answers[0] == checkSelfPermission(permissions[0]) && answers[1] == -1);
    }

    void tints() {
        CheckBox box = new CheckBox(this);
        box.setButtonDrawable(new ColorDrawable(Color.WHITE));
        box.setButtonTintList(ColorStateList.valueOf(Color.RED));
        say(box.getButtonTintList().getDefaultColor() == Color.RED && pixel(box.getButtonDrawable(), 9, 9) == Color.RED);
        box.setButtonDrawable(new ColorDrawable(Color.WHITE));   // the next one too
        say(pixel(box.getButtonDrawable(), 9, 9) == Color.RED);
        CheckedTextView line = new CheckedTextView(this);
        line.setCheckMarkDrawable(new ColorDrawable(Color.WHITE));
        line.setCheckMarkTintList(ColorStateList.valueOf(Color.BLUE));
        line.setCheckMarkTintMode(PorterDuff.Mode.SRC_IN);
        say(line.getCheckMarkTintMode() == PorterDuff.Mode.SRC_IN && pixel(line.getCheckMarkDrawable(), 9, 9) == Color.BLUE);
        TextView text = new TextView(this);
        Drawable left = new ColorDrawable(Color.WHITE);
        text.setCompoundDrawables(left, null, null, null);
        text.setCompoundDrawableTintList(ColorStateList.valueOf(Color.GREEN));
        say(pixel(text.getCompoundDrawables()[0], 9, 9) == Color.GREEN);
        text.setTextAppearance(android.R.style.TextAppearance_Large);
        float large = text.getTextSize();
        text.setTextAppearance(android.R.style.TextAppearance_Small);
        say(large > text.getTextSize());
    }

    void drawings() {
        Bitmap b = Bitmap.createBitmap(20, 20, Bitmap.Config.ARGB_8888);
        Canvas c = new Canvas(b);
        Paint red = new Paint();
        red.setColor(Color.RED);
        c.drawOval(0, 0, 20, 20, red);
        say(b.getPixel(10, 10) == Color.RED && b.getPixel(0, 0) == 0);
        b.eraseColor(0);
        c.drawArc(0, 0, 20, 20, 0, 90, true, red);   // the quarter at the bottom right
        say(b.getPixel(14, 14) == Color.RED && b.getPixel(5, 5) == 0);
        b.eraseColor(0);
        c.drawRoundRect(0, 0, 20, 20, 8, 8, red);
        say(b.getPixel(10, 1) == Color.RED && b.getPixel(0, 0) == 0);
        b.eraseColor(0);
        c.saveLayerAlpha(0, 0, 20, 20, 128);
        c.drawColor(Color.RED);
        c.restore();
        say(Math.abs(Color.alpha(b.getPixel(3, 3)) - 128) <= 1);
        GradientDrawable fade = new GradientDrawable(GradientDrawable.Orientation.TOP_BOTTOM, new int[] {Color.RED, Color.RED});
        fade.setOrientation(GradientDrawable.Orientation.LEFT_RIGHT);
        fade.setColors(new int[] {Color.BLACK, Color.WHITE});
        say(fade.getOrientation() == GradientDrawable.Orientation.LEFT_RIGHT && Color.red(pixel(fade, 1, 10)) < 40 && Color.red(pixel(fade, 18, 2)) > 215);
        LayerDrawable two = new LayerDrawable(new Drawable[] {new ColorDrawable(Color.RED), new ColorDrawable(Color.BLUE)});
        two.setLayerInsetLeft(1, 5);
        two.setLayerInsetBottom(1, 4);
        say(pixel(two, 4, 10) == Color.RED && pixel(two, 5, 10) == Color.BLUE && pixel(two, 10, 16) == Color.RED && two.getLayerInsetLeft(1) == 5);
    }

    void services() {
        say(getSystemService(WindowManager.class) == getSystemService(Context.WINDOW_SERVICE) && getSystemService(AlarmManager.class) != null && getSystemService(Later.class) == null);
        say(getSystemServiceName(Vibrator.class).equals(VIBRATOR_SERVICE) && new File(getDataDir(), "files").equals(getFilesDir()));
        Configuration sideways = new Configuration();
        sideways.fontScale = 2;
        ContextThemeWrapper other = new ContextThemeWrapper(this, android.R.style.Theme);
        other.applyOverrideConfiguration(sideways);
        say(other.getResources().getConfiguration().fontScale == 2 && getResources().getConfiguration().fontScale != 2);
    }

    void layouts() throws Exception {
        LinearLayout.LayoutParams from = new LinearLayout.LayoutParams(3, 4, 5);
        from.gravity = Gravity.END;
        from.leftMargin = 6;
        LinearLayout.LayoutParams to = new LinearLayout.LayoutParams(from);
        say(to.width == 3 && to.height == 4 && to.weight == 5 && to.gravity == Gravity.END && to.leftMargin == 6);
        FrameLayout.LayoutParams corner = new FrameLayout.LayoutParams(new FrameLayout.LayoutParams(1, 2, Gravity.BOTTOM));
        say(corner.height == 2 && corner.gravity == Gravity.BOTTOM);
        ViewGroup group = new FrameLayout(this, null, 0, 0);
        say(!group.onStartNestedScroll(group, group, View.SCROLL_AXIS_VERTICAL) && group.getNestedScrollAxes() == 0);
        String[] names = new String[50];
        java.util.Arrays.fill(names, "one of many");
        ListView list = new ListView(this);
        list.setAdapter(new ArrayAdapter<String>(this, android.R.layout.simple_list_item_1, names));
        list.measure(View.MeasureSpec.makeMeasureSpec(300, View.MeasureSpec.EXACTLY), View.MeasureSpec.makeMeasureSpec(400, View.MeasureSpec.EXACTLY));
        list.layout(0, 0, 300, 400);
        boolean top = !list.canScrollList(-1) && list.canScrollList(1);
        list.scrollListBy(30);
        say(top && list.canScrollList(-1) && list.getChildAt(0).getTop() == -30);
        PopupWindow over = new PopupWindow(new View(this), 10, 10);
        over.setOverlapAnchor(true);
        say(over.getOverlapAnchor());
    }

    /** What the phone has, and what it says to those who ask for more. */
    void phone() throws Exception {
        say(((PowerManager) getSystemService(POWER_SERVICE)).isInteractive());
        PowerManager.WakeLock awake = ((PowerManager) getSystemService(POWER_SERVICE)).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "hvm");
        awake.acquire();
        boolean held = awake.isHeld();
        awake.release();
        say(held && !awake.isHeld());
        final int[] told = {0};
        ClipboardManager clips = (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
        clips.addPrimaryClipChangedListener(new ClipboardManager.OnPrimaryClipChangedListener() { public void onPrimaryClipChanged() { ++told[0]; } });
        clips.setPrimaryClip(ClipData.newPlainText("seed", "a castle on a lake"));
        say(clips.hasPrimaryClip() && clips.getPrimaryClip().getItemAt(0).getText().equals("a castle on a lake") && clips.hasText());
        ConnectivityManager net = (ConnectivityManager) getSystemService(CONNECTIVITY_SERVICE);   // the internet is off here
        say(net.getActiveNetworkInfo() == null && !net.getNetworkInfo(ConnectivityManager.TYPE_WIFI).isConnected() && net.getAllNetworkInfo().length == 1);
        FeatureInfo[] has = getPackageManager().getSystemAvailableFeatures();
        boolean touch = false;
        for (FeatureInfo one : has) touch |= PackageManager.FEATURE_TOUCHSCREEN.equals(one.name);
        say(touch && !getPackageManager().hasSystemFeature(PackageManager.FEATURE_CAMERA));
        boolean refused = false;
        try { Camera.open(0); } catch (RuntimeException e) { refused = true; }
        say(Camera.getNumberOfCameras() == 0 && refused && AudioRecord.getMinBufferSize(44100, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT) < 0);
        say(!Debug.isDebuggerConnected() && Debug.threadCpuTimeNanos() > 0 && Debug.getNativeHeapSize() >= Debug.getNativeHeapAllocatedSize() && Debug.getNativeHeapAllocatedSize() > 0 && TrafficStats.getTotalRxBytes() == TrafficStats.UNSUPPORTED);

        File file = new File(getFilesDir(), "numbered");
        FileOutputStream out = new FileOutputStream(file);
        out.write("by its number".getBytes("UTF-8"));
        out.close();
        ParcelFileDescriptor first = ParcelFileDescriptor.open(file, ParcelFileDescriptor.MODE_READ_ONLY), copy = first.dup();
        first.close();
        int number = copy.getFd();
        say(number > 2 && copy.getStatSize() == 13 && copy.detachFd() == number);
        FileInputStream in = new ParcelFileDescriptor.AutoCloseInputStream(ParcelFileDescriptor.adoptFd(number));
        byte[] text = new byte[20];
        say(in.read(text) == 13 && new String(text, 0, 13, "UTF-8").equals("by its number"));
        in.close();

        ByteBuffer header = ByteBuffer.allocateDirect(16).order(ByteOrder.nativeOrder()), block = ByteBuffer.allocateDirect(8), seen = ByteBuffer.allocateDirect(48).order(ByteOrder.nativeOrder());
        ETC1.formatHeader(header, 5, 6);
        say(ETC1.isValid(header) && ETC1.getWidth(header) == 5 && ETC1.getHeight(header) == 6 && ETC1.getEncodedDataSize(5, 6) == 32);
        block.put(new byte[] {(byte) 0xFF, 0, 0, 0, 0, 0, 0, 0}).position(0);   // both halves red, the weakest steps
        ETC1.decodeBlock(block, seen);
        say((seen.get(0) & 0xff) > 240 && (seen.get(1) & 0xff) < 10 && (seen.get(45) & 0xff) > 240);
    }

    void others() throws Exception {
        Spanned text = Html.fromHtml("<b>big</b> &amp; small", Html.FROM_HTML_MODE_LEGACY);
        say(text.toString().equals("big & small") && Html.toHtml(text, Html.TO_HTML_PARAGRAPH_LINES_CONSECUTIVE).contains("<b>big</b>") && Html.escapeHtml("a<b").equals("a&lt;b"));
        Message message = Message.obtain(new Handler());
        message.setAsynchronous(true);
        say(message.isAsynchronous());
        Class<?> effect = Class.forName("android.os.VibrationEffect");   // after Android 7
        Object made = effect.getMethod("createWaveform", long[].class, int[].class, int.class).invoke(null, new long[] {5, 6}, new int[] {0, 255}, -1);
        Vibrator.class.getMethod("vibrate", effect).invoke(getSystemService(Vibrator.class), made);
        boolean refused = false;
        try {
            effect.getMethod("createOneShot", long.class, int.class).invoke(null, 0L, -1);
        } catch (java.lang.reflect.InvocationTargetException e) { refused = e.getCause() instanceof IllegalArgumentException; }
        say(refused);
    }

    /** A game without a second try: GLSurfaceView ends it when OpenGL ES 3 is refused. */
    void opengl() {
        GLSurfaceView game = new GLSurfaceView(this);
        game.setEGLContextClientVersion(3);
        game.setRenderer(this);
        game.setRenderMode(GLSurfaceView.RENDERMODE_WHEN_DIRTY);
        setContentView(game);
    }

    @Override public void onSurfaceCreated(GL10 gl, EGLConfig config) {}
    @Override public void onSurfaceChanged(GL10 gl, int w, int h) {}
    boolean drawn;
    @Override public void onDrawFrame(GL10 gl) {
        if (drawn) return;
        drawn = true;
        try {
            calls();
        } catch (Throwable e) {
            android.util.Log.e("Later", "stopped", e);
            say(false);
        }
        Screens.check(0, count == 43 && answered == 1);
    }

    static int shader(int kind, String text) {
        int shader = GLES30.glCreateShader(kind);
        GLES30.glShaderSource(shader, "#version 300 es\nprecision highp float;\n" + text);
        GLES30.glCompileShader(shader);
        return shader;
    }

    /** android.opengl.GLES30: numbers, arrays, buffers, texts, lists of texts, longs, and memory of the graphics chip. */
    void calls() {
        int[] one = new int[1], two = new int[2];
        GLES30.glGetIntegerv(GLES30.GL_MAJOR_VERSION, one, 0);   // as GLES20 has it
        say(one[0] == 3 && GLES30.glGetString(GLES30.GL_VERSION).startsWith("OpenGL ES 3"));
        int program = GLES30.glCreateProgram();
        GLES30.glAttachShader(program, shader(GLES30.GL_VERTEX_SHADER, "layout(location=0) in vec2 at; out vec2 went; void main() { went = at * 2.0; gl_Position = vec4(at, 0, 1); }"));
        GLES30.glAttachShader(program, shader(GLES30.GL_FRAGMENT_SHADER, "layout(std140) uniform Paint { vec4 first; vec4 second; }; out vec4 color; void main() { color = first + second; }"));
        GLES30.glTransformFeedbackVaryings(program, new String[] {"went"}, GLES30.GL_INTERLEAVED_ATTRIBS);
        GLES30.glLinkProgram(program);
        GLES30.glGetProgramiv(program, GLES30.GL_LINK_STATUS, one, 0);
        say(one[0] == 1 && GLES30.glGetTransformFeedbackVarying(program, 0, two, 0, two, 1).equals("went") && two[0] == 1 && two[1] == GLES30.GL_FLOAT_VEC2);
        int block = GLES30.glGetUniformBlockIndex(program, "Paint");
        GLES30.glGetUniformIndices(program, new String[] {"second", "first"}, two, 0);
        int[] offsets = new int[2];
        GLES30.glGetActiveUniformsiv(program, 2, two, 0, GLES30.GL_UNIFORM_OFFSET, offsets, 0);
        say(block == 0 && GLES30.glGetActiveUniformBlockName(program, block).equals("Paint") && offsets[0] == 16 && offsets[1] == 0);

        IntBuffer made = ByteBuffer.allocateDirect(8).order(ByteOrder.nativeOrder()).asIntBuffer();
        GLES30.glGenBuffers(2, made);
        GLES30.glBindBuffer(GLES30.GL_UNIFORM_BUFFER, made.get(0));
        GLES30.glBufferData(GLES30.GL_UNIFORM_BUFFER, 32, null, GLES30.GL_DYNAMIC_DRAW);
        ByteBuffer paint = (ByteBuffer) GLES30.glMapBufferRange(GLES30.GL_UNIFORM_BUFFER, 0, 32, GLES30.GL_MAP_WRITE_BIT);
        say(paint.capacity() == 32 && ((ByteBuffer) GLES30.glGetBufferPointerv(GLES30.GL_UNIFORM_BUFFER, GLES30.GL_BUFFER_MAP_POINTER)).capacity() == 32);
        paint.order(ByteOrder.nativeOrder()).asFloatBuffer().put(new float[] {1, 0, 0, 1, 0, 0, 1, 0});
        long[] size = new long[1];
        GLES30.glGetBufferParameteri64v(GLES30.GL_UNIFORM_BUFFER, GLES30.GL_BUFFER_SIZE, size, 0);
        say(GLES30.glUnmapBuffer(GLES30.GL_UNIFORM_BUFFER) && size[0] == 32);
        GLES30.glBindBufferBase(GLES30.GL_UNIFORM_BUFFER, 3, made.get(0));
        GLES30.glUniformBlockBinding(program, block, 3);

        GLES30.glGenVertexArrays(1, one, 0);
        GLES30.glBindVertexArray(one[0]);
        GLES30.glBindBuffer(GLES30.GL_ARRAY_BUFFER, made.get(1));
        FloatBuffer corners = ByteBuffer.allocateDirect(24).order(ByteOrder.nativeOrder()).asFloatBuffer();
        corners.put(new float[] {-1, -1, 3, -1, -1, 3}).position(0);
        GLES30.glBufferData(GLES30.GL_ARRAY_BUFFER, 24, corners, GLES30.GL_STATIC_DRAW);
        GLES30.glEnableVertexAttribArray(0);
        GLES30.glVertexAttribPointer(0, 2, GLES30.GL_FLOAT, false, 0, 0);
        GLES30.glDrawBuffers(1, new int[] {GLES30.GL_BACK}, 0);   // the screen's own name
        GLES30.glReadBuffer(GLES30.GL_BACK);
        GLES30.glViewport(0, 0, 16, 16);
        GLES30.glUseProgram(program);
        GLES30.glDrawArraysInstanced(GLES30.GL_TRIANGLES, 0, 3, 1);
        long fence = GLES30.glFenceSync(GLES30.GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
        int waited = GLES30.glClientWaitSync(fence, GLES30.GL_SYNC_FLUSH_COMMANDS_BIT, 2000000000L);
        say(GLES30.glIsSync(fence) && (waited == GLES30.GL_ALREADY_SIGNALED || waited == GLES30.GL_CONDITION_SATISFIED));
        GLES30.glDeleteSync(fence);
        ByteBuffer pixel = ByteBuffer.allocateDirect(4);
        GLES30.glReadPixels(8, 8, 1, 1, GLES30.GL_RGBA, GLES30.GL_UNSIGNED_BYTE, pixel);
        say(pixel.get(0) == -1 && pixel.get(1) == 0 && pixel.get(2) == -1);
        GLES30.glInvalidateFramebuffer(GLES30.GL_FRAMEBUFFER, 1, new int[] {GLES30.GL_COLOR}, 0);
        say(GLES30.glGetError() == 0);
    }
}
