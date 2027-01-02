package com.hydrogenvm.android;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ActivityInfo;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.FileWriter;
import java.util.LinkedHashMap;
import java.util.Map;

/** An icon on the home screen for every new game, as Android's shops made one, and none for a game that is gone. One that the
 *  player has taken away stays away. */
final class Shortcuts {
    private Shortcuts() {}

    static void update(Context context) {
        final LinkedHashMap<String, String[]> had = new LinkedHashMap<String, String[]>();   // package: what it opens, its name
        final File list = new File(Phone.systemFolder(), "shortcuts.txt");
        try {
            final BufferedReader in = new BufferedReader(new FileReader(list));
            try {
                for (String line; (line = in.readLine()) != null;) {
                    final String[] one = line.split("\t", 3);
                    if (one.length == 3) had.put(one[0], new String[] {one[1], one[2]});
                }
            } finally { in.close(); }
        } catch (java.io.FileNotFoundException first) {
        } catch (java.io.IOException e) { android.util.Log.e("Shortcuts", "can't read the list", e); return; }

        final LinkedHashMap<String, String[]> has = new LinkedHashMap<String, String[]>();
        for (ActivityInfo game : Phone.packages.games()) {
            final Intent opens = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_LAUNCHER).setClassName(game.packageName, game.name)
                .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_RESET_TASK_IF_NEEDED);
            final String name = game.loadLabel(context.getPackageManager()).toString().replace('\t', ' ').replace('\n', ' ');
            final String[] before = had.remove(game.packageName);
            has.put(game.packageName, before != null ? before : new String[] {opens.toUri(0), name});
            if (before != null) continue;
            final Intent add = new Intent("com.android.launcher.action.INSTALL_SHORTCUT").putExtra(Intent.EXTRA_SHORTCUT_INTENT, opens)
                .putExtra(Intent.EXTRA_SHORTCUT_NAME, name).putExtra("duplicate", false);
            try {
                final Context its = context.createPackageContext(game.packageName, 0);
                add.putExtra(Intent.EXTRA_SHORTCUT_ICON_RESOURCE, Intent.ShortcutIconResource.fromContext(its, game.getIconResource()));
            } catch (Exception none) {}   // then it gets Android's plain one
            context.sendBroadcast(add);
        }
        // The home screen shows a new icon at once, but one that is gone only after it reads everything again, as it does for another language.
        final BroadcastReceiver then = new BroadcastReceiver() {
            @Override public void onReceive(Context from, Intent done) { from.sendBroadcast(new Intent(Intent.ACTION_LOCALE_CHANGED)); }
        };
        for (String[] gone : had.values()) {
            try {
                context.sendOrderedBroadcast(new Intent("com.android.launcher.action.UNINSTALL_SHORTCUT").putExtra(Intent.EXTRA_SHORTCUT_INTENT, Intent.parseUri(gone[0], 0))
                    .putExtra(Intent.EXTRA_SHORTCUT_NAME, gone[1]), null, then, null, 0, null, null);
            } catch (java.net.URISyntaxException e) { android.util.Log.e("Shortcuts", gone[0], e); }
        }
        try {
            final FileWriter out = new FileWriter(list);
            try {
                for (Map.Entry<String, String[]> one : has.entrySet()) out.write(one.getKey() + "\t" + one.getValue()[0] + "\t" + one.getValue()[1] + "\n");
            } finally { out.close(); }
        } catch (java.io.IOException e) { android.util.Log.e("Shortcuts", "can't write the list", e); }
    }
}
