package libcore.icu;

import java.math.BigDecimal;
import java.math.BigInteger;
import java.math.RoundingMode;
import java.text.AttributedCharacterIterator;
import java.text.AttributedString;
import java.text.DecimalFormatSymbols;
import java.text.FieldPosition;
import java.text.Format;
import java.text.NumberFormat;
import java.text.ParsePosition;
import java.util.Currency;

/**
 * HydrogenVM's own, not Android's: what java.text.DecimalFormat asks the ICU library for. Patterns, rounding of the
 * shortest digits that name a double, grouping (a second size too), exponents, and where each part of the text stands.
 */
public final class NativeDecimalFormat implements Cloneable {
    private static final int MOST_DIGITS = 309;   // what ICU takes and says as a limit (the digits of the largest double); without one set, a BigDecimal has all of its own
    private static final int NO_LIMIT = Integer.MAX_VALUE;

    private DecimalFormatSymbols symbols;
    // Parts around the number: what the pattern says (a sign of money in it is filled in when written), or a text that was set.
    private String positivePrefix, positiveSuffix, negativePrefix, negativeSuffix;
    private int mostWhole, fewestWhole, mostFraction, fewestFraction, multiplier = 1, group, outerGroup, exponentDigits;
    private boolean grouped, pointAlways, exponent, exponentPlus, wholeOnly, bigDecimal;
    private RoundingMode rounding = RoundingMode.HALF_EVEN;

    public NativeDecimalFormat(String pattern, DecimalFormatSymbols symbols) {
        this.symbols = symbols;
        read(pattern, false);
    }

    /** For java.util.Formatter, which has no java.text in between. */
    public NativeDecimalFormat(String pattern, LocaleData data) { this(pattern, new DecimalFormatSymbols(data.locale)); }

    public void close() {}

    @Override public Object clone() {
        try {
            return super.clone();
        } catch (CloneNotSupportedException e) {
            throw new AssertionError(e);
        }
    }

    @Override public int hashCode() { return getPositivePrefix().hashCode(); }

    @Override public boolean equals(Object object) {
        if (!(object instanceof NativeDecimalFormat)) return false;
        final NativeDecimalFormat o = (NativeDecimalFormat) object;
        return o == this || o.toPattern().equals(toPattern()) && o.multiplier == multiplier && o.group == group && o.grouped == grouped
                && o.pointAlways == pointAlways && o.mostWhole == mostWhole && o.fewestWhole == fewestWhole
                && o.mostFraction == mostFraction && o.fewestFraction == fewestFraction
                && same(o.getPositivePrefix(), getPositivePrefix()) && same(o.getPositiveSuffix(), getPositiveSuffix())
                && same(o.getNegativePrefix(), getNegativePrefix()) && same(o.getNegativeSuffix(), getNegativeSuffix());
    }

    private static boolean same(String a, String b) { return a == null ? b == null : a.equals(b); }

    public void setDecimalFormatSymbols(DecimalFormatSymbols value) { symbols = value; }
    public void setDecimalFormatSymbols(LocaleData data) { symbols = new DecimalFormatSymbols(data.locale); }

    public void setCurrency(Currency currency) { symbols.setCurrency(currency); }

    // ---- patterns -------------------------------------------------------------------------------------------------

    public void applyPattern(String pattern) { read(pattern, false); }

    public void applyLocalizedPattern(String pattern) { read(pattern, true); }

    /** The pattern's own letter for one in the user's language. */
    private char plain(char c, boolean localized) {
        if (!localized) return c;
        if (c == symbols.getZeroDigit()) return '0';
        if (c == symbols.getGroupingSeparator()) return ',';
        if (c == symbols.getDecimalSeparator()) return '.';
        if (c == symbols.getDigit()) return '#';
        if (c == symbols.getPatternSeparator()) return ';';
        if (c == symbols.getPercent()) return '%';
        if (c == symbols.getPerMill()) return '\u2030';
        if (c == symbols.getMinusSign()) return '-';
        return c;
    }

    private static IllegalArgumentException wrong(String pattern) { return new IllegalArgumentException("syntax error: " + pattern); }

