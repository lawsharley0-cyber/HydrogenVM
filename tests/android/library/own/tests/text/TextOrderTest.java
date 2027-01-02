package tests.text;

import java.text.BreakIterator;
import java.text.Collator;
import java.util.Arrays;
import java.util.Locale;

/** What HydrogenVM does itself where Android asks ICU: words, lines and sentences in a text, and the order of texts. */
public class TextOrderTest extends junit.framework.TestCase {
    private static String parts(BreakIterator by, String text) {
        by.setText(text);
        final StringBuilder out = new StringBuilder();
        for (int from = by.first(), to = by.next(); to != BreakIterator.DONE; from = to, to = by.next()) out.append(out.length() == 0 ? "" : "|").append(text, from, to);
        return out.toString();
    }

    public void testWords() {
        final BreakIterator by = BreakIterator.getWordInstance(Locale.US);
        assertEquals("I| |can't| |pay| |$|3.50|,| |snake_case|!", parts(by, "I can't pay $3.50, snake_case!"));
        assertEquals("'|quoted|'| |end|.", parts(by, "'quoted' end."));
        assertEquals("cafe\u0301| |\u6f22|\u5b57", parts(by, "cafe\u0301 \u6f22\u5b57"));
    }

    public void testLines() {
        final BreakIterator by = BreakIterator.getLineInstance(Locale.US);
        assertEquals("Hello |(big) |world, |well-|known  |to |-5 |you!\n|Bye", parts(by, "Hello (big) world, well-known  to -5 you!\nBye"));
        assertEquals("10\u00a0km |\u6f22|\u5b57\u3002", parts(by, "10\u00a0km \u6f22\u5b57\u3002"));
    }

    public void testSentences() {
        final BreakIterator by = BreakIterator.getSentenceInstance(Locale.US);
        assertEquals("It is 3.14 m. |Really? |\"Yes!\" |Good, e.g. this.", parts(by, "It is 3.14 m. Really? \"Yes!\" Good, e.g. this."));
    }

    public void testCharacters() {
        assertEquals("e\u0301|\ud83d\ude00|\r\n|x", parts(BreakIterator.getCharacterInstance(), "e\u0301\ud83d\ude00\r\nx"));
    }

    private static String sorted(Collator by, String texts) {
        final String[] all = texts.split(" ");
        Arrays.sort(all, by);
        return Arrays.toString(all);
    }

    public void testOrder() {
        assertEquals("[_x, 2048, 9gag, angry, Angry, \u00c4rger, Bank, caf\u00e9, Caff\u00e8, zebra]",
                     sorted(Collator.getInstance(Locale.US), "zebra Caff\u00e8 caf\u00e9 Bank \u00c4rger Angry angry 9gag 2048 _x"));
        assertEquals("[cote, cot\u00e9, c\u00f4te, c\u00f4t\u00e9]", sorted(Collator.getInstance(Locale.US), "c\u00f4t\u00e9 c\u00f4te cot\u00e9 cote"));
        assertEquals("[Strasse, Stra\u00dfe, Stratum]", sorted(Collator.getInstance(Locale.GERMANY), "Stratum Stra\u00dfe Strasse"));
        assertEquals("[nz, \u00f1a, oa]", sorted(Collator.getInstance(new Locale("es")), "oa \u00f1a nz"));
        assertEquals("[z, \u00e5, \u00e4, \u00f6]", sorted(Collator.getInstance(new Locale("sv")), "\u00f6 \u00e4 \u00e5 z"));
    }

    public void testStrength() {
        final Collator by = Collator.getInstance(Locale.US);
        by.setStrength(Collator.PRIMARY);
        assertEquals(0, by.compare("Resume", "r\u00e9sum\u00e9"));
        by.setStrength(Collator.SECONDARY);
        assertEquals(0, by.compare("Resume", "resume"));
        assertTrue(by.compare("resume", "r\u00e9sum\u00e9") < 0);
    }
}
