package com.hydrogenvm.android;

import android.graphics.*;
import android.view.*;
import java.io.*;
import org.junit.*;
import org.junit.runner.RunWith;
import org.robolectric.*;
import org.robolectric.annotation.*;

@RunWith(RobolectricTestRunner.class)
@Config(sdk = 34, manifest = Config.NONE, qualifiers = "w360dp-h740dp-mdpi")
@GraphicsMode(GraphicsMode.Mode.NATIVE)
public class HomeTest {
  @Test
  public void localImages() throws Exception {
    var c = Robolectric.buildActivity(MainActivity.class);
    var a = c.get();
    a.setTheme(android.R.style.Theme_DeviceDefault);
    c.setup();
    View v = a.findViewById(android.R.id.content);
    draw(v,360,740,"prior");
    click(v,"Settings");
    var settings = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog();
    draw(settings.getWindow().getDecorView(),360,520,"settings-new");
    click(settings.getWindow().getDecorView(), "Personalize");
    Shadows.shadowOf(android.os.Looper.getMainLooper()).idle();
    var menu = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog();
    Assert.assertTrue(menu.isShowing());
    menu.dismiss();
    File picked = new File(a.getCacheDir(),"picked.png");
    Bitmap icon = Bitmap.createBitmap(720,540,Bitmap.Config.ARGB_8888);
    Canvas canvas = new Canvas(icon);
    Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
    paint.setColor(0xff10baba);
    canvas.drawCircle(360,270,260,paint);
    paint.setStyle(Paint.Style.STROKE);
    paint.setStrokeWidth(32);
    paint.setColor(Color.WHITE);
    canvas.drawRoundRect(274,106,446,434,30,30,paint);
    canvas.drawLine(326,377,394,377,paint);
    try (var out = new FileOutputStream(picked)) {
      icon.compress(Bitmap.CompressFormat.PNG,100,out);
    }
    var data = new android.content.Intent().setData(android.net.Uri.fromFile(picked));
    a.onActivityResult(110,android.app.Activity.RESULT_OK,data);
    File saved = new File(a.getFilesDir(),"appearance/icon-Phone");
    awaitFile(saved);
    Bitmap result = BitmapFactory.decodeFile(saved.getPath());
    Assert.assertEquals(256,result.getWidth());
    Assert.assertEquals(0,Color.alpha(result.getPixel(1,1)));
    try (var out = new FileOutputStream(picked)) { out.write(1); }
    a.onActivityResult(110,android.app.Activity.RESULT_OK,data);
    paint.setStyle(Paint.Style.FILL);
    paint.setShader(new LinearGradient(40,0,520,540,0xff311744,0xff376bad,Shader.TileMode.CLAMP));
    canvas.drawPaint(paint);
    File second = new File(a.getCacheDir(),"wallpaper.png");
    try (var out = new FileOutputStream(second)) { icon.compress(Bitmap.CompressFormat.PNG,100,out); }
    a.onActivityResult(100,android.app.Activity.RESULT_OK,new android.content.Intent().setData(android.net.Uri.fromFile(second)));
    awaitFile(new File(a.getFilesDir(),"appearance/wall"));
    Assert.assertEquals(256,BitmapFactory.decodeFile(saved.getPath()).getWidth());
    draw(v,360,740,"personal");
    click(v,"Settings");
    var prefs = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog();
    Assert.assertEquals("Use custom wallpaper", prefs.getListView().getItemAtPosition(1).toString());
    prefs.dismiss();
    c.pause().stop().destroy();
  }

