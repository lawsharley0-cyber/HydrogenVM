package com.hydrogenvm.android;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.pm.ProviderInfo;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.Bundle;
import android.os.SystemProperties;
import android.provider.Settings;
import android.util.Log;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.Map;
import java.util.Properties;

/** The phone's settings, which Android keeps in an app of its own (SettingsProvider): names and values, kept in a file for each table. */
final class SettingsStore extends ContentProvider {
    private static final String[] SYSTEM = { "sound_effects_enabled", "1", "haptic_feedback_enabled", "0", "font_scale", "1.0", "window_animation_scale", "1.0",
        "transition_animation_scale", "1.0", "animator_duration_scale", "1.0", "accelerometer_rotation", "1", "screen_brightness", "102", "screen_brightness_mode", "0",
        "screen_off_timeout", "60000", "dtmf_tone", "1", "vibrate_when_ringing", "0", "volume_music", "11", "volume_ring", "5", "volume_alarm", "6", "volume_notification", "5" };
    private static final String[] SECURE = { "device_provisioned", "1", "user_setup_complete", "1", "install_non_market_apps", "1", "adb_enabled", "0", "bluetooth_on", "0",
        "wifi_on", "1", "data_roaming", "0", "mobile_data", "0", "location_providers_allowed", "", "accessibility_enabled", "0", "long_press_timeout", "500",
        "default_input_method", "com.android.inputmethod.latin/.LatinIME", "enabled_input_methods", "com.android.inputmethod.latin/.LatinIME" };
    private final Properties system = new Properties(), secure = new Properties();

    SettingsStore() {
        load(system, "system", SYSTEM);
        load(secure, "secure", SECURE);
    }

    static ProviderInfo info() {
        final ProviderInfo p = new ProviderInfo();
        p.authority = Settings.AUTHORITY;
        p.name = SettingsStore.class.getName();
        p.packageName = "android";
        p.applicationInfo = new android.content.pm.ApplicationInfo();
        p.applicationInfo.packageName = "android";
        p.exported = true;
        return p;
    }

    private static File file(String table) { return new File(Phone.data, "settings-" + table); }

    private static void load(Properties to, String table, String[] first) {
        for (int i = 0; i < first.length; i += 2) to.setProperty(first[i], first[i + 1]);
        try {
            final FileInputStream in = new FileInputStream(file(table));
            try { to.load(in); } finally { in.close(); }
        } catch (IOException e) {}   // nothing was changed yet
    }

    private void save(String table) {
        try {
            final File made = new File(Phone.data, "settings-" + table + ".new");
            final FileOutputStream out = new FileOutputStream(made);
            try { table(table).store(out, null); } finally { out.close(); }
            if (!made.renameTo(file(table))) throw new IOException("can't rename " + made);
        } catch (IOException e) {
            Log.e(Phone.TAG, "The settings aren't kept", e);
        }
        final String version = "sys.settings_" + table + "_version";   // what Settings compares before it trusts a value it has
        SystemProperties.set(version, Long.toString(SystemProperties.getLong(version, 0) + 1));
    }

    synchronized String value(String table, String name) { return String.valueOf(table(table).getProperty(name)); }

    private Properties table(String name) {
        if (name.equals("system")) return system;
        if (name.equals("secure")) return secure;
        throw new IllegalArgumentException("no such settings: " + name);
    }

    @Override public boolean onCreate() {
        if (secure.getProperty(Settings.Secure.ANDROID_ID) == null) {
            secure.setProperty(Settings.Secure.ANDROID_ID, Long.toHexString(new java.security.SecureRandom().nextLong()));
            save("secure");
        }
        return true;
    }

    @Override public synchronized Bundle call(String method, String name, Bundle extras) {
        if (!method.startsWith("GET_")) return null;
        return Bundle.forPair(name, table(method.substring(4)).getProperty(name));
    }

    @Override public synchronized Uri insert(Uri at, ContentValues values) {
        final String table = at.getPathSegments().get(0), name = values.getAsString("name"), value = values.getAsString("value");
        if (value == null) table(table).remove(name);
        else table(table).setProperty(name, value);
        save(table);
        final Uri changed = Uri.withAppendedPath(at, name);
        getContext().getContentResolver().notifyChange(changed, null);
        return changed;
    }

    @Override public synchronized Cursor query(Uri at, String[] columns, String where, String[] is, String order) {
        final String[] shown = columns == null ? new String[] { "_id", "name", "value" } : columns;
        final MatrixCursor found = new MatrixCursor(shown);
        final String one = at.getPathSegments().size() > 1 ? at.getPathSegments().get(1) : "name=?".equals(where) ? is[0] : null;
        int id = 0;
        for (Map.Entry<Object, Object> e : table(at.getPathSegments().get(0)).entrySet()) {
            ++id;
            if (one != null && !one.equals(e.getKey())) continue;
            final Object[] row = new Object[shown.length];
            for (int i = 0; i < row.length; ++i) row[i] = shown[i].equals("name") ? e.getKey() : shown[i].equals("value") ? e.getValue() : Integer.valueOf(id);
            found.addRow(row);
        }
        return found;
    }

    @Override public synchronized int update(Uri at, ContentValues values, String where, String[] is) {
        if (at.getPathSegments().size() < 2) throw new UnsupportedOperationException("which setting?");
        final ContentValues named = new ContentValues(values);
        named.put("name", at.getPathSegments().get(1));
        insert(Uri.parse("content://" + Settings.AUTHORITY + "/" + at.getPathSegments().get(0)), named);
        return 1;
    }

    @Override public synchronized int delete(Uri at, String where, String[] is) {
        final String table = at.getPathSegments().get(0), name = at.getPathSegments().size() > 1 ? at.getPathSegments().get(1) : "name=?".equals(where) ? is[0] : null;
        if (name == null) throw new UnsupportedOperationException("which setting?");
        if (table(table).remove(name) == null) return 0;
        save(table);
        return 1;
    }

    @Override public String getType(Uri at) { return at.getPathSegments().size() > 1 ? "vnd.android.cursor.item/setting" : "vnd.android.cursor.dir/setting"; }
}