    /** Reads what stands around a number, from `at`; an unquoted letter of the pattern is kept behind a mark (0 and the letter). */
    private int around(String pattern, int at, boolean localized, boolean before, StringBuilder out) {
        boolean quoted = false;
        for (; at < pattern.length(); at++) {
            char c = pattern.charAt(at);
            if (c == '\'') {
                if (at + 1 < pattern.length() && pattern.charAt(at + 1) == '\'') {
                    out.append('\'');
                    at++;
                } else {
                    quoted = !quoted;
                }
                continue;
            }
            if (quoted) {
                out.append(c);
                continue;
            }
            c = plain(c, localized);
            if (c == ';') return at;
            if (c == '#' || c == '0' || c == ',' || c == '.') {
                if (before) return at;
                throw wrong(pattern);
            }
            if (c == '%' || c == '\u2030' || c == '-') {
                out.append('\0').append(c);
            } else if (c == '\u00a4') {
                final boolean two = at + 1 < pattern.length() && pattern.charAt(at + 1) == '\u00a4';
                out.append('\0').append(two ? '2' : '1');
                if (two) at++;
            } else {
                out.append(c);
            }
        }
        if (quoted) throw wrong(pattern);
        return at;
    }

    private void read(String pattern, boolean localized) {
        if (pattern == null) throw new NullPointerException();
        final StringBuilder prefix = new StringBuilder(), suffix = new StringBuilder();
        int at = around(pattern, 0, localized, true, prefix);
        // # , 0 . and E in this order: how many of each.
        int open = 0, zeros = 0, after = 0, zerosAfter = 0, openAfter = 0, lastComma = -1, commaBefore = -1, whole = 0;
        boolean point = false, power = false, plus = false;
        int powerDigits = 0;
        final int start = at;
        for (; at < pattern.length(); at++) {
            final char c = plain(pattern.charAt(at), localized);
            if (c == '#') {
                if (point) openAfter++;
                else if (zeros > 0) throw wrong(pattern);
                else { open++; whole++; }
            } else if (c >= '0' && c <= '9') {
                if (c != '0') throw wrong(pattern);   // rounding to a step is ICU's own
                if (point) {
                    if (openAfter > 0) throw wrong(pattern);
                    zerosAfter++;
                } else { zeros++; whole++; }
            } else if (c == ',') {
                if (point) throw wrong(pattern);
                commaBefore = lastComma;
                lastComma = whole;
            } else if (c == '.') {
                if (point) throw wrong(pattern);
                point = true;
            } else if (pattern.startsWith(localized ? symbols.getExponentSeparator() : "E", at) && at > start) {
                int p = at + (localized ? symbols.getExponentSeparator().length() : 1);
                if (p < pattern.length() && pattern.charAt(p) == '+') { plus = true; p++; }
                while (p < pattern.length() && plain(pattern.charAt(p), localized) == '0') { powerDigits++; p++; }
                if (powerDigits == 0 || zeros + open < 1) throw wrong(pattern);
                power = true;
                at = p;
                break;
            } else {
                break;
            }
        }
        if (at == start && at < pattern.length()) throw wrong(pattern);
        if (lastComma >= 0 && (lastComma == whole || power || commaBefore == lastComma)) throw wrong(pattern);
        final int numberEnd = at;
        at = around(pattern, at, localized, false, suffix);

        final StringBuilder minusPrefix = new StringBuilder(), minusSuffix = new StringBuilder();
        boolean own = false;
        if (at < pattern.length() && at + 1 < pattern.length()) {   // after ';'
            at = around(pattern, at + 1, localized, true, minusPrefix);
            while (at < pattern.length() && "#0,.".indexOf(plain(pattern.charAt(at), localized)) >= 0) at++;
            if (power && at < pattern.length() && pattern.startsWith(localized ? symbols.getExponentSeparator() : "E", at))
                at = Math.min(pattern.length(), at + numberEnd - pattern.indexOf(localized ? symbols.getExponentSeparator() : "E", start));
            at = around(pattern, at, localized, false, minusSuffix);
            if (at < pattern.length()) throw wrong(pattern);
            own = !(minusPrefix.toString().equals(prefix.toString()) && minusSuffix.toString().equals(suffix.toString()));
        }

        positivePrefix = prefix.toString();
        positiveSuffix = suffix.toString();
        negativePrefix = own ? minusPrefix.toString() : "\0-" + positivePrefix;
        negativeSuffix = own ? minusSuffix.toString() : positiveSuffix;
        exponent = power;
        exponentDigits = powerDigits;
        exponentPlus = plus;
        if (at == 0 || numberEnd == start) {   // nothing about the number
            mostWhole = NO_LIMIT; fewestWhole = 0; mostFraction = NO_LIMIT / 2; fewestFraction = 0;
        } else {
            // "#.#" is "0.#", ".#" is ".0", but "#.00" stays ".00", as in Java.
            fewestWhole = zeros + zerosAfter == 0 && point && whole > 0 ? 1 : zeros;
            if (point && whole == 0 && zerosAfter == 0 && openAfter > 0) { zerosAfter = 1; openAfter--; }
            mostWhole = power ? whole : NO_LIMIT;
            fewestFraction = zerosAfter;
            mostFraction = zerosAfter + openAfter;
        }
        grouped = lastComma >= 0;
        group = lastComma >= 0 ? whole - lastComma : 0;
        outerGroup = commaBefore >= 0 ? lastComma - commaBefore : 0;
        pointAlways = point && mostFraction == 0;
        multiplier = has('%') ? 100 : has('\u2030') ? 1000 : 1;
        if (has('1') || has('2')) {
            final Currency money = symbols.getCurrency();
            final int digits = money == null ? -1 : money.getDefaultFractionDigits();
            if (digits >= 0 && !"XXX".equals(money.getCurrencyCode())) fewestFraction = mostFraction = digits;
        }
    }

