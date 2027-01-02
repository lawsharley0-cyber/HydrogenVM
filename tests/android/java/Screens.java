package hvm.screens;

import android.app.Activity;
import android.content.Context;
import android.content.res.Configuration;
import android.content.res.Resources;
import android.content.res.TypedArray;
import android.content.res.XmlResourceParser;
import android.graphics.drawable.BitmapDrawable;
import android.os.Bundle;
import android.util.AttributeSet;
import android.util.TypedValue;
import android.view.ContextThemeWrapper;
import android.view.LayoutInflater;
import android.view.View;
import android.view.ViewGroup;
import android.view.ViewStub;
import android.widget.CheckBox;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;
import org.xmlpull.v1.XmlPullParser;

/** A game's own resources (screens/res) and the screens made from them. Rebuild with tools/android_boot.py --screens. */
public class Screens extends Activity {
    static native void check(int number, boolean good);
    static int count;

    static void say(boolean good) { check(++count, good); }

    public static class Dial extends View {
        final String title;
        final int speed, paint;
        boolean finished;

        public Dial(Context context, AttributeSet set) {
            super(context, set);
            TypedArray a = context.obtainStyledAttributes(set, R.styleable.Dial, R.attr.look, 0);
            title = a.getString(R.styleable.Dial_title);
            speed = a.getInt(R.styleable.Dial_speed, -1);
            paint = a.getColor(R.styleable.Dial_paint, 0);
            a.recycle();
        }

        @Override protected void onFinishInflate() {
            super.onFinishInflate();
            finished = true;
        }
    }

