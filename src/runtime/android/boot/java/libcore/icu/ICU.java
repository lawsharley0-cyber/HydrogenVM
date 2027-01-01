package libcore.icu;

import java.util.Locale;

/**
 * HydrogenVM's own, not Android's: what java.util.Currency and java.text ask the ICU library for, from a short list of
 * currencies and languages. A currency that isn't here is refused, as an unknown code is on a phone.
 */
public final class ICU {
    /** Country, code, sign in that country, digits after the point. */
    private static final String[] ALL = {
        "US", "USD", "$", "2", "CA", "CAD", "$", "2", "AU", "AUD", "$", "2", "NZ", "NZD", "$", "2", "MX", "MXN", "$", "2",
        "GB", "GBP", "\u00a3", "2", "DE", "EUR", "\u20ac", "2", "FR", "EUR", "\u20ac", "2", "ES", "EUR", "\u20ac", "2",
        "IT", "EUR", "\u20ac", "2", "NL", "EUR", "\u20ac", "2", "AT", "EUR", "\u20ac", "2", "BE", "EUR", "\u20ac", "2",
        "IE", "EUR", "\u20ac", "2", "PT", "EUR", "\u20ac", "2", "FI", "EUR", "\u20ac", "2", "GR", "EUR", "\u20ac", "2",
        "JP", "JPY", "\uffe5", "0", "CN", "CNY", "\uffe5", "2", "KR", "KRW", "\u20a9", "0", "IN", "INR", "\u20b9", "2",
        "BR", "BRL", "R$", "2", "RU", "RUB", "\u0440\u0443\u0431.", "2", "CH", "CHF", "CHF", "2", "SE", "SEK", "kr", "2",
        "NO", "NOK", "kr", "2", "DK", "DKK", "kr", "2", "PL", "PLN", "z\u0142", "2", "CZ", "CZK", "K\u010d", "2",
        "TR", "TRY", "TL", "2", "IL", "ILS", "\u20aa", "2", "ZA", "ZAR", "R", "2", "SG", "SGD", "$", "2", "HK", "HKD", "$", "2",
        "TW", "TWD", "NT$", "2", "TH", "THB", "\u0e3f", "2", "ID", "IDR", "Rp", "0", "VN", "VND", "\u20ab", "0",
        "AE", "AED", "AED", "2", "AR", "ARS", "$", "2", "BG", "BGN", "BGN", "2", "BO", "BOB", "BOB", "2", "CL", "CLP", "$", "0", "CO", "COP", "$", "2",
        "CR", "CRC", "CRC", "2", "CY", "EUR", "\u20ac", "2", "EE", "EUR", "\u20ac", "2", "EG", "EGP", "EGP", "2", "HR", "HRK", "kn", "2", "HU", "HUF", "Ft", "2",
        "IS", "ISK", "kr", "0", "KW", "KWD", "KWD", "3", "LT", "LTL", "Lt", "2", "LU", "EUR", "\u20ac", "2", "LV", "LVL", "Ls", "2", "MA", "MAD", "MAD", "2",
        "MO", "MOP", "MOP", "2", "MT", "EUR", "\u20ac", "2", "MY", "MYR", "RM", "2", "PE", "PEN", "PEN", "2", "PH", "PHP", "\u20b1", "2", "PK", "PKR", "PKR", "2",
        "RO", "RON", "RON", "2", "RS", "RSD", "RSD", "2", "SA", "SAR", "SAR", "2", "SI", "EUR", "\u20ac", "2", "SK", "EUR", "\u20ac", "2", "TN", "TND", "TND", "3",
        "UA", "UAH", "\u20b4", "2", "UY", "UYU", "$", "2", "VE", "VEF", "VEF", "2",
    };

    private ICU() {}

    private static int find(int column, String value) {
        for (int i = 0; i < ALL.length; i += 4) if (ALL[i + column].equals(value)) return i;
        return -1;
    }

    /** The sign where that is the country's own money, the code elsewhere, null for a currency that isn't known. */
    public static String getCurrencySymbol(String locale, String code) {
        if (code.equals("XXX")) return "\u00a4";   // no currency: what java.text says for a language without a country
        final int at = find(0, locale.length() >= 5 ? locale.substring(3, 5) : "");
        if (at >= 0 && ALL[at + 1].equals(code)) return ALL[at + 2];
        return find(1, code) >= 0 ? code : null;
    }

    public static String getCurrencyCode(String country) {
        final int at = find(0, country);
        return at < 0 ? null : ALL[at + 1];
    }

    public static String getCurrencyDisplayName(String locale, String code) { return code; }

    public static int getCurrencyFractionDigits(String code) {
        if (code.equals("XXX")) return -1;
        final int at = find(1, code);
        return at < 0 ? 0 : Integer.parseInt(ALL[at + 3]);
    }

    public static String[] getAvailableCurrencyCodes() {
        final java.util.TreeSet<String> codes = new java.util.TreeSet<String>();
        for (int i = 1; i < ALL.length; i += 4) codes.add(ALL[i]);
        return codes.toArray(new String[codes.size()]);
    }

    private static Locale[] locales() { return LocaleData.known(); }

    public static Locale[] getAvailableLocales() { return locales(); }
    public static Locale[] getAvailableCalendarLocales() { return locales(); }
    public static Locale[] getAvailableDateFormatLocales() { return locales(); }
    public static Locale[] getAvailableDateFormatSymbolsLocales() { return locales(); }
    public static Locale[] getAvailableDecimalFormatSymbolsLocales() { return locales(); }
    public static Locale[] getAvailableNumberFormatLocales() { return locales(); }
}