    private boolean has(char mark) {
        final String m = "\0" + mark;
        return positivePrefix.contains(m) || positiveSuffix.contains(m);
    }

    private String shown(String around) {
        if (around == null || around.indexOf('\0') < 0) return around;
        final StringBuilder out = new StringBuilder();
        for (int i = 0; i < around.length(); i++) {
            final char c = around.charAt(i);
            if (c != '\0') { out.append(c); continue; }
            switch (around.charAt(++i)) {
                case '%': out.append(symbols.getPercent()); break;
                case '-': out.append(symbols.getMinusSign()); break;
                case '1': out.append(symbols.getCurrencySymbol()); break;
                case '2': out.append(symbols.getInternationalCurrencySymbol()); break;
                default: out.append(symbols.getPerMill());
            }
        }
        return out.toString();
    }

    private void quoted(StringBuilder out, String around, boolean localized) {
        if (around == null) return;
        boolean open = false;
        for (int i = 0; i < around.length(); i++) {
            char c = around.charAt(i);
            final boolean mark = c == '\0';
            if (mark) c = around.charAt(++i);
            final boolean needs = !mark && "#0123456789,.;%\u2030-\u00a4".indexOf(c) >= 0;
            if (needs != open && (needs || mark || c != '\'')) { out.append('\''); open = needs; }
            if (mark && (c == '1' || c == '2')) out.append(c == '1' ? "\u00a4" : "\u00a4\u00a4");
            else if (!mark && c == '\'') out.append("''");
            else out.append(!mark || !localized ? c : c == '%' ? symbols.getPercent() : c == '-' ? symbols.getMinusSign() : symbols.getPerMill());
        }
        if (open) out.append('\'');
    }

