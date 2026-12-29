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
  public void screen() throws Exception {
    var c = Robolectric.buildActivity(MainActivity.class);
    var a = c.get();
    a.setTheme(android.R.style.Theme_DeviceDefault);
    c.setup();
    View v = a.findViewById(android.R.id.content);
    draw(v, 360, 740, "normal");
    click(v, "Apps");
    draw(v, 360, 740, "drawer");
    click(v, "Home");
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
    draw(v, 360, 740, "no-clock");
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

  View find(View v, String name) {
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
