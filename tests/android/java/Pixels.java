package hvm.screens;

import android.app.Activity;
import android.graphics.Bitmap;
import android.os.Bundle;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;

/** Pictures that a game's native code draws without OpenGL: into a Bitmap, and straight on the screen (DexScreens.c). */
public class Pixels extends Activity implements SurfaceHolder.Callback {
    static native int paint(Bitmap picture);
    static native int show(Surface surface);

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        Bitmap b = Bitmap.createBitmap(8, 4, Bitmap.Config.ARGB_8888);
        b.eraseColor(0xFF020000);
        Screens.check(1, paint(b) == 2 * 32 + 800000 + 10000000);
        Screens.check(2, b.getPixel(0, 0) == 0xFF000000 && b.getPixel(7, 3) == 0xFF461E00);
        Bitmap small = Bitmap.createBitmap(4, 4, Bitmap.Config.RGB_565);
        small.eraseColor(0xFF000008);
        Screens.check(3, paint(small) == 16 + 400000 + 40000000);
        Screens.check(4, small.getPixel(0, 1) == 0xFFFF0000 && small.getPixel(1, 0) == 0xFF0000FF);
        b.recycle();
        Screens.check(5, paint(b) == -1);
        Screens.check(6, getResources().getAssets() != null && getResources().getAssets() == getAssets());
        SurfaceView view = new SurfaceView(this);
        view.getHolder().addCallback(this);
        setContentView(view);
    }

    @Override public void surfaceCreated(SurfaceHolder holder) {}
    @Override public void surfaceDestroyed(SurfaceHolder holder) {}
    @Override public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
        int wrong = show(holder.getSurface());
        if (wrong != 0) System.out.println("native window: step " + wrong);
        Screens.check(7, wrong == 0);
        Screens.check(0, true);
    }
}