    private String pattern(boolean localized) {
        final char zero = localized ? symbols.getZeroDigit() : '0', digit = localized ? symbols.getDigit() : '#',
                comma = localized ? symbols.getGroupingSeparator() : ',', point = localized ? symbols.getDecimalSeparator() : '.';
        final StringBuilder number = new StringBuilder();
        final int places = exponent ? Math.max(Math.min(mostWhole, 340), fewestWhole) : Math.max(grouped ? group + outerGroup : 0, fewestWhole) + 1;
        for (int left = places; left > 0; left--) {
            number.append(left > fewestWhole ? digit : zero);
            final int after = left - 1;
            if (grouped && group > 0 && after > 0 && (after == group || outerGroup > 0 && after > group && (after - group) % outerGroup == 0
                    || outerGroup == 0 && after % group == 0)) number.append(comma);
        }
        final int fraction = Math.min(mostFraction, 340);
        if (fraction > 0 || pointAlways) number.append(point);
        for (int i = 0; i < fraction; i++) number.append(i < fewestFraction ? zero : digit);
        if (exponent) {
            number.append(localized ? symbols.getExponentSeparator() : "E");
            if (exponentPlus) number.append('+');
            for (int i = 0; i < exponentDigits; i++) number.append(zero);
        }
        final StringBuilder out = new StringBuilder();
        quoted(out, positivePrefix, localized);
        out.append(number);
        quoted(out, positiveSuffix, localized);
        final boolean plainNegative = same(getNegativeSuffix(), getPositiveSuffix())
                && same(getNegativePrefix(), symbols.getMinusSign() + String.valueOf(getPositivePrefix()));
        if (!plainNegative) {
            out.append(localized ? symbols.getPatternSeparator() : ';');
            quoted(out, negativePrefix, localized);
            out.append(number);
            quoted(out, negativeSuffix, localized);
        }
        return out.toString();
    }

    public String toPattern() { return pattern(false); }

    public String toLocalizedPattern() { return pattern(true); }

    // ---- writing -------------------------------------------------------------------------------------------------

    /** The digits of a number (not its sign): value = 0.d1d2d3... times ten to the power `point`; no zeros at either end. */
    private static final class Digits {
        char[] digits;
        int count, point;

        /** From "123", "1.50", "1.2E-7"; a sign is left out. */
        Digits(String text) {
            digits = new char[text.length()];
            int i = 0;
            boolean fraction = false;
            for (; i < text.length(); i++) {
                final char c = text.charAt(i);
                if (c == 'E' || c == 'e') break;
                if (c == '.') { fraction = true; continue; }
                if (c < '0' || c > '9') continue;
                if (c == '0' && count == 0) { if (fraction) point--; continue; }
                digits[count++] = c;
                if (!fraction) point++;
            }
            if (i < text.length()) point += Integer.parseInt(text.charAt(i + 1) == '+' ? text.substring(i + 2) : text.substring(i + 1));
            trim();
        }

        private void trim() {
            while (count > 0 && digits[count - 1] == '0') count--;
            if (count == 0) point = 0;
        }

        /** Keeps `keep` digits. */
        void round(int keep, RoundingMode mode, boolean negative) {
            if (keep >= count) return;
            final int next = keep < 0 ? 0 : digits[keep] - '0';
            final boolean half = keep >= 0 && next == 5 && count == keep + 1, over = keep >= 0 && (next > 5 || next == 5 && !half);
            final boolean odd = keep > 0 && ((digits[keep - 1] - '0') & 1) == 1;
            final boolean up;
            if (mode == RoundingMode.UNNECESSARY) throw new ArithmeticException("rounding needed");
            if (mode == RoundingMode.UP) up = true;
            else if (mode == RoundingMode.DOWN) up = false;
            else if (mode == RoundingMode.CEILING) up = !negative;
            else if (mode == RoundingMode.FLOOR) up = negative;
            else if (mode == RoundingMode.HALF_UP) up = over || half;
            else if (mode == RoundingMode.HALF_DOWN) up = over;
            else up = over || half && odd;
            if (!up) {
                count = Math.max(keep, 0);
                trim();
                return;
            }
            if (keep <= 0) {   // one of the last place that is kept
                digits[0] = '1';
                count = 1;
                point += 1 - keep;
                return;
            }
            count = keep;
            int i = keep - 1;
            while (i >= 0 && digits[i] == '9') i--;
            if (i < 0) {
                digits[0] = '1';
                count = 1;
                point++;
            } else {
                digits[i]++;
                count = i + 1;
            }
            trim();
        }
    }

    private static final class Parts {
        int[] data = new int[24];
        int size;

        void add(int field, int start, int end) {
            if (start >= end) return;
            if (size + 3 > data.length) data = java.util.Arrays.copyOf(data, size * 2);
            data[size++] = field;
            data[size++] = start;
            data[size++] = end;
        }
    }

