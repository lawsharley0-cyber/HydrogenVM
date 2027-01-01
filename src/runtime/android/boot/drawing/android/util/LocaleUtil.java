package android.util;

import java.util.Locale;

/** HydrogenVM: which languages are written from right to left. Android asks ICU. */
public class LocaleUtil {
    public static final int TEXT_LAYOUT_DIRECTION_LTR_DO_NOT_USE = 0;
    public static final int TEXT_LAYOUT_DIRECTION_RTL_DO_NOT_USE = 1;

    public static int getLayoutDirectionFromLocale(Locale locale) {
        final String language = locale == null ? "" : locale.getLanguage();
        return !language.isEmpty() && " ar fa he iw ur yi ji ps sd ug dv ckb ".contains(" " + language + " ") ? 1 : 0;
    }
}
