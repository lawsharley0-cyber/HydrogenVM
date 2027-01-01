package libcore.icu;

import java.util.Locale;
import java.util.TimeZone;

/**
 * HydrogenVM's own, not Android's: names of time zones. Only those whose short names people use ("PST") have one, in
 * English; the others are written as GMT+01:00, which Android 4 does too where ICU knows no name.
 */
public final class TimeZones {
    public static final int OLSON_NAME = 0;
    public static final int LONG_NAME = 1;
    public static final int SHORT_NAME = 2;
    public static final int LONG_NAME_DST = 3;
    public static final int SHORT_NAME_DST = 4;
    public static final int NAME_COUNT = 5;

    // Sorted by the first.
    private static final String[][] NAMES = {
        {"America/Anchorage", "Alaska Standard Time", "AKST", "Alaska Daylight Time", "AKDT"},
        {"America/Chicago", "Central Standard Time", "CST", "Central Daylight Time", "CDT"},
        {"America/Denver", "Mountain Standard Time", "MST", "Mountain Daylight Time", "MDT"},
        {"America/Los_Angeles", "Pacific Standard Time", "PST", "Pacific Daylight Time", "PDT"},
        {"America/New_York", "Eastern Standard Time", "EST", "Eastern Daylight Time", "EDT"},
        {"America/Phoenix", "Mountain Standard Time", "MST", "Mountain Daylight Time", "MDT"},
        {"Etc/UTC", "Coordinated Universal Time", "UTC", "Coordinated Universal Time", "UTC"},
        {"GMT", "Greenwich Mean Time", "GMT", "Greenwich Mean Time", "GMT"},
        {"Pacific/Honolulu", "Hawaii-Aleutian Standard Time", "HST", "Hawaii-Aleutian Daylight Time", "HDT"},
        {"UTC", "Coordinated Universal Time", "UTC", "Coordinated Universal Time", "UTC"},
    };

    private TimeZones() {}

    public static String getDisplayName(String[][] zoneStrings, String id, boolean daylight, int style) {
        for (String[] row : zoneStrings) {   // a game may have set a table of its own, in any order
            if (row[OLSON_NAME].equals(id)) return row[daylight ? style == TimeZone.LONG ? LONG_NAME_DST : SHORT_NAME_DST : style == TimeZone.LONG ? LONG_NAME : SHORT_NAME];
        }
        return null;
    }

    public static String[][] getZoneStrings(Locale locale) { return NAMES; }
}