    // The order of NumberFormat's constants, then that of ICU's.
    private static final int INTEGER = 0, FRACTION = 1, POINT = 2, EXPONENT_SYMBOL = 3, EXPONENT_SIGN = 4, EXPONENT = 5, GROUPING = 6, CURRENCY = 7,
            PERCENT = 8, PERMILLE = 9, SIGN = 10;

    private static Format.Field field(int id) {
        switch (id) {
            case INTEGER: return NumberFormat.Field.INTEGER;
            case FRACTION: return NumberFormat.Field.FRACTION;
            case POINT: return NumberFormat.Field.DECIMAL_SEPARATOR;
            case EXPONENT_SYMBOL: return NumberFormat.Field.EXPONENT_SYMBOL;
            case EXPONENT_SIGN: return NumberFormat.Field.EXPONENT_SIGN;
            case EXPONENT: return NumberFormat.Field.EXPONENT;
            case GROUPING: return NumberFormat.Field.GROUPING_SEPARATOR;
            case CURRENCY: return NumberFormat.Field.CURRENCY;
            case PERCENT: return NumberFormat.Field.PERCENT;
            case PERMILLE: return NumberFormat.Field.PERMILLE;
            default: return NumberFormat.Field.SIGN;
        }
    }

    private void around(StringBuilder out, String around, Parts parts) {
        if (around == null) return;
        if (parts == null) {
            out.append(shown(around));
            return;
        }
        for (int i = 0; i < around.length(); i++) {
            final char c = around.charAt(i);
            if (c != '\0') { out.append(c); continue; }
            final char mark = around.charAt(++i);
            final int start = out.length();
            out.append(shown("\0" + mark));
            parts.add(mark == '%' ? PERCENT : mark == '-' ? SIGN : mark == '\u2030' ? PERMILLE : CURRENCY, start, out.length());
        }
    }

    private StringBuilder write(Digits d, boolean negative, Parts parts) {
        final StringBuilder out = new StringBuilder();
        if (d != null && multiplier != 1 && d.count > 0) {
            final int m = Math.abs(multiplier);
            if (multiplier < 0) negative = !negative;
            if (m == 10 || m == 100 || m == 1000) d.point += m == 10 ? 1 : m == 100 ? 2 : 3;
            else d = new Digits(new BigDecimal("0." + new String(d.digits, 0, d.count) + "E" + d.point).multiply(BigDecimal.valueOf(m)).toString());
        }
        int power = 0, fewest = fewestWhole;
        if (d != null && !exponent) d.round(mostFraction > 400 ? d.count : d.point + mostFraction, rounding, negative);
        around(out, negative ? negativePrefix : positivePrefix, parts);
        if (d == null) {
            final int start = out.length();
            out.append(symbols.getInfinity());
            if (parts != null) parts.add(INTEGER, start, out.length());
        } else {
            final char zero = symbols.getZeroDigit();
            if (exponent) {
                final boolean steps = mostWhole > 1 && mostWhole > fewestWhole;
                for (int round = 0; round < 2; round++) {   // rounding up may make a digit more
                    if (d.count == 0) { power = 0; break; }
                    if (steps) {
                        power = floor(d.point - 1, mostWhole) * mostWhole;
                        fewest = 1;
                    } else {
                        power = d.point - (fewestWhole > 0 || fewestFraction > 0 ? fewestWhole : 1);
                    }
                    if (round == 0) d.round(steps ? fewestWhole + mostFraction : Math.max(fewestWhole, fewestFraction + mostFraction > 0 ? fewestWhole : 1) + mostFraction, rounding, negative);
                }
                d.point -= power;
                if (d.count == 0) d.point = 0;
            }
            final int start = out.length(), whole = Math.max(d.point, 0);
            final boolean fraction = d.count > d.point && d.count > 0 || fewestFraction > 0;
            int places = Math.max(whole, fewest);
            if (!exponent && places > mostWhole) places = mostWhole;
            if (places == 0 && !fraction) places = 1;
            int groupStart = parts == null ? 0 : parts.size;
            for (int left = places; left > 0; left--) {
                final int at = d.point - left;
                out.append((char) (zero + (at >= 0 && at < d.count && (exponent || mostWhole > 0) ? d.digits[at] - '0' : 0)));
                final int after = left - 1;
                if (grouped && !exponent && group > 0 && after > 0 && (outerGroup > 0 ? after == group || after > group && (after - group) % outerGroup == 0 : after % group == 0)) {
                    if (parts != null) parts.add(GROUPING, out.length(), out.length() + 1);
                    out.append(symbols.getGroupingSeparator());
                }
            }
            if (parts != null) parts.add(INTEGER, start, out.length());
            if (fraction || pointAlways) {
                if (parts != null) parts.add(POINT, out.length(), out.length() + 1);
                out.append(has('1') || has('2') ? symbols.getMonetaryDecimalSeparator() : symbols.getDecimalSeparator());
            }
            final int from = out.length();
            for (int i = 0; i < fewestFraction || d.count > 0 && d.point + i < d.count; i++) {
                final int at = d.point + i;
                out.append((char) (zero + (at >= 0 && at < d.count && (exponent || mostWhole > 0) ? d.digits[at] - '0' : 0)));
            }
            if (parts != null) parts.add(FRACTION, from, out.length());
            if (exponent) {
                int s = out.length();
                out.append(symbols.getExponentSeparator());
                if (parts != null) parts.add(EXPONENT_SYMBOL, s, out.length());
                if (power < 0 || exponentPlus) {
                    if (parts != null) parts.add(EXPONENT_SIGN, out.length(), out.length() + 1);
                    out.append(power < 0 ? symbols.getMinusSign() : '+');
                }
                s = out.length();
                final String digits = Integer.toString(Math.abs(power));
                for (int i = digits.length(); i < exponentDigits; i++) out.append(zero);
                for (int i = 0; i < digits.length(); i++) out.append((char) (digits.charAt(i) - '0' + zero));
                if (parts != null) parts.add(EXPONENT, s, out.length());
            }
        }
        around(out, negative ? negativeSuffix : positiveSuffix, parts);
        return out;
    }

