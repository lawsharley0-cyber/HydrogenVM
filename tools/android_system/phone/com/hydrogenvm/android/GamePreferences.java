package com.hydrogenvm.android;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;

/**
 * A game's SharedPreferences as the engine keeps them for a game that runs without Android's framework
 * (runtime/android/JavaServices.cpp, Prefs): the lines are "type, tab, key, tab, value". So a save goes on whichever way
 * the game starts, and the save editor and the backups know it. HydrogenVM's own.
 */
public final class GamePreferences {
    private GamePreferences() {}

    private static String escape(String s) { return s.replace("\\", "\\\\").replace("\t", "\\t").replace("\n", "\\n"); }

    private static String unescape(String s) {
        final StringBuilder out = new StringBuilder();
        for (int i = 0; i < s.length(); ++i) {
            char c = s.charAt(i);
            if (c == '\\' && i + 1 < s.length()) {
                c = s.charAt(++i);
                if (c == 't') c = '\t'; else if (c == 'n') c = '\n';
            }
            out.append(c);
        }
        return out.toString();
    }

    public static Map<String, Object> read(InputStream from) throws IOException {
        final ByteArrayOutputStream all = new ByteArrayOutputStream();
        final byte[] part = new byte[8192];
        for (int n; (n = from.read(part)) > 0; ) all.write(part, 0, n);
        final HashMap<String, Object> out = new HashMap<String, Object>();
        for (String line : new String(all.toByteArray(), "UTF-8").split("\n")) {
            final int second = line.indexOf('\t', 2);
            if (line.indexOf('\t') != 1 || second < 0) continue;
            final String value = unescape(line.substring(second + 1));
            try {
                final Object is;
                switch (line.charAt(0)) {
                    case 'S': is = value; break;
                    case 'Z': is = Boolean.valueOf(value); break;
                    case 'I': is = Integer.valueOf(value); break;
                    case 'J': is = Long.valueOf(value); break;
                    case 'F': is = Float.valueOf(value.equals("inf") ? "Infinity" : value.equals("-inf") ? "-Infinity" : value.endsWith("nan") ? "NaN" : value); break;
                    case 'T': {   // a set of strings: each ends with a tab
                        final LinkedHashSet<String> set = new LinkedHashSet<String>();
                        for (int at = 0, end; (end = value.indexOf('\t', at)) >= 0; at = end + 1) set.add(unescape(value.substring(at, end)));
                        is = set;
                        break;
                    }
                    default: continue;
                }
                out.put(unescape(line.substring(2, second)), is);
            } catch (NumberFormatException e) {
                android.util.Log.w("GamePreferences", "Not a number: " + line);
            }
        }
        return out;
    }

    public static void write(Map<?, ?> all, OutputStream to) throws IOException {
        final StringBuilder out = new StringBuilder();
        final TreeMap<String, Object> sorted = new TreeMap<String, Object>();
        for (Map.Entry<?, ?> one : all.entrySet()) sorted.put(String.valueOf(one.getKey()), one.getValue());
        for (Map.Entry<String, Object> one : sorted.entrySet()) {
            final Object is = one.getValue();
            if (is == null) continue;
            String text = is.toString();
            if (is instanceof Set) {
                final StringBuilder set = new StringBuilder();
                for (Object each : (Set<?>) is) set.append(escape(String.valueOf(each))).append('\t');
                text = set.toString();
            }
            final char type = is instanceof Boolean ? 'Z' : is instanceof Integer ? 'I' : is instanceof Long ? 'J' : is instanceof Float ? 'F' : is instanceof Set ? 'T' : 'S';
            out.append(type).append('\t').append(escape(one.getKey())).append('\t').append(escape(text)).append('\n');
        }
        to.write(out.toString().getBytes("UTF-8"));
    }
}
