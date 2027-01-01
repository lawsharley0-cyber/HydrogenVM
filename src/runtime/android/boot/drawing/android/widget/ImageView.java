package android.widget;

/** Only what belongs to it: the view itself is the host's (ViewDrawing.cpp). The names and numbers are Android's. */
public class ImageView {
    public enum ScaleType {
        MATRIX(0), FIT_XY(1), FIT_START(2), FIT_CENTER(3), FIT_END(4), CENTER(5), CENTER_CROP(6), CENTER_INSIDE(7);

        ScaleType(int ni) { nativeInt = ni; }
        final int nativeInt;
    }
}