    private static int floor(int a, int b) { return a >= 0 ? a / b : -((b - 1 - a) / b); }

    private char[] written(StringBuilder out, Parts parts, FieldPosition position) {
        if (parts != null) {
            final Format.Field wanted = position.getFieldAttribute();
            final int id = position.getField();
            for (int i = 0; i < parts.size; i += 3) {
                if (id == 0 || id == 1 ? parts.data[i] != id : wanted == null || !wanted.equals(field(parts.data[i]))) continue;
                position.setBeginIndex(parts.data[i + 1]);
                position.setEndIndex(parts.data[i + 2]);
                break;
            }
        }
        final char[] text = new char[out.length()];
        out.getChars(0, text.length, text, 0);
        return text;
    }

    private static Parts partsFor(FieldPosition f) { return f == null || f.getField() == -1 && f.getFieldAttribute() == null ? null : new Parts(); }

    private StringBuilder writeDouble(double v, Parts parts) {
        if (v != v) return new StringBuilder(symbols.getNaN());
        final boolean negative = v < 0 || v == 0 && 1 / v < 0;
        return write(v == Double.POSITIVE_INFINITY || v == Double.NEGATIVE_INFINITY ? null : new Digits(Double.toString(v)), negative, parts);
    }

    public char[] formatBigDecimal(BigDecimal value, FieldPosition field) {
        final Parts parts = partsFor(field);
        return written(write(new Digits(value.toString()), value.signum() < 0, parts), parts, field);
    }

    public char[] formatBigInteger(BigInteger value, FieldPosition field) {
        final Parts parts = partsFor(field);
        return written(write(new Digits(value.toString()), value.signum() < 0, parts), parts, field);
    }

    public char[] formatLong(long value, FieldPosition field) {
        final Parts parts = partsFor(field);
        return written(write(new Digits(Long.toString(value)), value < 0, parts), parts, field);
    }

    public char[] formatDouble(double value, FieldPosition field) {
        final Parts parts = partsFor(field);
        return written(writeDouble(value, parts), parts, field);
    }

