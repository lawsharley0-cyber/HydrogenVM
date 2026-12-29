package com.hydrogenvm.android;

import android.app.Activity;
import android.app.AlertDialog;
import android.app.ProgressDialog;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.OpenableColumns;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.widget.ArrayAdapter;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.List;

/** The game list: import an .ipa or .apk, tap a game to play, long-press it for its settings. */
public class MainActivity extends Activity {
    private static final int PICK_GAME = 1;
    private static final int PLAY_GAME = 2;

    private ArrayAdapter<Games.Game> adapter;
    private TextView empty;
    private android.widget.EditText search;
    private android.widget.GridView grid;
    private LinearLayout dots;
    private TextView drawer;
    private float startX, startY;
    private int page, mode;
    private List<Games.Game> library = new java.util.ArrayList<>();
    private int dp(float value) { return Math.round(value * getResources().getDisplayMetrics().density); }

    private TextView caption(String text) {
        TextView label = new TextView(this);
        label.setText(text);
        label.setTextColor(Color.WHITE);
        label.setShadowLayer(dp(2), 0, dp(1), 0xbb000000);
        label.setTextSize(13);
        label.setSingleLine();
        label.setEllipsize(android.text.TextUtils.TruncateAt.END);
        label.setGravity(Gravity.CENTER);
        return label;
    }

    private TextView shortcut(LinearLayout dock, String name, int icon, int color, Runnable action) {
        LinearLayout item = new LinearLayout(this);
        item.setOrientation(LinearLayout.VERTICAL);
        item.setGravity(Gravity.CENTER);
        ImageView image = new ImageView(this);
        if (icon == android.R.drawable.ic_menu_myplaces || icon == android.R.drawable.ic_menu_manage) {
            Bitmap picture = Bitmap.createBitmap(96, 96, Bitmap.Config.ARGB_8888);
            android.graphics.Canvas canvas = new android.graphics.Canvas(picture);
            android.graphics.Paint pen = new android.graphics.Paint(android.graphics.Paint.ANTI_ALIAS_FLAG);
            pen.setColor(Color.WHITE);
            if (icon == android.R.drawable.ic_menu_myplaces) {
                canvas.drawCircle(48, 29, 21, pen);
                canvas.drawRoundRect(11, 54, 85, 92, 18, 18, pen);
            } else {
                canvas.drawRoundRect(6, 30, 90, 85, 6, 6, pen);
                pen.setStyle(android.graphics.Paint.Style.STROKE);
                pen.setStrokeWidth(7);
                canvas.drawRoundRect(30, 13, 66, 34, 6, 6, pen);
                pen.setColor(color);
                canvas.drawLine(6, 54, 90, 54, pen);
                canvas.drawRect(43, 48, 53, 62, pen);
            }
            image.setImageBitmap(picture);
        } else {
            image.setImageResource(icon);
            if (color != 0) image.setColorFilter(Color.WHITE);
        }
        image.setScaleType(ImageView.ScaleType.FIT_CENTER);
        if (color != 0) {
            android.graphics.drawable.GradientDrawable tile = new android.graphics.drawable.GradientDrawable(
                    android.graphics.drawable.GradientDrawable.Orientation.TOP_BOTTOM,
                    new int[]{color, color & 0xccffffff, color});
            tile.setStroke(dp(1), 0x99ffffff);
            tile.setCornerRadius(dp(4));
            image.setBackground(tile);
            image.setPadding(dp(6), dp(6), dp(6), dp(6));
        }
        style.remember(name, image);
        item.addView(image, new LinearLayout.LayoutParams(dp(46), dp(46)));
        TextView text = caption(name);
        text.setPadding(0, dp(6), 0, 0);
        item.addView(text);
        item.setBackground(highlight());
        item.setSoundEffectsEnabled(false);
        item.setOnClickListener(v -> { feedback(v); action.run(); });
        dock.addView(item, new LinearLayout.LayoutParams(0, -2, 1));
        return text;
    }

    private LinearLayout homeRoot, favorites, utilityRow;
    private android.widget.TextClock widget;
    private android.graphics.drawable.GradientDrawable sky;
    private AlertDialog lockDialog;
    private HomeStyle style;

    boolean option(String key) {
        return getPreferences(MODE_PRIVATE).getBoolean(key, !key.equals("navigation") && !key.equals("vibrate"));
    }

    private static final int BLUE = 0xff33b5e5;
    private TextView heading;
    private LinearLayout titleBar, tabs;
    private final TextView[] tabLabels = new TextView[3];
    private android.graphics.drawable.GradientDrawable dark;
    private TextView toast;
    private final Runnable hideToast = () -> { if (toast != null) toast.setVisibility(View.GONE); };

    private void feedback(View v) {
        style.play(HomeStyle.TOUCH);
        if (option("vibrate")) v.performHapticFeedback(android.view.HapticFeedbackConstants.CLOCK_TICK);
    }

