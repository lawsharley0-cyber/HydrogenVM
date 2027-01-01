package android.emoji;

import android.graphics.Bitmap;

/** HydrogenVM: a phone without a carrier's own emoji pictures, as Android allows. Layout asks for them. */
public abstract class EmojiFactory {
    public static EmojiFactory newAvailableInstance() { return null; }
    public abstract Bitmap getBitmapFromAndroidPua(int pua);
    public abstract int getMinimumAndroidPua();
    public abstract int getMaximumAndroidPua();
}
