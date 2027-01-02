package libcore.icu;

import java.text.CollationKey;
import java.text.Normalizer;
import java.text.ParseException;
import java.util.Locale;

/**
 * HydrogenVM: Android asks ICU how to put texts in order. This does the usual order in Java: signs, digits, then letters
 * by alphabet, with accents and capitals only told apart when all else is equal; and the letters that Spanish, Swedish,
 * Finnish, Danish and Norwegian put in another place. Without rules of a program's own.
 */
public final class RuleBasedCollatorICU implements Cloneable {
    // Values from the native UColAttributeValue enum.
    public static final int VALUE_PRIMARY = 0;
    public static final int VALUE_SECONDARY = 1;
    public static final int VALUE_TERTIARY = 2;
    public static final int VALUE_IDENTICAL = 15;
    public static final int VALUE_OFF = 16;
    public static final int VALUE_ON = 17;

    // Values from the UColAttribute enum.
    public static final int DECOMPOSITION_MODE = 4;
    public static final int STRENGTH = 5;

    private static final String SIGNS = "\t\n\u000b\f\r\u0085\u2028\u2029 \u00a0_\u2010-\u2013\u2014,;:!\u00a1?\u00bf.\u2026\u00b7'\u2018\u2019\"\u201c\u201d\u00ab\u00bb()[]{}\u00a7\u00b6@*/\\&#%`\u00b4^\u00a8~\u00b0\u00a9\u00ae+\u00b1\u00f7\u00d7<=>\u00ac|\u00a4\u00a2$\u00a3\u00a5\u20ac";
    private static final String FAR_LETTERS = "\u00f8o\u0111d\u0142l\u0127h\u0167t\u00f0d";   // a letter, and the one it is a kind of
    private static final int ACCENT = 0x20, PLAIN = 0x05;

    private final String language;
    private int strength = VALUE_TERTIARY, decomposition = VALUE_OFF;

    public RuleBasedCollatorICU(String rules) throws ParseException {
        throw new ParseException("HydrogenVM's Collator takes no rules", 0);
    }

    public RuleBasedCollatorICU(Locale locale) {
        language = locale.getLanguage();
    }

    @Override public Object clone() {
        try {
            return super.clone();
        } catch (CloneNotSupportedException e) {
            throw new AssertionError(e);
        }
    }

    public int compare(String source, String target) {
        return source.equals(target) ? 0 : Integer.signum(getCollationKey(source).compareTo(getCollationKey(target)));
    }

    public int getDecomposition() {
        return decomposition;
    }

    public void setDecomposition(int mode) {
        decomposition = mode;
    }

    public int getStrength() {
        return strength;
    }

    public void setStrength(int strength) {
        this.strength = strength;
    }

    /** What is one letter here, and where it goes: after the letter in the result, by the last digit. */
    private int ownLetter(char c) {
        if (language.equals("es")) return c == '\u00f1' ? 'n' << 4 | 1 : 0;
        if (language.equals("sv") || language.equals("fi")) return c == '\u00e5' ? 'z' << 4 | 1 : c == '\u00e4' || c == '\u00e6' ? 'z' << 4 | 2 : c == '\u00f6' || c == '\u00f8' ? 'z' << 4 | 3 : 0;
        if (language.equals("da") || language.equals("nb") || language.equals("no") || language.equals("nn")) return c == '\u00e6' || c == '\u00e4' ? 'z' << 4 | 1 : c == '\u00f8' || c == '\u00f6' ? 'z' << 4 | 2 : c == '\u00e5' ? 'z' << 4 | 3 : 0;
        return 0;
    }

    private static final class Key {
        byte[] bytes = new byte[32];
        int size;

        void add(int value) {
            if (size == bytes.length) {
                byte[] more = new byte[size * 2];
                System.arraycopy(bytes, 0, more, 0, size);
                bytes = more;
            }
            bytes[size++] = (byte) value;
        }
    }

    private static boolean isAccent(int c) {
        return c >= 0x300 && (Character.getType(c) == Character.NON_SPACING_MARK || Character.getType(c) == Character.ENCLOSING_MARK);
    }

    /** No byte of a key is 0 but the last one, and 1 parts its levels. */
    private static void addBase(Key first, int place, int after) {
        first.add(2 + place / (253 * 253));
        first.add(2 + place / 253 % 253);
        first.add(2 + place % 253);
        if (after != 0) first.add(0xF0 + after);   // behind all that start with the same letter
    }