    public AttributedCharacterIterator formatToCharacterIterator(Object object) {
        if (!(object instanceof Number)) throw new IllegalArgumentException();
        final Number number = (Number) object;
        final Parts parts = new Parts();
        final StringBuilder text;
        if (number instanceof BigInteger) text = write(new Digits(number.toString()), ((BigInteger) number).signum() < 0, parts);
        else if (number instanceof BigDecimal) text = write(new Digits(number.toString()), ((BigDecimal) number).signum() < 0, parts);
        else if (number instanceof Double || number instanceof Float) text = writeDouble(number.doubleValue(), parts);
        else text = write(new Digits(Long.toString(number.longValue())), number.longValue() < 0, parts);
        final AttributedString as = new AttributedString(text.toString());
        for (int i = 0; i < parts.size; i += 3) {
            final Format.Field f = field(parts.data[i]);
            as.addAttribute(f, f, parts.data[i + 1], parts.data[i + 2]);
        }
        return as.getIterator();
    }

    // ---- reading -------------------------------------------------------------------------------------------------

    public Number parse(String text, ParsePosition position) {
        final int start = position.getIndex();
        if (start < 0 || start > text.length()) return null;
        if (text.startsWith(symbols.getNaN(), start)) {
            position.setIndex(start + symbols.getNaN().length());
            return Double.valueOf(Double.NaN);
        }
        final String plus = or(getPositivePrefix()), minus = or(getNegativePrefix());
        boolean positive = text.startsWith(plus, start), negative = text.startsWith(minus, start);
        if (positive && negative) {
            if (plus.length() > minus.length()) negative = false;
            else if (plus.length() < minus.length()) positive = false;
        }
        if (!positive && !negative) return failed(position, start);
        int at = start + (positive ? plus : minus).length();
        final StringBuilder number = new StringBuilder();
        boolean infinite = false;
        if (text.startsWith(symbols.getInfinity(), at)) {
            infinite = true;
            at += symbols.getInfinity().length();
        } else {
            final char zero = symbols.getZeroDigit(), point = has('1') || has('2') ? symbols.getMonetaryDecimalSeparator() : symbols.getDecimalSeparator();
            boolean pointSeen = false, any = false;
            int backup = -1;
            for (; at < text.length(); at++) {
                final char c = text.charAt(at);
                int digit = c - zero;
                if (digit < 0 || digit > 9) digit = Character.digit(c, 10);
                if (digit >= 0) {
                    number.append((char) ('0' + digit));
                    any = true;
                    backup = -1;
                } else if (!pointSeen && !wholeOnly && c == point) {
                    number.append('.');
                    pointSeen = true;
                    backup = -1;
                } else if (!pointSeen && grouped && c == symbols.getGroupingSeparator() && backup < 0) {
                    backup = at;   // counts only with a digit after it
                } else {
                    final String e = symbols.getExponentSeparator();
                    if (any && text.regionMatches(true, at, e, 0, e.length())) {
                        int p = at + e.length();
                        final boolean down = p < text.length() && text.charAt(p) == symbols.getMinusSign();
                        if (down || p < text.length() && text.charAt(p) == '+') p++;
                        final int from = p;
                        final StringBuilder power = new StringBuilder();
                        while (p < text.length() && Character.digit(text.charAt(p), 10) >= 0) power.append(Character.digit(text.charAt(p++), 10));
                        if (p > from) {
                            number.append('E').append(down ? "-" : "").append(power.length() > 9 ? "999999999" : power);
                            at = p;
                        }
                    }
                    break;
                }
            }
            if (backup >= 0) at = backup;
            if (!any) return failed(position, at);
        }
        final String plusAfter = or(getPositiveSuffix()), minusAfter = or(getNegativeSuffix());
        positive &= text.startsWith(plusAfter, at);
        negative &= text.startsWith(minusAfter, at);
        if (positive && negative) {
            if (plusAfter.length() > minusAfter.length()) negative = false;
            else if (plusAfter.length() < minusAfter.length()) positive = false;
        }
        if (positive == negative) return failed(position, at);
        at += (positive ? plusAfter : minusAfter).length();
        position.setIndex(at);
        if (infinite) return Double.valueOf(negative ? Double.NEGATIVE_INFINITY : Double.POSITIVE_INFINITY);

        final String digits = number.toString();
        if (!bigDecimal && multiplier == 1 && digits.length() < 19 && digits.indexOf('.') < 0 && digits.indexOf('E') < 0) {
            final long value = Long.parseLong(digits);
            return negative && value == 0 ? (Number) Double.valueOf(-0.0) : (Number) Long.valueOf(negative ? -value : value);
        }
        final int e = digits.indexOf('E');
        if (e >= 0 && digits.length() - e > 6) {   // far outside of what a double holds
            final boolean small = digits.charAt(e + 1) == '-';
            return Double.valueOf(small ? 0 : negative ? Double.NEGATIVE_INFINITY : Double.POSITIVE_INFINITY);
        }
        BigDecimal value = new BigDecimal(digits.startsWith(".") ? "0" + digits : digits.replace(".E", "E"));
        if (negative) value = value.negate();
        if (multiplier != 1 && multiplier != 0) value = value.divide(BigDecimal.valueOf(multiplier), Math.max(value.scale(), 0) + 20, RoundingMode.HALF_EVEN).stripTrailingZeros();
        if (bigDecimal) return value;
        if (value.signum() == 0) return negative ? (Number) Double.valueOf(-0.0) : (Number) Long.valueOf(0);
        final double wide = value.doubleValue();
        if (Math.abs(wide) < 9.3e18 && value.stripTrailingZeros().scale() <= 0) {
            final BigInteger whole = value.toBigInteger();
            if (whole.bitLength() < 64) return Long.valueOf(whole.longValue());
        }
        return Double.valueOf(wide);
    }

