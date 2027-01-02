package android.hardware.display;

import android.os.Handler;
import android.view.Display;
import android.view.WindowManagerImpl;

/** The phone's one screen. */
public final class DisplayManager {
    public static final String DISPLAY_CATEGORY_PRESENTATION = "android.hardware.display.category.PRESENTATION";
    public interface DisplayListener {
        void onDisplayAdded(int id);
        void onDisplayRemoved(int id);
        void onDisplayChanged(int id);
    }
    public Display getDisplay(int id) { return id == Display.DEFAULT_DISPLAY ? WindowManagerImpl.getDefault().getDefaultDisplay() : null; }
    public Display[] getDisplays() { return new Display[] { getDisplay(Display.DEFAULT_DISPLAY) }; }
    public Display[] getDisplays(String category) { return category == null ? getDisplays() : new Display[0]; }
    public void registerDisplayListener(DisplayListener listener, Handler handler) {}
    public void unregisterDisplayListener(DisplayListener listener) {}
}
