/*
 * Copyright (C) 2009 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package libcore.icu;

import java.text.BreakIterator;
import java.text.CharacterIterator;
import java.text.StringCharacterIterator;
import java.util.Locale;

/**
 * HydrogenVM: Android asks ICU here. This is the same class with the main rules of Unicode's annexes 14 (lines) and 29
 * (characters, words, sentences) in Java. Without ICU's dictionaries, so Thai, Lao and Khmer words aren't told apart.
 */
public final class NativeBreakIterator implements Cloneable {
    private static final int CHAR = 0, WORD = 1, LINE = 2, SENTENCE = 3;

    private final int type;
    private CharacterIterator charIter = new StringCharacterIterator("");
    private String text = "";
    private int[] ends;           // every boundary, in order, once somebody asks for one
    private int at;               // which of them is the current one

    private NativeBreakIterator(int type) {
        this.type = type;
    }

    @Override public Object clone() {
        NativeBreakIterator clone = new NativeBreakIterator(type);
        clone.charIter = charIter;   // the RI doesn't clone the CharacterIterator
        clone.text = text;
        clone.ends = ends;
        clone.at = at;
        return clone;
    }

    @Override public boolean equals(Object object) {
        if (object == this) return true;
        if (!(object instanceof NativeBreakIterator)) return false;
        NativeBreakIterator rhs = (NativeBreakIterator) object;
        return type == rhs.type && charIter.equals(rhs.charIter);
    }

    @Override public int hashCode() {
        return 42; // No-one uses BreakIterator as a hash key.
    }

    public int current() {
        return ends()[at];
    }

    public int first() {
        return ends()[at = 0];
    }

    public int last() {
        return ends()[at = ends().length - 1];
    }

    public int next() {
        return next(1);
    }

    public int previous() {
        return next(-1);
    }

    public int next(int n) {
        long to = (long) at + n;
        if (to < 0 || to >= ends().length) {
            at = to < 0 ? 0 : ends().length - 1;
            return BreakIterator.DONE;
        }
        return ends()[at = (int) to];
    }

    /** The first boundary after the offset. */
    public int following(int offset) {
        int i = firstNotBefore(offset);
        if (i < ends().length && ends()[i] == offset) ++i;
        if (i >= ends().length) {
            at = ends().length - 1;
            return BreakIterator.DONE;
        }
        return ends()[at = i];
    }

    /** The last boundary before the offset. */
    public int preceding(int offset) {
        int i = firstNotBefore(offset) - 1;
        if (i < 0) {
            at = 0;
            return BreakIterator.DONE;
        }
        return ends()[at = i];
    }

    public boolean isBoundary(int offset) {
        int i = firstNotBefore(offset);
        at = Math.min(i, ends().length - 1);
        return i < ends().length && ends()[i] == offset;
    }

    private int firstNotBefore(int offset) {
        int low = 0, high = ends().length;
        while (low < high) {
            int middle = (low + high) >>> 1;
            if (ends()[middle] < offset) low = middle + 1;
            else high = middle;
        }
        return low;
    }

    public CharacterIterator getText() {
        charIter.setIndex(current());
        return charIter;
    }

    public void setText(CharacterIterator newText) {
        StringBuilder sb = new StringBuilder();
        for (char c = newText.first(); c != CharacterIterator.DONE; c = newText.next()) {
            sb.append(c);
        }
        setText(sb.toString(), newText);
    }

    public void setText(String newText) {
        setText(newText, new StringCharacterIterator(newText));
    }

    private void setText(String s, CharacterIterator it) {
        charIter = it;
        text = s;
        ends = null;
        at = 0;
    }

    private int[] ends() {
        if (ends != null) return ends;
        String s = text;
        int[] found = new int[Math.min(s.length() + 1, 64)];
        int n = 1;
        for (int i = 1; i <= s.length(); ++i) {
            if (i < s.length() && !breaks(s, i)) continue;
            if (n == found.length) {
                int[] more = new int[n * 2];
                System.arraycopy(found, 0, more, 0, n);
                found = more;
            }
            found[n++] = i;
        }
        ends = new int[n];
        System.arraycopy(found, 0, ends, 0, n);
        return ends;
    }

    private boolean breaks(String s, int i) {
        char before = s.charAt(i - 1), after = s.charAt(i);
        if (Character.isLowSurrogate(after) && Character.isHighSurrogate(before)) return false;
        if (before == '\r' && after == '\n') return false;
        if (isSeparator(before)) return true;   // the end of a line ends everything
        int next = s.codePointAt(i);
        if (type == CHAR) return isSeparator(after) || !(extendsLast(next) || hangulGoesOn(before, after));
        if (extendsLast(next)) return false;
        switch (type) {
            case WORD: return breaksWord(s, i, next);
            case LINE: return breaksLine(s, i, next);
            default: return breaksSentence(s, i);
        }
    }