  void awaitFile(File f) throws Exception {
    for (int attempt = 0; attempt < 200 && !f.exists(); attempt++) {
      Thread.sleep(15);
      Shadows.shadowOf(android.os.Looper.getMainLooper()).idle();
    }
    Assert.assertTrue(f.toString(),f.isFile());
  }
  @Test
  public void populatedLibrary() throws Exception {
    var c = Robolectric.buildActivity(MainActivity.class);
    var a = c.get();
    a.setTheme(android.R.style.Theme_DeviceDefault);
    String[] names = {"Star Hopper", "Long title for an imported game", "Rings", "Hill Ride", "Velvet", "Dawn"};
    for (int i = 0; i < names.length; i++) {
      String id = "test.local." + i;
      File folder = new File(Games.appsRoot(a), id);
      File bundle = new File(folder, "game.apk");
      Assert.assertTrue(folder.mkdirs());
      Assert.assertTrue(bundle.createNewFile());
      Games.remember(bundle.getPath(), names[i], id);
      Bitmap icon = Bitmap.createBitmap(100,100, Bitmap.Config.ARGB_8888);
      Canvas canvas = new Canvas(icon);
      Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);
      paint.setColor(Color.HSVToColor(new float[]{i*55,0.76f,1f}));
      canvas.drawCircle(50,50,49,paint);
      paint.setColor(Color.WHITE);
      paint.setTextSize(48);
      paint.setTextAlign(Paint.Align.CENTER);
      canvas.drawText(names[i].substring(0,1),50,67,paint);
      try (var file = new FileOutputStream(new File(folder,"hvm-icon.png"))) {
        icon.compress(Bitmap.CompressFormat.PNG,100,file);
      }
    }
    a.getPreferences(0).edit().putLong("played.test.local.0",1).putLong("played.test.local.2",2).apply();
    c.setup();
    View v = a.findViewById(android.R.id.content);
    draw(v,360,740,"games");
    click(v,"Apps");
    draw(v,360,740,"all-games");
    Assert.assertNotNull(find(v,"Velvet"));
    click(v,"RECENT");
    draw(v,360,740,"played");
    Assert.assertNotNull(find(v,"Rings"));
    Assert.assertNull(find(v,"Velvet"));
    Assert.assertNull("Its dock is for Home only", shownOnly(v,"Import"));
    click(v,"⋮");
    var dialog = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog();
    Assert.assertTrue(dialog.isShowing());
    dialog.dismiss();
    a.onBackPressed();
    Assert.assertNotNull(shownOnly(v,"Import"));
    click(v,"Settings");
    var settings = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog();
    draw(settings.getWindow().getDecorView(),360,520,"home-settings");
    settings.dismiss();
    click(v,"Apps");
    click(v,"Lock");
    var lock = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog();
    draw(lock.getWindow().getDecorView(),360,310,"ring");
    lock.dismiss();
  }

  @Test
  public void screen() throws Exception {
    var c = Robolectric.buildActivity(MainActivity.class);
    var a = c.get();
    a.setTheme(android.R.style.Theme_DeviceDefault);
    c.setup();
    View v = a.findViewById(android.R.id.content);
    draw(v, 360, 740, "normal");
    click(v, "Apps");
    draw(v, 360, 740, "drawer");
    a.onBackPressed();
    click(v, "Recent");
    draw(v, 360, 740, "recent");
    a.onBackPressed();
    click(v, "Settings");
    var panel = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog();
    Assert.assertNotNull(panel);
    panel.getListView().setItemChecked(0, true);
    panel.getListView().performItemClick(null, 0, 0);
    Assert.assertFalse(a.getPreferences(0).getBoolean("clock", true));
    panel.dismiss();
    Assert.assertNull(shownOnly(v, "Open alarms"));
    draw(v, 360, 740, "no-clock");
    click(v, "Apps");
    click(v, "Lock");
    var dialog = org.robolectric.shadows.ShadowAlertDialog.getLatestAlertDialog();
    Assert.assertTrue(dialog.isShowing());
    click(dialog.getWindow().getDecorView(), "◎");
    Assert.assertFalse(dialog.isShowing());
  }

  void click(View group, String name) {
    View item = find(group, name);
    Assert.assertNotNull(name, item);
    while (!item.isClickable()) item = (View) item.getParent();
    item.performClick();
  }

  /** Null while it, or something around it, is hidden. */
  View shownOnly(View group, String name) {
    View item = find(group, name);
    for (View v = item; v != null; v = v.getParent() instanceof View ? (View) v.getParent() : null)
      if (v.getVisibility() != View.VISIBLE) return null;
    return item;
  }

  View find(View v, String name) {
    if (name.contentEquals(v.getContentDescription() == null ? "" : v.getContentDescription())) return v;
    if (v instanceof android.widget.TextView
        && ((android.widget.TextView) v).getText().toString().equals(name)) return v;
    if (v instanceof ViewGroup) {
      ViewGroup g = (ViewGroup) v;
      for (int i = 0; i < g.getChildCount(); i++) {
        View child = find(g.getChildAt(i), name);
        if (child != null) return child;
      }
    }
    return null;
  }

  @Test
  @Config(qualifiers = "w640dp-h320dp-land-mdpi")
  public void landscape() throws Exception {
    var c = Robolectric.buildActivity(MainActivity.class);
    var a = c.get();
    a.setTheme(android.R.style.Theme_DeviceDefault);
    c.setup();
    draw(a.findViewById(android.R.id.content), 640, 320, "wide");
  }

  void draw(View v, int w, int h, String name) throws Exception {
    Shadows.shadowOf(android.os.Looper.getMainLooper()).idleFor(java.time.Duration.ofMillis(300));
    v.forceLayout();
    v.measure(
        View.MeasureSpec.makeMeasureSpec(w, View.MeasureSpec.EXACTLY),
        View.MeasureSpec.makeMeasureSpec(h, View.MeasureSpec.EXACTLY));
    v.layout(0, 0, w, h);
    Bitmap b = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888);
    v.draw(new Canvas(b));
    try (var f = new FileOutputStream(System.getProperty("java.io.tmpdir") + "/" + name + ".png")) {
      b.compress(Bitmap.CompressFormat.PNG, 100, f);
    }
  }
}
