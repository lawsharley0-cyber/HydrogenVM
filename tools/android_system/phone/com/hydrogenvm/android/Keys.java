package com.hydrogenvm.android;

import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import java.util.ArrayList;
import java.util.List;

/** Which letter a key is (Android's Virtual.kcm: the key numbers of its own keyboard on the screen). */
public final class Keys {
    private Keys() {}
    private static final int SHIFT = KeyEvent.META_SHIFT_ON, ANY = KeyEvent.META_ALT_ON | KeyEvent.META_CTRL_ON | KeyEvent.META_META_ON;
    private static final String DIGITS = ")!@#$%^&*(";
    private static final char[] PLAIN = new char[KeyEvent.getMaxKeyCode() + 1], SHIFTED = new char[PLAIN.length];
    static {
        for (int i = 0; i < 26; ++i) put(KeyEvent.KEYCODE_A + i, (char) ('a' + i), (char) ('A' + i));
        for (int i = 0; i < 10; ++i) {
            put(KeyEvent.KEYCODE_0 + i, (char) ('0' + i), DIGITS.charAt(i));
            put(KeyEvent.KEYCODE_NUMPAD_0 + i, (char) ('0' + i), (char) ('0' + i));
        }
        put(KeyEvent.KEYCODE_SPACE, ' ', ' ');
        put(KeyEvent.KEYCODE_ENTER, '\n', '\n');
        put(KeyEvent.KEYCODE_TAB, '\t', '\t');
        put(KeyEvent.KEYCODE_COMMA, ',', '<');
        put(KeyEvent.KEYCODE_PERIOD, '.', '>');
        put(KeyEvent.KEYCODE_SLASH, '/', '?');
        put(KeyEvent.KEYCODE_GRAVE, '`', '~');
        put(KeyEvent.KEYCODE_MINUS, '-', '_');
        put(KeyEvent.KEYCODE_EQUALS, '=', '+');
        put(KeyEvent.KEYCODE_LEFT_BRACKET, '[', '{');
        put(KeyEvent.KEYCODE_RIGHT_BRACKET, ']', '}');
        put(KeyEvent.KEYCODE_BACKSLASH, '\\', '|');
        put(KeyEvent.KEYCODE_SEMICOLON, ';', ':');
        put(KeyEvent.KEYCODE_APOSTROPHE, '\'', '"');
        put(KeyEvent.KEYCODE_STAR, '*', '*');
        put(KeyEvent.KEYCODE_POUND, '#', '#');
        put(KeyEvent.KEYCODE_AT, '@', '@');
        put(KeyEvent.KEYCODE_PLUS, '+', '+');
    }
    private static void put(int key, char plain, char shifted) {
        PLAIN[key] = plain;
        SHIFTED[key] = shifted;
    }

    public static char letter(int key, int meta) {
        if (key < 0 || key >= PLAIN.length || (meta & ANY) != 0) return 0;
        final boolean capital = (meta & SHIFT) != 0 ^ ((meta & KeyEvent.META_CAPS_LOCK_ON) != 0 && Character.isLetter(PLAIN[key]));
        return capital ? SHIFTED[key] : PLAIN[key];
    }
    public static char number(int key) { return key >= 0 && key < PLAIN.length && Character.isDigit(PLAIN[key]) ? PLAIN[key] : 0; }
    /** What is printed on the key. */
    public static char label(int key) { return key < 0 || key >= PLAIN.length ? 0 : Character.toUpperCase(PLAIN[key]); }
    public static char match(int key, char[] wanted, int meta) {
        for (char one : wanted) {
            if (one != 0 && (one == letter(key, meta) || one == letter(key, 0) || one == letter(key, SHIFT))) return one;
        }
        return 0;
    }
    /** The keys to press for these letters; null if one of them has no key. */
    public static KeyEvent[] events(int device, char[] letters) {
        final List<KeyEvent> out = new ArrayList<KeyEvent>();
        final long now = android.os.SystemClock.uptimeMillis();
        for (char one : letters) {
            int key = 0, meta = 0;
            for (int i = 0; i < PLAIN.length && key == 0; ++i) {
                if (one == 0 || PLAIN[i] != one && SHIFTED[i] != one) continue;
                key = i;
                if (PLAIN[i] != one) meta = SHIFT | KeyEvent.META_SHIFT_LEFT_ON;
            }
            if (key == 0) return null;
            if (meta != 0) add(out, now, device, KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_SHIFT_LEFT, meta);
            add(out, now, device, KeyEvent.ACTION_DOWN, key, meta);
            add(out, now, device, KeyEvent.ACTION_UP, key, meta);
            if (meta != 0) add(out, now, device, KeyEvent.ACTION_UP, KeyEvent.KEYCODE_SHIFT_LEFT, 0);
        }
        return out.toArray(new KeyEvent[out.size()]);
    }
    private static void add(List<KeyEvent> to, long when, int device, int action, int key, int meta) { to.add(new KeyEvent(when, when, action, key, 0, meta, device, 0)); }
    public static int keyboard() { return KeyCharacterMap.FULL; }
}