    private static boolean isSeparator(int c) {
        return c == '\n' || c == '\r' || c == 0x0B || c == 0x0C || c == 0x85 || c == 0x2028 || c == 0x2029;
    }

    /** Accents and the like: they belong to the character before. */
    private static boolean extendsLast(int c) {
        if (c < 0x300) return false;
        int kind = Character.getType(c);
        return kind == Character.NON_SPACING_MARK || kind == Character.ENCLOSING_MARK || kind == Character.COMBINING_SPACING_MARK
                || c == 0x200D || c == 0x200C;
    }

    private static boolean hangulGoesOn(char a, char b) {
        boolean lead = a >= 0x1100 && a <= 0x115F, syllable = a >= 0xAC00 && a <= 0xD7A3;
        boolean vowel = a >= 0x1160 && a <= 0x11A7, tail = a >= 0x11A8 && a <= 0x11FF;
        boolean open = syllable && (a - 0xAC00) % 28 == 0;   // no consonant at its end yet
        if (b >= 0x1100 && b <= 0x115F || b >= 0xAC00 && b <= 0xD7A3) return lead;
        if (b >= 0x1160 && b <= 0x11A7) return lead || vowel || open;
        return b >= 0x11A8 && b <= 0x11FF && (vowel || tail || syllable);
    }

    /** Where the character before i starts, without its accents; -1 at the start of the text. */
    private static int baseBefore(String s, int i) {
        while (i > 0) {
            i = s.offsetByCodePoints(i, -1);
            if (!extendsLast(s.codePointAt(i))) return i;
        }
        return -1;
    }

    /** Where the character after the one at i starts. */
    private static int baseAfter(String s, int i) {
        do {
            i += Character.charCount(s.codePointAt(i));
        } while (i < s.length() && extendsLast(s.codePointAt(i)));
        return i;
    }

    private static final int OTHER = 0, LETTER = 1, DIGIT = 2, KATAKANA = 3, JOINER = 4;

    private static boolean isIdeograph(int c) {
        return c >= 0x2E80 && c <= 0x2FDF || c >= 0x3041 && c <= 0x309F || c >= 0x3400 && c <= 0x4DBF || c >= 0x4E00 && c <= 0x9FFF
                || c >= 0xF900 && c <= 0xFAFF || c >= 0x20000 && c <= 0x3FFFD;
    }

    private static int wordKind(int c) {
        if (c >= 0x30A1 && c <= 0x30FF && c != 0x30FB || c >= 0x31F0 && c <= 0x31FF || c >= 0xFF66 && c <= 0xFF9F) return KATAKANA;
        if (isIdeograph(c)) return OTHER;
        if (Character.isLetter(c)) return LETTER;
        int kind = Character.getType(c);
        return kind == Character.DECIMAL_DIGIT_NUMBER ? DIGIT : kind == Character.CONNECTOR_PUNCTUATION ? JOINER : OTHER;
    }

    private static boolean insideWord(int c) {   // can't and 12.5 are one word
        return c == '\'' || c == '.' || c == 0x2019 || c == 0x2018 || c == 0x2024;
    }

    private static boolean between(int a, int middle, int b) {
        if (a == LETTER && b == LETTER) return insideWord(middle) || middle == ':' || middle == 0xB7 || middle == 0x2027;
        return a == DIGIT && b == DIGIT && (insideWord(middle) || middle == ',' || middle == ';');
    }

    private static boolean breaksWord(String s, int i, int next) {
        int start = baseBefore(s, i);
        if (start < 0) return true;
        int last = s.codePointAt(start), a = wordKind(last), b = wordKind(next);
        if (a != OTHER && b != OTHER) {
            if (a == JOINER || b == JOINER) return false;
            return (a == KATAKANA) != (b == KATAKANA);
        }
        if (a != OTHER) {   // a word, and then perhaps an apostrophe inside it
            int after = baseAfter(s, i);
            return after >= s.length() || !between(a, next, wordKind(s.codePointAt(after)));
        }
        if (b != OTHER) {
            int earlier = baseBefore(s, start);
            return earlier < 0 || !between(wordKind(s.codePointAt(earlier)), last, b);
        }
        return true;
    }

    private static boolean isClosing(int c) {
        int kind = Character.getType(c);
        return kind == Character.END_PUNCTUATION || kind == Character.FINAL_QUOTE_PUNCTUATION || "!?,.:;/".indexOf(c) >= 0
                || c >= 0x3001 && c <= 0x3002 || c == 0x3005 || c == 0x30FB || c == 0x30FC || c == 0xFF01 || c == 0xFF0C || c == 0xFF0E
                || c == 0xFF1A || c == 0xFF1B || c == 0xFF1F;
    }

