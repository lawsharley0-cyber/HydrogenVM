package hvm.screens;

import android.app.Activity;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.preference.PreferenceManager;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

/** What the start before this one has kept, of all kinds: the engine and Android's own framework take turns
 *  (tools/android_environment_test.py). Built with Screens.java. */
public class Kept extends Activity {
    static int count;

    static void say(boolean good) { Screens.check(++count, good); }

    static Set<String> words(int turn) { return new HashSet<String>(Arrays.asList("sword " + turn, "tab\t and\nline", "back\\slash", "")); }

    @Override protected void onCreate(Bundle state) {
        super.onCreate(state);
        final SharedPreferences own = getPreferences(0), named = getSharedPreferences("slot/one", 0), usual = PreferenceManager.getDefaultSharedPreferences(this);
        final int turn = own.getInt("turn", 0);
        android.util.Log.i("Kept", "turn " + turn);
        try {
            final File cellar = new File(getDir("maps", 0), "cellar"), extra = new File(getExternalFilesDir(null), "extra");
            if (turn > 0) {
                say(named.getString("a\tkey", "").equals("tab\t line\n back\\slash \u00e9 \u4e16 " + turn) && named.getString("empty", "none").equals(""));
                say(named.getLong("long", 0) == Long.MIN_VALUE + turn && named.getFloat("float", 0) == 1.1e-38f * turn && named.getFloat("whole", 0) == 1e10f);
                say(named.getBoolean("yes", false) && !named.getBoolean("no", true) && !named.contains("gone"));
                say(words(turn).equals(named.getStringSet("words", null)));
                final Map<String, ?> all = named.getAll();
                say(all.size() == 9 && Integer.valueOf(-turn).equals(all.get("int")) && Boolean.TRUE.equals(all.get("yes")) && words(turn).equals(all.get("words")));
                say(Float.valueOf(1e10f).equals(all.get("whole")) && Long.valueOf(Long.MIN_VALUE + turn).equals(all.get("long")));
                say(usual.getInt("usual", 0) == turn);
                final FileInputStream in = openFileInput("save.dat");
                say(in.read() == turn && in.read() == -1);
                in.close();
                say(cellar.length() == turn && extra.length() == turn);
            }
            final int next = turn + 1;
            named.edit().putString("gone", "soon").commit();
            named.edit().remove("gone").putString("a\tkey", "tab\t line\n back\\slash \u00e9 \u4e16 " + next).putString("empty", "")
                    .putLong("long", Long.MIN_VALUE + next).putFloat("float", 1.1e-38f * next).putFloat("whole", 1e10f).putBoolean("yes", true)
                    .putBoolean("no", false).putInt("int", -next).putStringSet("words", words(next)).commit();
            usual.edit().putInt("usual", next).commit();
            FileOutputStream out = openFileOutput("save.dat", 0);
            out.write(next);
            out.close();
            for (File one : new File[] {cellar, extra}) {
                out = new FileOutputStream(one);
                out.write(new byte[next]);
                out.close();
            }
            own.edit().putInt("turn", next).commit();
        } catch (Exception e) {
            android.util.Log.e("Kept", "turn " + turn, e);
            say(false);
        }
        Screens.check(0, count == (turn > 0 ? 9 : 0));
    }
}
