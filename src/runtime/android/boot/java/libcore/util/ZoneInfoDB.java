package libcore.util;

import java.util.ArrayList;
import java.util.SimpleTimeZone;
import java.util.TimeZone;

/** HydrogenVM's own, not Android's: the time zones of the device that the emulator runs on (runtime/android/TimeZones.cpp). */
public final class ZoneInfoDB {
    private ZoneInfoDB() {}

    private static native String[] names();
    /** The id of the device's zone, or "" if it can't tell. */
    private static native String system();
    /** How many seconds the device's clock is ahead of UTC now. */
    private static native int systemOffset();
    /** Changes, types, then for each change when and its type, then for each type its offset in seconds and 1 in summer; null: no such zone. */
    private static native int[] rules(String id);

    public static String[] getAvailableIDs() { return names(); }

    public static String[] getAvailableIDs(int rawOffset) {
        final ArrayList<String> out = new ArrayList<String>();
        for (String id : names()) {
            final TimeZone zone = getTimeZone(id);
            if (zone != null && zone.getRawOffset() == rawOffset) out.add(id);
        }
        return out.toArray(new String[out.size()]);
    }

    public static TimeZone getSystemDefault() {
        final TimeZone zone = getTimeZone(system());
        if (zone != null) return zone;
        final int minutes = systemOffset() / 60, size = Math.abs(minutes);
        final StringBuilder id = new StringBuilder("GMT");
        if (size != 0) id.append(minutes < 0 ? '-' : '+').append((char) ('0' + size / 600)).append((char) ('0' + size / 60 % 10)).append(':')
                .append((char) ('0' + size % 60 / 10)).append((char) ('0' + size % 10));
        return new SimpleTimeZone(minutes * 60000, id.toString());
    }

    public static TimeZone getTimeZone(String id) {
        if (id == null) throw new NullPointerException();
        final int[] r = id.isEmpty() ? null : rules(id);
        if (r == null) return id.equals("UTC") || id.equals("GMT") ? new ZoneInfo(id, new int[0], new byte[0], new int[] {0}, new byte[] {0}) : null;
        final int changes = r[0], types = r[1];
        final int[] when = new int[changes], offsets = new int[types];
        final byte[] type = new byte[changes], summer = new byte[types];
        for (int i = 0; i < changes; i++) {
            when[i] = r[2 + i * 2];
            type[i] = (byte) r[3 + i * 2];
        }
        for (int i = 0; i < types; i++) {
            offsets[i] = r[2 + changes * 2 + i * 2];
            summer[i] = (byte) r[3 + changes * 2 + i * 2];
        }
        return new ZoneInfo(id, when, type, offsets, summer);
    }

    public static String getVersion() { return ""; }
}