    private android.graphics.drawable.StateListDrawable highlight() {
        android.graphics.drawable.StateListDrawable bg = new android.graphics.drawable.StateListDrawable();
        bg.addState(new int[]{android.R.attr.state_pressed}, new android.graphics.drawable.ColorDrawable(0x6633b5e5));
        bg.addState(new int[]{}, new android.graphics.drawable.ColorDrawable(Color.TRANSPARENT));
        return bg;
    }

    void flash(String text) {
        if (toast == null) {
            toast = caption("");
            toast.setPadding(dp(20),dp(10),dp(20),dp(10));
            toast.setTypeface(android.graphics.Typeface.create("sans-serif-condensed",0));
            android.graphics.drawable.GradientDrawable bg = new android.graphics.drawable.GradientDrawable();
            bg.setColor(0xcc222222);
            bg.setCornerRadius(dp(28));
            toast.setBackground(bg);
            android.widget.FrameLayout.LayoutParams params = new android.widget.FrameLayout.LayoutParams(-2,-2,Gravity.BOTTOM|Gravity.CENTER_HORIZONTAL);
            params.bottomMargin=dp(84);
            addContentView(toast, params);
        }
        toast.setText(text);
        toast.setVisibility(View.VISIBLE);
        toast.announceForAccessibility(text);
        main.removeCallbacks(hideToast);
        main.postDelayed(hideToast,2400);
    }

    private void addChrome(LinearLayout root) {
        dark = new android.graphics.drawable.GradientDrawable(
                android.graphics.drawable.GradientDrawable.Orientation.TOP_BOTTOM, new int[]{Color.BLACK,0xff1b2226});
        titleBar = new LinearLayout(this);
        titleBar.setGravity(Gravity.CENTER_VERTICAL);
        titleBar.setBackgroundColor(0xff282828);
        ImageView icon = new ImageView(this);
        icon.setImageResource(android.R.drawable.ic_dialog_dialer);
        icon.setPadding(dp(8),dp(8),dp(8),dp(8));
        titleBar.addView(icon, new LinearLayout.LayoutParams(dp(44),dp(44)));
        heading = caption("Hydrogen");
        heading.setTextSize(20);
        heading.setShadowLayer(0,0,0,0);
        heading.setTypeface(android.graphics.Typeface.create("sans-serif-light",0));
        heading.setGravity(Gravity.START|Gravity.CENTER_VERTICAL);
        titleBar.addView(heading, new LinearLayout.LayoutParams(0,-1,1));
        TextView more = caption("⋮");
        more.setContentDescription("More options");
        more.setTextSize(28);
        more.setBackground(highlight());
        more.setSoundEffectsEnabled(false);
        more.setOnClickListener(v -> {
            feedback(v);
            classicDialog().setTitle("Hydrogen").setItems(new String[]{"Import","Home settings","Tools","Lock","Help"},
                (d,i) -> {
                    switch(i) {
                        case 0: pickGame(); break;
                        case 1: homeSettings(); break;
                        case 2: tools(); break;
                        case 3: lockHome(); break;
                        default: help();
                    }
                }).show();
        });
        titleBar.addView(more,new LinearLayout.LayoutParams(dp(48),-1));
        root.addView(titleBar,new LinearLayout.LayoutParams(-1,dp(48)));
        tabs = new LinearLayout(this);
        tabs.setBackgroundColor(0xff222222);
        for(int i=0; i<3; i++){
            int index=i;
            TextView tab=caption(new String[]{"APPS","RECENT","TOOLS"}[i]);
            tab.setTextSize(12);
            tab.setTextColor(BLUE);
            tab.setTypeface(android.graphics.Typeface.DEFAULT_BOLD);
            tab.setBackground(highlight());
            tab.setSoundEffectsEnabled(false);
            tab.setOnClickListener(v -> { feedback(v); if(index==2)tools();else show(index==0?2:1); });
            tabs.addView(tab,new LinearLayout.LayoutParams(0,-1,1));
            tabLabels[i]=tab;
        }
        root.addView(tabs,new LinearLayout.LayoutParams(-1,dp(44)));
    }

    private void underline(android.widget.EditText field) {
        field.setBackground(new android.graphics.drawable.Drawable() {
            final android.graphics.Paint paint = new android.graphics.Paint();
            @Override public void draw(android.graphics.Canvas c) {
                paint.setColor(field.isFocused() ? BLUE : 0x99b3e5fc);
                int b=getBounds().bottom, w=getBounds().width();
                c.drawRect(0,b-dp(1),w,b,paint);
                c.drawRect(0,b-dp(6),dp(1),b,paint);
                c.drawRect(w-dp(1),b-dp(6),w,b,paint);
            }
            @Override public void setAlpha(int value){paint.setAlpha(value);}
            @Override public void setColorFilter(android.graphics.ColorFilter value){paint.setColorFilter(value);}
            @Override public int getOpacity(){return android.graphics.PixelFormat.TRANSLUCENT;}
        });
    }