    private static String or(String text) { return text == null ? "" : text; }

    private static Number failed(ParsePosition position, int at) {
        position.setErrorIndex(at);
        return null;
    }

    // ---- settings ------------------------------------------------------------------------------------------------

    public int getMaximumFractionDigits() { return mostFraction; }
    public int getMaximumIntegerDigits() { return Math.min(mostWhole, MOST_DIGITS); }
    public int getMinimumFractionDigits() { return fewestFraction; }
    public int getMinimumIntegerDigits() { return fewestWhole; }
    public int getGroupingSize() { return group; }
    public int getMultiplier() { return multiplier; }
    public String getNegativePrefix() { return shown(negativePrefix); }
    public String getNegativeSuffix() { return shown(negativeSuffix); }
    public String getPositivePrefix() { return shown(positivePrefix); }
    public String getPositiveSuffix() { return shown(positiveSuffix); }
    public boolean isDecimalSeparatorAlwaysShown() { return pointAlways; }
    public boolean isParseBigDecimal() { return bigDecimal; }
    public boolean isParseIntegerOnly() { return wholeOnly; }
    public boolean isGroupingUsed() { return grouped; }

    public void setDecimalSeparatorAlwaysShown(boolean value) { pointAlways = value; }
    public void setGroupingSize(int value) { group = value; }
    public void setGroupingUsed(boolean value) { grouped = value; }
    public void setMaximumFractionDigits(int value) { mostFraction = value; fewestFraction = Math.min(fewestFraction, value); }
    public void setMaximumIntegerDigits(int value) { mostWhole = value >= MOST_DIGITS ? NO_LIMIT : Math.max(0, value); fewestWhole = Math.min(fewestWhole, mostWhole); }
    public void setMinimumFractionDigits(int value) { fewestFraction = value; mostFraction = Math.max(mostFraction, value); }
    public void setMinimumIntegerDigits(int value) { fewestWhole = Math.max(0, Math.min(value, MOST_DIGITS)); mostWhole = Math.max(mostWhole, fewestWhole); }
    public void setMultiplier(int value) { multiplier = value; }
    public void setNegativePrefix(String value) { negativePrefix = value; }
    public void setNegativeSuffix(String value) { negativeSuffix = value; }
    public void setPositivePrefix(String value) { positivePrefix = value; }
    public void setPositiveSuffix(String value) { positiveSuffix = value; }
    public void setParseBigDecimal(boolean value) { bigDecimal = value; }
    public void setParseIntegerOnly(boolean value) { wholeOnly = value; }
    public void setRoundingMode(RoundingMode mode, double step) { rounding = mode; }
}
