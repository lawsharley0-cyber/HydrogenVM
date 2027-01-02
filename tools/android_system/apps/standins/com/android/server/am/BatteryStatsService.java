package com.android.server.am;

import com.android.internal.app.IBatteryStats;

/** Nobody counts what uses the battery: the iPhone does that. */
public final class BatteryStatsService {
    public static IBatteryStats getService() { return new com.android.internal.app.IBatteryStatsDefault(); }
}
