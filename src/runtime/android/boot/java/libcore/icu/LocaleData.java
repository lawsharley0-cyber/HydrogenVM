package libcore.icu;

import java.util.Locale;

/** HydrogenVM's own, not Android's: the two things that java.util.Currency asks a country for. */
public final class LocaleData {
    public String internationalCurrencySymbol, currencySymbol;

    public static LocaleData get(Locale locale) {
        final LocaleData data = new LocaleData();
        final String code = ICU.getCurrencyCode(locale.getCountry());
        data.internationalCurrencySymbol = code == null ? "" : code;
        data.currencySymbol = code == null ? "" : ICU.getCurrencySymbol(locale.toString(), code);
        return data;
    }
}
