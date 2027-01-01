package hvm.screens;

import android.app.Activity;
import android.content.pm.ActivityInfo;
import android.content.res.Configuration;
import android.graphics.Point;
import android.os.Bundle;
import android.util.DisplayMetrics;
import android.view.Display;
import android.view.View;
import android.widget.LinearLayout;

/** A game that the manifest starts across and that turns the screen upright by itself. Built with Screens.java. */
public class Turn extends Activity {
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        DisplayMetrics m = getResources().getDisplayMetrics();
        int w = m.widthPixels, h = m.heightPixels;
        Screens.check(1, w > h && getResources().getConfiguration().orientation == Configuration.ORIENTATION_LANDSCAPE);
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_SENSOR);   // as the player holds the phone: nothing to turn
        Screens.check(2, getRequestedOrientation() == ActivityInfo.SCREEN_ORIENTATION_SENSOR && getResources().getDisplayMetrics().widthPixels == w);
        setRequestedOrientation(ActivityInfo.SCREEN_ORIENTATION_PORTRAIT);
        m = getResources().getDisplayMetrics();
        Display d = getWindowManager().getDefaultDisplay();
        Point size = new Point();
        d.getSize(size);
        Screens.check(3, m.widthPixels == h && m.heightPixels == w && d.getWidth() == h && d.getHeight() == w && size.x == h && size.y == w && d.getRotation() == 0);
        Screens.check(4, getRequestedOrientation() == ActivityInfo.SCREEN_ORIENTATION_PORTRAIT && getResources().getConfiguration().orientation == Configuration.ORIENTATION_PORTRAIT);
        LinearLayout all = new LinearLayout(this);
        all.setOrientation(LinearLayout.VERTICAL);
        for (int color : new int[] {Views.RED, Views.BLUE}) {
            View half = new View(this);
            half.setBackgroundColor(color);
            all.addView(half, new LinearLayout.LayoutParams(-1, 0, 1));
        }
        setContentView(all);
        Screens.check(0, true);
    }
}