    void values() throws Exception {
        Resources r = getResources();
        float density = r.getDisplayMetrics().density;
        say(r.getString(R.string.name).equals("Screens") && getString(R.string.again).equals("Screens"));
        say(getString(R.string.points, "Ada", 12).equals("Ada has 12 points"));
        boolean wide = r.getDisplayMetrics().widthPixels > r.getDisplayMetrics().heightPixels;
        say(getString(R.string.side).equals(wide ? "lying" : "upright"));
        say(getString(R.string.tongue).equals("other") && getString(R.string.age).equals("new") && getString(R.string.newer).equals("no"));
        say(r.getInteger(R.integer.seven) == 7 && r.getBoolean(R.bool.yes) && r.getColor(R.color.sky) == 0x8040a0ff);
        say(r.getDimension(R.dimen.ten) == 10 * density && r.getDimensionPixelSize(R.dimen.ten) == (int) (10 * density + 0.5f));
        say(r.getDimensionPixelSize(R.dimen.small) == 1 && r.getDimensionPixelOffset(R.dimen.small) == 0 && r.getDimension(R.dimen.three) == 3);
        say(r.getFraction(R.fraction.half, 30, 1) == 15);
        String[] days = r.getStringArray(R.array.days);
        int[] primes = r.getIntArray(R.array.primes);
        say(days.length == 3 && days[1].equals("Screens") && days[2].equals("We") && primes.length == 3 && primes[2] == 5);
        say(r.getQuantityString(R.plurals.lives, 1, 1).equals("1 life") && r.getQuantityString(R.plurals.lives, 3, 3).equals("3 lives"));
        say(r.getIdentifier("seven", "integer", "hvm.screens") == R.integer.seven && r.getIdentifier("hvm.screens:string/name", null, null) == R.string.name
                && r.getIdentifier("nothing", "string", "hvm.screens") == 0);
        say(r.getResourceName(R.string.name).equals("hvm.screens:string/name") && r.getResourceEntryName(R.id.root).equals("root")
                && r.getResourceTypeName(R.layout.main).equals("layout"));
        say(r.getColorStateList(R.color.press).getDefaultColor() == 0x8040a0ff);
        byte[] text = new byte[8];
        say(r.openRawResource(R.raw.note).read(text) == 4 && text[3] == '!');
        boolean thrown = false;
        try {
            r.getString(0x7f990001);
        } catch (Resources.NotFoundException e) {
            thrown = e.getMessage() != null;
        }
        say(thrown);
        BitmapDrawable dot = (BitmapDrawable) r.getDrawable(R.drawable.dot);
        say(dot.getBitmap().getWidth() > 0 && dot.getBitmap().getWidth() * 2 == dot.getBitmap().getHeight() * 3);
        TypedValue v = new TypedValue();
        r.getValue(R.string.again, v, true);
        say(v.type == TypedValue.TYPE_STRING && v.string.toString().equals("Screens"));
        say(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 5, r.getDisplayMetrics()) == 5 * density);
        XmlResourceParser xml = r.getXml(R.layout.one);
        while (xml.next() != XmlPullParser.START_TAG) { }
        say(xml.getName().equals("ImageView") && xml.getAttributeResourceValue("http://schemas.android.com/apk/res/android", "src", 0) == R.drawable.dot);
    }

    void themes() {
        TypedValue v = new TypedValue();
        say(getTheme().resolveAttribute(R.attr.paint, v, true) && v.data == 0x8040a0ff);          // the activity's own theme,
        say(getTheme().resolveAttribute(R.attr.title, v, true) && v.string.toString().equals("plain"));   // over its parent
        say(!getTheme().resolveAttribute(android.R.attr.textSize, v, true));
        Context other = new ContextThemeWrapper(this, R.style.Fast);
        TypedArray a = other.obtainStyledAttributes(new int[] {R.attr.speed, R.attr.title, android.R.attr.textSize});
        say(a.getInt(0, 0) == 3 && a.getString(1).equals("plain") && !a.hasValue(2) && a.getIndexCount() == 2);
        a.recycle();
        say(getTheme().resolveAttribute(R.attr.speed, v, true) && v.data == 1);                  // the wrapper's stays its own
    }

    /** What came after Android 4.0. */
    void newer() throws Exception {
        Resources r = getResources();
        android.content.res.ColorStateList list = (android.content.res.ColorStateList) Resources.class.getMethod("getColorStateList", int.class, Resources.Theme.class)
                .invoke(r, R.color.themed, getTheme());   // the theme's colour (?attr/paint), and half of it
        say(list.getDefaultColor() == 0x8040a0ff && list.getColorForState(new int[] {android.R.attr.state_pressed}, 0) == 0x4040a0ff);
        say(Resources.class.getMethod("getColor", int.class, Resources.Theme.class).invoke(r, R.color.themed, getTheme()).equals(0x8040a0ff));
        boolean without = false;
        try {
            android.view.RenderNode.create("Compose", null);
        } catch (NoClassDefFoundError e) { without = true; }
        say(without);
        View one = new View(this);
        one.getMatrix().preTranslate(5, 0);   // the app's own copy
        say(one.getMatrix().isIdentity());
        one.setTranslationX(3);
        one.getMatrix().reset();
        float[] place = {0, 0};
        one.getMatrix().mapPoints(place);
        say(place[0] == 3 && place[1] == 0);
    }

    void views() {
        setContentView(R.layout.main);
        LinearLayout root = (LinearLayout) findViewById(R.id.root);
        say(root != null && root.getChildCount() == 7 && findViewById(R.id.picture) == null);
        TextView title = (TextView) findViewById(R.id.title);
        say(title.getText().toString().equals("Screens") && title.getTag().equals("first") && title.getVisibility() == View.GONE);
        LinearLayout.LayoutParams p = (LinearLayout.LayoutParams) title.getLayoutParams();
        say(p.width == ViewGroup.LayoutParams.WRAP_CONTENT && p.height == getResources().getDimensionPixelSize(R.dimen.ten) && p.topMargin == 3 && p.weight == 2);
        Dial dial = (Dial) root.getChildAt(1);
        say(dial == findViewById(R.id.dial) && dial.finished && dial.getLayoutParams().width == 40);
        say(dial.title.equals("tag") && dial.speed == 3 && dial.paint == 0x8040a0ff);            // tag, its style, the theme
        say(root.getChildAt(2).getId() == R.id.play && ((CheckBox) findViewById(R.id.sound)).isChecked());
        say(findViewById(R.id.renamed) instanceof ImageView && ((ImageView) findViewById(R.id.renamed)).getDrawable() != null);
        View later = ((ViewStub) findViewById(R.id.later)).inflate();
        say(later == findViewById(R.id.now) && findViewById(R.id.later) == null && root.indexOfChild(later) == 5 && later.getLayoutParams().height == 6);
        FrameLayout frame = (FrameLayout) findViewById(R.id.frame);
        View one = LayoutInflater.from(this).inflate(R.layout.one, frame, false);
        say(one.getParent() == null && one.getLayoutParams() instanceof FrameLayout.LayoutParams && one.getLayoutParams().height == 2);
        frame.addView(one, 0);
        boolean thrown = false;
        try {
            root.addView(one);
        } catch (IllegalStateException e) {
            thrown = true;
        }
        say(thrown && one.getParent() == frame && findViewById(R.id.picture) == one);
        frame.removeView(one);
        say(frame.getChildCount() == 0 && one.getParent() == null && one.getContext() == this);
        View whole = getWindow().getDecorView();
        say(root.getRootView() == whole && ((ViewGroup) findViewById(android.R.id.content)).getChildAt(0) == root);
        View next = new View(this);
        setContentView(next);
        say(findViewById(R.id.root) == null && root.getParent() == null && next.getParent() != null);
    }

    volatile int turns;

    /** One thread changes a field by its updater while another looks for classes: neither waits for the other. */
    void twoAtOnce() throws InterruptedException {
        final java.util.concurrent.atomic.AtomicIntegerFieldUpdater<Screens> updater =
                java.util.concurrent.atomic.AtomicIntegerFieldUpdater.newUpdater(Screens.class, "turns");
        Thread other = new Thread() {
            @Override public void run() {
                for (int i = 0; i < 20000; i++) updater.incrementAndGet(Screens.this);
            }
        };
        other.start();
        int missing = 0;
        for (int i = 0; i < 2000; i++) {
            try {
                Class.forName("android.nothing.Here" + i);
            } catch (ClassNotFoundException e) { missing++; }
        }
        other.join();
        say(turns == 20000 && missing == 2000);
    }

    void configurations() throws Exception {
        Configuration now = new Configuration(getResources().getConfiguration()), same = new Configuration(now);
        say(now.orientation == Configuration.ORIENTATION_LANDSCAPE && now.fontScale == 1 && now.screenWidthDp > now.screenHeightDp
                && now.smallestScreenWidthDp == now.screenHeightDp && now.locale.getLanguage().equals(java.util.Locale.getDefault().getLanguage()));
        say(now.equals(same) && now.hashCode() == same.hashCode() && now.diff(same) == 0);
        same.fontScale = 1.5f;
        same.orientation = Configuration.ORIENTATION_PORTRAIT;
        say(!now.equals(same) && now.diff(same) == (0x40000000 | 0x0080));   // CONFIG_FONT_SCALE, CONFIG_ORIENTATION
        say(now.updateFrom(same) != 0 && now.equals(same));
        Configuration night = new Configuration();   // what AppCompat asks for: only what it names changes
        night.fontScale = 0;
        night.uiMode = Configuration.UI_MODE_NIGHT_YES;
        Context dark = (Context) Context.class.getMethod("createConfigurationContext", Configuration.class).invoke(this, night);
        Configuration of = dark.getResources().getConfiguration();
        say((of.uiMode & Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_YES && of.fontScale == 1 && of.orientation == Configuration.ORIENTATION_LANDSCAPE);
        say((getResources().getConfiguration().uiMode & Configuration.UI_MODE_NIGHT_MASK) == Configuration.UI_MODE_NIGHT_NO
                && new ContextThemeWrapper(dark, 0).getResources() == dark.getResources() && dark.getString(R.string.name).equals(getString(R.string.name)));
        Class<?> languages = Class.forName("android.os.LocaleList");   // what AppCompat asks for from Android 7 on
        Object two = languages.getMethod("forLanguageTags", String.class).invoke(null, "de-DE,fr-FR");
        Configuration german = new Configuration();
        Configuration.class.getMethod("setLocales", languages).invoke(german, two);
        Object one = Configuration.class.getMethod("getLocales").invoke(german);
        say(german.locale.equals(java.util.Locale.GERMANY) && languages.getMethod("size").invoke(one).equals(1) && languages.getMethod("toLanguageTags").invoke(one).equals("de-DE")
                && languages.getMethod("get", int.class).invoke(two, 1).equals(java.util.Locale.FRANCE)
                && languages.getMethod("isEmpty").invoke(Configuration.class.getMethod("getLocales").invoke(new Configuration())).equals(true));
    }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        try {
            values();
            themes();
            newer();
            views();
            twoAtOnce();
            configurations();
        } catch (Throwable e) {
            android.util.Log.e("Screens", "after check " + count, e);
        }
        check(0, count == 50);
    }
}