    void appearance() {
        boolean home = mode == 0 && search.length() == 0;
        boolean tall = getResources().getConfiguration().screenHeightDp >= 520;
        titleBar.setVisibility(home || !tall ? View.GONE : View.VISIBLE);
        tabs.setVisibility(!home && search.length()==0 && tall ? View.VISIBLE : View.GONE);
        heading.setText(search.length()>0 ? "Search" : mode==1 ? "Recent games" : "Applications");

        for (int i=0;i<3;i++) {
            boolean active = (i==0 && mode==2) || (i==1 && mode==1);
            android.graphics.drawable.ColorDrawable line=new android.graphics.drawable.ColorDrawable(BLUE);
            line.setBounds(0,0,dp(96),dp(active?4:1));
            tabLabels[i].setCompoundDrawables(null,null,null,line);
            tabLabels[i].setSelected(active);
        }
        widget.setVisibility(home && tall && option("clock") ? View.VISIBLE : View.GONE);
        utilityRow.setVisibility(mode == 2 && search.length() == 0 && tall ? View.VISIBLE : View.GONE);
        favorites.setVisibility(home && tall && option("favorites") ? View.VISIBLE : View.GONE);
        sky.setColors(option("blue") ? new int[]{0xff24acdc, 0xff068bbe, 0xff03548a, 0xff042148}
                : new int[]{0xff222433, 0xff434d61, 0xff1b2639, 0xff101318});
        if (home) homeRoot.setBackground(style.background(sky));
        else homeRoot.setBackground(dark);
    }

    private void handoff(Intent intent) {
        try { startActivity(intent); }
        catch (android.content.ActivityNotFoundException | SecurityException e) {
            classicDialog().setMessage("No available app on this device can open that action.")
                .setPositiveButton("OK", null).show();
        }
    }

    private void tools() {
        String[] labels = {"Phone", "Messages", "Contacts", "Clock", "Calendar", "Calculator", "Camera", "Gallery", "Music", "Browser"};
        Intent[] actions = {
            new Intent(Intent.ACTION_DIAL),
            new Intent(Intent.ACTION_SENDTO, Uri.parse("smsto:")),
            new Intent(Intent.ACTION_VIEW, android.provider.ContactsContract.Contacts.CONTENT_URI),
            new Intent(android.provider.AlarmClock.ACTION_SHOW_ALARMS),
            Intent.makeMainSelectorActivity(Intent.ACTION_MAIN, Intent.CATEGORY_APP_CALENDAR),
            Intent.makeMainSelectorActivity(Intent.ACTION_MAIN, Intent.CATEGORY_APP_CALCULATOR),
            new Intent(android.provider.MediaStore.INTENT_ACTION_STILL_IMAGE_CAMERA),
            Intent.makeMainSelectorActivity(Intent.ACTION_MAIN, Intent.CATEGORY_APP_GALLERY),
            Intent.makeMainSelectorActivity(Intent.ACTION_MAIN, Intent.CATEGORY_APP_MUSIC),
            Intent.makeMainSelectorActivity(Intent.ACTION_MAIN, Intent.CATEGORY_APP_BROWSER)
        };
        classicDialog().setTitle("Open on this device").setItems(labels, (d,i) -> handoff(actions[i]))
            .setNegativeButton("Back", null).show();
    }

    private void homeSettings() {
        String[] options = {"Clock widget", "Communication shortcuts", "Ice blue wallpaper", "Home transitions", "Sound feedback", "Haptic feedback", "Game navigation bar"};
        String[] keys = {"clock", "favorites", "blue", "motion", "click", "vibrate", "navigation"};
        if (style.hasWallpaper()) {
            options[2] = "Use custom wallpaper";
            keys[2] = "customWallpaper";
        }
        boolean[] enabled = new boolean[keys.length];
        for (int i = 0; i < keys.length; i++) enabled[i] = option(keys[i]);
        classicDialog().setTitle("Home settings")
            .setMultiChoiceItems(options, enabled, (d,i,on) -> {
                getPreferences(MODE_PRIVATE).edit().putBoolean(keys[i],on).apply();
                appearance();
            }).setNeutralButton("Personalize", (d,w) -> style.customize())
            .setNegativeButton("Game settings", (d,w) -> chooseSettings())
            .setPositiveButton("Done", null).show();
    }