    private void add(Key first, Key second, Key third, int c) {
        if (isAccent(c)) {
            second.add(ACCENT + (c & 0xFF) % 0xD0);
            third.add(PLAIN);
            return;
        }
        int type = Character.getType(c);
        if (c == 0 || type == Character.FORMAT || type == Character.CONTROL && SIGNS.indexOf(c) < 0) return;   // not in the order at all
        int small = Character.toLowerCase(c), capital = small == c ? PLAIN : PLAIN + 8;
        int near = small < 0x10000 ? FAR_LETTERS.indexOf(small) : -1;
        boolean far = near >= 0 && near % 2 == 0;
        if (far) small = FAR_LETTERS.charAt(near + 1);
        int sign = SIGNS.indexOf(small);
        int place = sign >= 0 ? sign : Character.isDigit(small) ? 0x200 + Character.digit(small, 10) : Character.isLetter(small) ? 0x400 + small : 0x400 + 0x110000 + small;
        if (place >= 0x400 + 0x110000) place = 0x100 + (small & 0xFF);   // other signs before the digits
        addBase(first, place, 0);
        second.add(PLAIN);
        third.add(capital);
        if (far) {
            second.add(ACCENT + 0xD5);
            third.add(PLAIN);
        }
    }

    private void addText(Key first, Key second, Key third, String text) {
        for (int i = 0; i < text.length(); i += Character.charCount(text.codePointAt(i))) add(first, second, third, text.codePointAt(i));
    }

    public CollationKey getCollationKey(String source) {
        if (source == null) {
            return null;
        }
        Key first = new Key(), second = new Key(), third = new Key();
        String text = source;
        if (decomposition == VALUE_ON) {
            text = Normalizer.normalize(source, Normalizer.Form.NFC);   // accents in one order
        }
        for (int i = 0; i < text.length(); ) {
            int c = text.codePointAt(i);
            i += Character.charCount(c);
            if (c < 0xC0) {
                add(first, second, third, c);
                continue;
            }
            char small = c < 0x10000 ? Character.toLowerCase((char) c) : 0;
            int own = ownLetter(small);
            if (own != 0) {
                addBase(first, 0x400 + (own >> 4), own & 15);
                second.add(PLAIN);
                third.add(small == c ? PLAIN : PLAIN + 8);
            } else if (small == '\u00df') {
                addText(first, second, third, "ss");
                third.add(PLAIN + 4);
            } else if (small == '\u00e6' || small == '\u0153') {
                addText(first, second, third, small == c ? small == '\u00e6' ? "ae" : "oe" : small == '\u00e6' ? "AE" : "OE");
                third.add(PLAIN + 4);
            } else {
                addText(first, second, third, Normalizer.normalize(new String(Character.toChars(c)), Normalizer.Form.NFD));
            }
        }
        if (strength >= VALUE_SECONDARY) {
            first.add(1);
            for (int i = 0; i < second.size; ++i) first.add(second.bytes[i]);
        }
        if (strength >= VALUE_TERTIARY) {
            first.add(1);
            for (int i = 0; i < third.size; ++i) first.add(third.bytes[i]);
        }
        if (strength == VALUE_IDENTICAL) {
            first.add(1);
            for (int i = 0; i < text.length(); ++i) {
                int c = text.charAt(i);
                first.add(2 + c / (253 * 253));
                first.add(2 + c / 253 % 253);
                first.add(2 + c % 253);
            }
        }
        first.add(0);
        byte[] bytes = new byte[first.size];
        System.arraycopy(first.bytes, 0, bytes, 0, first.size);
        return new CollationKeyICU(source, bytes);
    }

    public String getRules() {
        return "";
    }

    @Override public int hashCode() {
        return 42; // No-one uses RuleBasedCollatorICU as a hash key.
    }

    @Override public boolean equals(Object object) {
        if (object == this) {
            return true;
        }
        if (!(object instanceof RuleBasedCollatorICU)) {
            return false;
        }
        RuleBasedCollatorICU rhs = (RuleBasedCollatorICU) object;
        return language.equals(rhs.language) && strength == rhs.strength && decomposition == rhs.decomposition;
    }
}