    private static boolean isOpening(int c) {
        int kind = Character.getType(c);
        return kind == Character.START_PUNCTUATION || kind == Character.INITIAL_QUOTE_PUNCTUATION;
    }

    private static boolean isGlue(int c) {
        return c == 0xA0 || c == 0x202F || c == 0x2007 || c == 0x2011 || c == 0x2060 || c == 0xFEFF;
    }

    private static boolean isBlank(int c) {
        return c == ' ' || c == '\t' || c == 0x200B || c == 0x1680 || c >= 0x2000 && c <= 0x200A && c != 0x2007 || c == 0x3000;
    }

    private static boolean breaksLine(String s, int i, int next) {
        int start = baseBefore(s, i);
        if (start < 0) return true;
        int last = s.codePointAt(start);
        if (isSeparator(next) || isBlank(next) || isGlue(next)) return false;
        if (isBlank(last)) {
            int word = start;
            while (word > 0 && isBlank(s.charAt(word - 1))) --word;
            return !isClosing(next) && !(word > 0 && isOpening(s.charAt(word - 1)));
        }
        if (isGlue(last) || isClosing(next) || isOpening(last)) return false;
        if (last == '-' || last == 0xAD || last == 0x2010 || last == 0x2012 || last == 0x2013) {
            return start > 0 && !isBlank(s.charAt(start - 1)) && wordKind(next) != DIGIT && next != '-';
        }
        if (last == 0x2014 || next == 0x2014) return last != next;
        if (next == '-' || next == 0xAD || next == 0x2010 || next == 0x2013) return false;
        boolean a = isIdeograph(last) || wordKind(last) == KATAKANA || isHangul(last);
        boolean b = isIdeograph(next) || wordKind(next) == KATAKANA || isHangul(next);
        return a || b;
    }

    private static boolean isHangul(int c) {
        return c >= 0xAC00 && c <= 0xD7A3;
    }

    private static boolean endsSentence(int c) {
        return c == '!' || c == '?' || c == 0x3002 || c == 0xFF01 || c == 0xFF1F || c == 0x203C || c == 0x2047 || c == 0x2048 || c == 0x2049;
    }

    private static boolean isStop(int c) {
        return c == '.' || c == 0x2024 || c == 0xFF0E;
    }

    private static boolean breaksSentence(String s, int i) {
        char after = s.charAt(i);
        if (isSeparator(after)) return false;
        int start = i;
        while (start > 0 && isBlankOrGlue(s.charAt(start - 1))) --start;
        boolean spaced = start < i;
        if (isBlankOrGlue(after)) return false;
        int mark = start;
        while (mark > 0 && closesSentence(s.charAt(mark - 1))) --mark;
        if (mark == 0) return false;
        char last = s.charAt(mark - 1);
        if (!spaced && closesSentence(after)) return false;
        if (endsSentence(after) || isStop(after) || ",;:-".indexOf(after) >= 0 || after == 0x3001) return false;
        if (endsSentence(last)) return true;
        if (!isStop(last)) return false;
        if (!spaced) {   // 3.14, e.g. and U.S.
            if (Character.isDigit(after)) return false;
            if (mark > 1 && Character.isUpperCase(s.charAt(mark - 2)) && Character.isUpperCase(after)) return false;
        }
        for (int at = i; at < s.length(); ++at) {   // it goes on in small letters: it was no end
            char c = s.charAt(at);
            if (Character.isLowerCase(c)) return false;
            if (Character.isLetter(c) || isSeparator(c) || isStop(c) || endsSentence(c)) break;
        }
        return true;
    }

    private static boolean isBlankOrGlue(char c) {
        return isBlank(c) || isGlue(c);
    }

    private static boolean closesSentence(char c) {
        return c == '"' || c == '\'' || c > 0x7F && (Character.getType(c) == Character.FINAL_QUOTE_PUNCTUATION || Character.getType(c) == Character.INITIAL_QUOTE_PUNCTUATION)
                || Character.getType(c) == Character.END_PUNCTUATION || Character.getType(c) == Character.START_PUNCTUATION;
    }

    public static NativeBreakIterator getCharacterInstance(Locale where) {
        return new NativeBreakIterator(CHAR);
    }

    public static NativeBreakIterator getLineInstance(Locale where) {
        return new NativeBreakIterator(LINE);
    }

    public static NativeBreakIterator getSentenceInstance(Locale where) {
        return new NativeBreakIterator(SENTENCE);
    }

    public static NativeBreakIterator getWordInstance(Locale where) {
        return new NativeBreakIterator(WORD);
    }
}