    // Decorative lock inside the activity. The Android keyguard stays in charge of security.
    private void lockHome() {
        if (lockDialog != null && lockDialog.isShowing()) return;
        LinearLayout panel = new LinearLayout(this);
        panel.setGravity(Gravity.CENTER);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setBackgroundColor(0xff091829);
        android.widget.TextClock time = new android.widget.TextClock(this);
        time.setTextSize(44);
        time.setTextColor(0xff33b5e5);
        panel.addView(time);
        panel.addView(caption("Drag the ring to unlock"));
        TextView ring = caption("◎");
        ring.setTextSize(48);
        ring.setTextColor(Color.WHITE);
        ring.setGravity(Gravity.CENTER);
        ring.setContentDescription("Unlock");
        panel.addView(ring, new LinearLayout.LayoutParams(dp(96),dp(96)));
        lockDialog = classicDialog().setView(panel).setCancelable(false).create();
        ring.setOnClickListener(v -> lockDialog.dismiss());
        ring.setOnTouchListener((v,e) -> {
            float x=e.getX()-v.getWidth()/2f + v.getTranslationX();
            float y=e.getY()-v.getHeight()/2f + v.getTranslationY();
            double length=Math.hypot(x,y);
            if (e.getActionMasked() == android.view.MotionEvent.ACTION_MOVE) {
                float scale=(float)Math.min(1,dp(48)/Math.max(1,length));
                v.setTranslationX(x*scale); v.setTranslationY(y*scale);
            } else if (e.getActionMasked() == android.view.MotionEvent.ACTION_UP ||
                    e.getActionMasked() == android.view.MotionEvent.ACTION_CANCEL) {
                if (e.getActionMasked() == android.view.MotionEvent.ACTION_UP && length >= dp(42)) v.performClick();
                v.setTranslationX(0); v.setTranslationY(0);
            }
            return true;
        });
        style.play(HomeStyle.LOCK);
        lockDialog.setOnDismissListener(d -> style.play(HomeStyle.UNLOCK));
        lockDialog.show();
        lockDialog.getWindow().setLayout(-1,-1);
    }


    private void show(int next) {
        mode = next;
        if (option("motion") && android.animation.ValueAnimator.areAnimatorsEnabled()) {
            grid.setAlpha(0.4f);
            grid.setTranslationY(dp(14));
            grid.animate().alpha(1).translationY(0).setDuration(180).start();
        }
        page = 0;
        search.setText("");
        search.clearFocus();
        getSystemService(android.view.inputmethod.InputMethodManager.class)
                .hideSoftInputFromWindow(search.getWindowToken(), 0);
        populate();
    }

    private void populate() {
        String query = search.getText().toString().trim().toLowerCase(java.util.Locale.ROOT);
        List<Games.Game> shown = new java.util.ArrayList<>(library);
        android.content.SharedPreferences prefs = getPreferences(MODE_PRIVATE);
        if (!query.isEmpty()) {
            shown.removeIf(g -> !(g.title + " " + g.bundleId).toLowerCase(java.util.Locale.ROOT).contains(query));
        } else if (mode == 1) {
            shown.removeIf(g -> !prefs.contains("played." + g.bundleId));
            shown.sort((a,b) -> Long.compare(prefs.getLong("played." + b.bundleId, 0), prefs.getLong("played." + a.bundleId, 0)));
        } else if (mode == 2) {
            shown.sort((a,b) -> a.title.compareToIgnoreCase(b.title));
        } else {
            shown.sort((a,b) -> Long.compare(prefs.getLong("played." + b.bundleId, 0), prefs.getLong("played." + a.bundleId, 0)));
        }
        int capacity = mode == 0 && query.isEmpty() ? 4 : 20;
        int count = Math.max(1, (shown.size() + capacity - 1) / capacity);
        page = Math.min(count - 1, Math.max(0, page));
        appearance();
        grid.setStackFromBottom(capacity == 4);
        adapter.clear();
        adapter.addAll(shown.subList(page * capacity, Math.min(shown.size(), (page + 1) * capacity)));
        grid.setSelection(0);
        empty.setVisibility(shown.isEmpty() ? View.VISIBLE : View.GONE);
        empty.setText(!query.isEmpty() ? "No matches · Clear search" : mode == 1 ? "No recent games · Home" : "＋  Import an .ipa or .apk");
        drawer.setText(mode == 2 ? "Home" : "Apps");
        dots.removeAllViews();
        for (int i = Math.max(0, page - 3); i < Math.min(count, page + 4); i++) {
            final int index = i;
            TextView dot = caption(i == 0 ? "⌂" : "▪");
            dot.setTextSize(19);
            dot.setAlpha(page == i ? 1f : 0.5f);
            dot.setContentDescription("Page " + (i + 1) + " of " + count);
            dot.setOnClickListener(v -> { page = index; populate(); });
            dots.addView(dot, new LinearLayout.LayoutParams(dp(44), -1));
        }
    }

    // Match the launcher's ICS-era blue dividers, dark panels and square checkboxes.
    private AlertDialog.Builder classicDialog() {
        return new AlertDialog.Builder(this, AlertDialog.THEME_HOLO_DARK);
    }

    private void chooseSettings() {
        if (library.isEmpty()) { help(); return; }
        String[] titles = new String[library.size()];
        for (int i = 0; i < titles.length; i++) titles[i] = library.get(i).title;
        List<Games.Game> choices = library;
        classicDialog().setTitle("Game settings").setItems(titles, (d,i) -> settings(choices.get(i))).show();
    }

    void help() {
        classicDialog().setTitle("HydrogenVM")
            .setMessage("Import a game you own. Tap to play or hold for settings. Swipe between pages. Apps shows the full library in alphabetical order.")
            .setPositiveButton("Done", null).setNeutralButton("Share last log", (d,w) -> shareLastLog()).show();
    }

    @Override public void onBackPressed() {
        if (mode != 0 || page != 0 || search.length() != 0) show(0);
        else super.onBackPressed();
    }


    private final Handler main = new Handler(Looper.getMainLooper());

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        style = new HomeStyle(this);
        installCrashCatcher(getApplicationContext());
        if (getActionBar() != null) getActionBar().hide();
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        homeRoot = root;
        sky = new android.graphics.drawable.GradientDrawable(
                android.graphics.drawable.GradientDrawable.Orientation.TOP_BOTTOM,
                new int[]{0xff10426d, 0xff129fd6, 0xff0475af, 0xff062f56});
        sky.setGradientType(android.graphics.drawable.GradientDrawable.RADIAL_GRADIENT);
        sky.setGradientCenter(0.30f, 0.37f);
        sky.setGradientRadius(dp(540));
        root.setBackground(sky);
        root.setPadding(dp(6), dp(16), dp(6), dp(8));
        addChrome(root);
        search = new android.widget.EditText(this);
        search.setHint("Search games");
        search.setSingleLine();
        search.setHintTextColor(0xeeffffff);
        search.setTextColor(Color.WHITE);
        search.setTextSize(19);
        search.setTypeface(android.graphics.Typeface.SERIF);
        search.setPadding(dp(12), 0, dp(10), 0);
        search.setCompoundDrawablesWithIntrinsicBounds(0, 0, android.R.drawable.ic_menu_search, 0);
        underline(search);
        search.setTypeface(android.graphics.Typeface.create("sans-serif-light",0));
        search.setImeOptions(android.view.inputmethod.EditorInfo.IME_ACTION_SEARCH);
        LinearLayout.LayoutParams bar = new LinearLayout.LayoutParams(-1, dp(48));
        bar.setMargins(dp(5), 0, dp(5), dp(6));
        root.addView(search, bar);
        widget = new android.widget.TextClock(this);
        widget.setTextSize(43);
        widget.setTextColor(Color.WHITE);
        widget.setTypeface(android.graphics.Typeface.create("sans-serif-light",0));
        widget.setShadowLayer(dp(2),0,dp(1),0x99000000);
        widget.setPadding(dp(12),dp(9),0,0);
        widget.setOnClickListener(v -> handoff(new Intent(android.provider.AlarmClock.ACTION_SHOW_ALARMS)));
        widget.setContentDescription("Open alarms");
        root.addView(widget);
        favorites = new LinearLayout(this);
        favorites.setGravity(Gravity.CENTER);
        shortcut(favorites, "Phone", android.R.drawable.ic_menu_call, 0xff62b22c, () -> handoff(new Intent(Intent.ACTION_DIAL)));
        shortcut(favorites, "Contacts", android.R.drawable.ic_menu_myplaces, 0xffff8722, () ->
                handoff(new Intent(Intent.ACTION_VIEW, android.provider.ContactsContract.Contacts.CONTENT_URI)));
        shortcut(favorites, "Messages", android.R.drawable.ic_dialog_email, 0xffe8a623, () ->
                handoff(new Intent(Intent.ACTION_SENDTO, Uri.parse("smsto:"))));
        shortcut(favorites, "Lock", android.R.drawable.ic_lock_lock, 0xff176391, this::lockHome);

        utilityRow = new LinearLayout(this);
        utilityRow.setPadding(0, dp(12), 0, dp(12));
        shortcut(utilityRow, "Camera", android.R.drawable.ic_menu_camera, 0xff415269, () ->
                handoff(new Intent(android.provider.MediaStore.INTENT_ACTION_STILL_IMAGE_CAMERA)));
        shortcut(utilityRow, "Gallery", android.R.drawable.ic_menu_gallery, 0xffcc5577, () ->
                handoff(Intent.makeMainSelectorActivity(Intent.ACTION_MAIN, Intent.CATEGORY_APP_GALLERY)));
        shortcut(utilityRow, "Music", android.R.drawable.ic_media_play, 0xfff09225, () ->
                handoff(Intent.makeMainSelectorActivity(Intent.ACTION_MAIN, Intent.CATEGORY_APP_MUSIC)));
        shortcut(utilityRow, "Browser", android.R.drawable.ic_menu_compass, 0xff269dcb, () ->
                handoff(Intent.makeMainSelectorActivity(Intent.ACTION_MAIN, Intent.CATEGORY_APP_BROWSER)));
        root.addView(utilityRow);
        empty = caption("");
        empty.setPadding(0, dp(10), 0, dp(10));
        empty.setMinimumHeight(dp(48));
        empty.setOnClickListener(v -> {
            if (search.length() > 0 || mode == 1) show(0); else pickGame();
        });
        root.addView(empty);
        grid = new android.widget.GridView(this);
        grid.setNumColumns(4);
        grid.setSelector(highlight());
        grid.setSoundEffectsEnabled(false);
        grid.setVerticalSpacing(dp(8));
        grid.setPadding(0, dp(8), 0, dp(6));
        grid.setStackFromBottom(true);
        grid.setGravity(Gravity.CENTER);
        adapter = new ArrayAdapter<Games.Game>(this, 0) {
            @Override public View getView(int position, View convert, ViewGroup parent) {
                return gameRow(getItem(position), convert);
            }
        };
        grid.setAdapter(adapter);
        grid.setOnItemClickListener((parent, view, position, id) -> { feedback(view); play(adapter.getItem(position)); });
        grid.setOnItemLongClickListener((parent, view, position, id) -> {
            settings(adapter.getItem(position));
            return true;
        });
        grid.setOnTouchListener((v, event) -> {
            if (event.getActionMasked() == android.view.MotionEvent.ACTION_DOWN) {
                startX = event.getX();
                startY = event.getY();
            } else if (event.getActionMasked() == android.view.MotionEvent.ACTION_UP) {
                float dx = event.getX() - startX;
                if (Math.abs(dx) > Math.max(dp(55), Math.abs(event.getY() - startY) * 2)) {
                    grid.cancelLongPress();
                    page += dx < 0 ? 1 : -1;
                    populate();
                    return true;
                }
            }
            return false;
        });
        root.addView(grid, new LinearLayout.LayoutParams(-1, 0, 1));
        root.addView(favorites);
        dots = new LinearLayout(this);
        dots.setGravity(Gravity.CENTER);
        root.addView(dots, new LinearLayout.LayoutParams(-1, dp(44)));
        LinearLayout dock = new LinearLayout(this);
        dock.setGravity(Gravity.CENTER);
        shortcut(dock, "Import", android.R.drawable.stat_sys_download_done, 0xff69bf2d, this::pickGame);
        shortcut(dock, "Recent", android.R.drawable.ic_menu_recent_history, 0xffff8222, () -> show(1));
        shortcut(dock, "Settings", android.R.drawable.ic_menu_preferences, 0xff607d8b, this::homeSettings);
        shortcut(dock, "Tools", android.R.drawable.ic_menu_manage, 0xff1f9ada, this::tools);
        drawer = shortcut(dock, "Apps", android.R.drawable.ic_dialog_dialer, 0, () -> show(mode == 2 ? 0 : 2));
        dock.setPadding(0, dp(8), 0, 0);
        View edge = new View(this);
        edge.setBackgroundColor(0x66b3e5fc);
        root.addView(edge, new LinearLayout.LayoutParams(-1, dp(1)));
        root.addView(dock);
        root.setFocusableInTouchMode(true);
        root.requestFocus();
        search.addTextChangedListener(new android.text.TextWatcher() {
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            public void onTextChanged(CharSequence s, int start, int before, int count) {}
            public void afterTextChanged(android.text.Editable s) { page = 0; populate(); }
        });
        setContentView(root);
        style.load();
        refresh();
        reportLastCrash();
        testHooks(getIntent());
    }

    /**
     * Debug builds only, for testing from a computer: "importPath" imports a file the app can read,
     * "play" starts the imported game with that bundle id.
     */
    private void testHooks(Intent i) {
        if ((getApplicationInfo().flags & android.content.pm.ApplicationInfo.FLAG_DEBUGGABLE) == 0 || i == null) return;
        String path = i.getStringExtra("importPath");
        if (path != null) importGame(Uri.fromFile(new File(path)));
        String play = i.getStringExtra("play");
        if (play != null) for (Games.Game g : Games.list(this)) if (g.bundleId.equals(play)) play(g);
    }

    private final java.util.Map<String, Bitmap> icons = new java.util.HashMap<>();

    /** One row: the game's icon (made from its own icon files the first time) and its title. */
    private View gameRow(Games.Game g, View convert) {
        float dp = getResources().getDisplayMetrics().density;
        LinearLayout row = convert instanceof LinearLayout ? (LinearLayout) convert : null;
        ImageView icon;
        TextView label;
        if (row == null) {
            row = new LinearLayout(this);
            row.setOrientation(LinearLayout.VERTICAL);
            row.setGravity(Gravity.CENTER);
            row.setPadding((int) (4 * dp), (int) (8 * dp), (int) (4 * dp), (int) (8 * dp));
            icon = new ImageView(this);
            icon.setScaleType(ImageView.ScaleType.FIT_CENTER);
            row.addView(icon, new LinearLayout.LayoutParams((int) (56 * dp), (int) (56 * dp)));
            label = caption("");
            label.setPadding(0, dp(5), 0, 0);
            row.addView(label);
        } else {
            icon = (ImageView) row.getChildAt(0);
            label = (TextView) row.getChildAt(1);
        }
        label.setText(g.title);
        Bitmap b = icons.get(g.bundlePath);
        if (b == null && g.iconFile().isFile()) {
            b = BitmapFactory.decodeFile(g.iconFile().getAbsolutePath());
            if (b != null) icons.put(g.bundlePath, b);
        }
        if (b != null) icon.setImageBitmap(b);
        else icon.setImageResource(R.drawable.icon);
        return row;
    }

    /** Makes icons for games imported before icons were kept, off the main thread. */
    private void makeMissingIcons(List<Games.Game> games) {
        new Thread(() -> {
            boolean made = false;
            for (Games.Game g : games) {
                if (g.iconFile().isFile()) continue;
                made |= Native.writeIcon(g.bundlePath, g.iconFile().getAbsolutePath());
            }
            if (made) main.post(() -> adapter.notifyDataSetChanged());
        }).start();
    }

    /** If the app died during a game (or crashed anywhere), show what happened and offer to share it. */
    private void reportLastCrash() {
        File marker = Games.runMarker(this), appCrash = Games.appCrash(this);
        if (!marker.isFile() && !appCrash.isFile()) return;
        // Reading the logs takes a moment: off the main thread, then shown.
        new Thread(() -> {
            String report = buildCrashReport();
            if (!report.isEmpty()) main.post(() -> showReport(report));
        }).start();
    }

    private String buildCrashReport() {
        File marker = Games.runMarker(this), log = Games.lastLog(this), appCrash = Games.appCrash(this);
        StringBuilder report = new StringBuilder();
        if (marker.isFile()) {
            report.append("HydrogenVM closed while playing ").append(Games.readText(marker, 500).trim()).append(".\n\n");
            report.append("Last lines of the game's log:\n").append(Games.readText(log, 12000)).append("\n");
            report.append("System log for HydrogenVM:\n").append(systemLog());
            //noinspection ResultOfMethodCallIgnored
            marker.delete();
        }
        if (appCrash.isFile()) {
            report.append("\nApp error:\n").append(Games.readText(appCrash, 8000));
            //noinspection ResultOfMethodCallIgnored
            appCrash.delete();
        }
        return report.toString();
    }

    /** The app's own lines in the system log (Android lets an app read its own), including native crash lines. */
    static String systemLog() {
        try {
            Process p = Runtime.getRuntime().exec(new String[]{"logcat", "-d", "-t", "400", "-v", "brief"});
            // InputStream.readAllBytes is Android 13+; this app runs from Android 12.
            java.io.ByteArrayOutputStream bytes = new java.io.ByteArrayOutputStream();
            try (InputStream in = p.getInputStream()) {
                byte[] buf = new byte[8192];
                for (int n; (n = in.read(buf)) > 0; ) bytes.write(buf, 0, n);
            }
            String text = bytes.toString("UTF-8");
            p.waitFor();
            return text.length() > 20000 ? text.substring(text.length() - 20000) : text;
        } catch (Exception e) {
            return "(unavailable: " + e.getMessage() + ")";
        }
    }

    private void showReport(String report) {
        TextView text = new TextView(this);
        text.setText(report);
        text.setTextIsSelectable(true);
        text.setTextSize(11);
        int pad = (int) (12 * getResources().getDisplayMetrics().density);
        text.setPadding(pad, pad, pad, pad);
        android.widget.ScrollView scroll = new android.widget.ScrollView(this);
        scroll.addView(text);
        classicDialog()
                .setTitle("The game closed unexpectedly")
                .setView(scroll)
                .setPositiveButton("Share report", (d, w) -> {
                    Intent send = new Intent(Intent.ACTION_SEND);
                    send.setType("text/plain");
                    send.putExtra(Intent.EXTRA_SUBJECT, "HydrogenVM Android crash report");
                    send.putExtra(Intent.EXTRA_TEXT, report.length() > 90000 ? report.substring(report.length() - 90000) : report);
                    startActivity(Intent.createChooser(send, "Share report"));
                })
                .setNegativeButton("Close", null)
                .show();
    }

    private void refresh() {
        List<Games.Game> games = Games.list(this);
        library = games;
        populate();
        makeMissingIcons(games);
    }

    @Override protected void onDestroy() {
        main.removeCallbacks(hideToast);
        style.close();
        super.onDestroy();
    }

    private void pickGame() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        startActivityForResult(i, PICK_GAME);
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == PLAY_GAME && result == RESULT_OK) {
            show(data != null && data.getBooleanExtra("recent",false) ? 1 : 0);
            return;
        }
        if (result == RESULT_OK && data != null && data.getData() != null && style.importChoice(request, data.getData())) return;
        if (request != PICK_GAME || result != RESULT_OK || data == null || data.getData() == null) return;
        importGame(data.getData());
    }

    @SuppressWarnings("deprecation")
    private void importGame(Uri uri) {
        ProgressDialog progress = ProgressDialog.show(this, "Importing", "Copying and unpacking the game…", true, false);
        new Thread(() -> {
            String message;
            File copy = null;
            try {
                String name = displayName(uri);
                String lower = name.toLowerCase();
                String ext = lower.endsWith(".apk") || lower.endsWith(".xapk") || lower.endsWith(".apks") || lower.endsWith(".apkm")
                        ? lower.substring(lower.lastIndexOf('.')) : ".ipa";
                copy = new File(getCacheDir(), "import" + ext);
                try (InputStream in = getContentResolver().openInputStream(uri); OutputStream out = new FileOutputStream(copy)) {
                    if (in == null) throw new java.io.IOException("can't open the file");
                    byte[] buf = new byte[1 << 16];
                    for (int n; (n = in.read(buf)) > 0; ) out.write(buf, 0, n);
                }
                String[] r = Native.importGame(copy.getAbsolutePath(), Games.appsRoot(this).getAbsolutePath());
                if (!r[0].isEmpty()) {
                    Games.remember(r[0], r[1], r[2]);
                    Native.writeIcon(r[0], new File(new File(r[0]).getParentFile(), "hvm-icon.png").getAbsolutePath());
                }
                message = r[3].isEmpty() ? "Imported " + r[1] + "." : r[3];
            } catch (Exception e) {
                message = "Import failed: " + e.getMessage();
            } finally {
                if (copy != null) //noinspection ResultOfMethodCallIgnored
                    copy.delete();
            }
            final String shown = message;
            main.post(() -> {
                progress.dismiss();
                refresh();
                if (shown.startsWith("Imported ")) { style.play(HomeStyle.IMPORT); flash(shown); return; }
                classicDialog().setMessage(shown).setPositiveButton("OK", null).show();
            });
        }).start();
    }

    private String displayName(Uri uri) {
        if ("file".equals(uri.getScheme()) && uri.getLastPathSegment() != null) return uri.getLastPathSegment();
        try (Cursor c = getContentResolver().query(uri, new String[]{OpenableColumns.DISPLAY_NAME}, null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (Exception ignored) {
        }
        String last = uri.getLastPathSegment();
        return last == null ? "game.ipa" : last;
    }

    private void play(Games.Game g) {
        getPreferences(MODE_PRIVATE).edit().putLong("played." + g.bundleId, System.currentTimeMillis()).apply();
        populate();
        Intent i = new Intent(this, GameActivity.class);
        i.putExtra("bundlePath", g.bundlePath);
        i.putExtra("homePath", g.homePath());
        i.putExtra("bundleId", g.bundleId);
        i.putExtra("title", g.title);
        i.putExtra("navigation", option("navigation"));
        startActivityForResult(i, PLAY_GAME);
    }

    private void settings(Games.Game g) {
        final String[] labels = {
                "Higher resolution (sharper 3D, up to 3x)",
                "Fill the screen (taller screen; games made for the old screen are shown normally)",
                "Unlock frame rate (30 fps games at 60; experimental)"};
        final String[] keys = {Games.HIGHER_RESOLUTION, Games.FILL_SCREEN, Games.UNLOCK_FPS};
        boolean[] on = new boolean[keys.length];
        for (int i = 0; i < keys.length; i++) on[i] = Games.flag(this, keys[i], g.bundleId);
        classicDialog()
                .setTitle(g.title)
                .setMultiChoiceItems(labels, on, (d, which, checked) -> Games.setFlag(this, keys[which], g.bundleId, checked))
                .setPositiveButton("Done", null)
                // The log of the last game played (any game), for reports such as "taps do nothing".
                .setNeutralButton("Share last game's log", (d, w) -> shareLastLog())
                .setNegativeButton("Delete game", (d, w) -> classicDialog()
                        .setMessage("Delete " + g.title + " and its saved data?")
                        .setPositiveButton("Delete", (d2, w2) -> {
                            Games.delete(g.folder);
                            refresh();
                        })
                        .setNegativeButton("Cancel", null)
                        .show())
                .show();
    }

    private void shareLastLog() {
        String log = Games.readText(Games.lastLog(this), 90000);
        if (log.isEmpty()) {
            classicDialog().setMessage("No game has been played yet.").setPositiveButton("OK", null).show();
            return;
        }
        Intent send = new Intent(Intent.ACTION_SEND);
        send.setType("text/plain");
        send.putExtra(Intent.EXTRA_SUBJECT, "HydrogenVM Android game log");
        send.putExtra(Intent.EXTRA_TEXT, log);
        startActivity(Intent.createChooser(send, "Share log"));
    }

    /** Java errors anywhere in the app are written down for the next start, then the app closes as usual. */
    static void installCrashCatcher(android.content.Context c) {
        final Thread.UncaughtExceptionHandler previous = Thread.getDefaultUncaughtExceptionHandler();
        if (previous instanceof CrashCatcher) return;
        Thread.setDefaultUncaughtExceptionHandler(new CrashCatcher(c, previous));
    }

    static final class CrashCatcher implements Thread.UncaughtExceptionHandler {
        private final android.content.Context context;
        private final Thread.UncaughtExceptionHandler previous;
        CrashCatcher(android.content.Context c, Thread.UncaughtExceptionHandler p) { context = c; previous = p; }
        @Override public void uncaughtException(Thread t, Throwable e) {
            java.io.StringWriter w = new java.io.StringWriter();
            e.printStackTrace(new java.io.PrintWriter(w));
            Games.writeText(Games.appCrash(context), "Thread " + t.getName() + ":\n" + w);
            if (previous != null) previous.uncaughtException(t, e);
        }
    }
}
