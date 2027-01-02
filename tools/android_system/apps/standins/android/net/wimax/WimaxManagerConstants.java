package android.net.wimax;

/** No phone that HydrogenVM runs on has WiMAX. */
public final class WimaxManagerConstants {
    public static final String NET_4G_STATE_CHANGED_ACTION = "android.net.fourG.NET_4G_STATE_CHANGED", SIGNAL_LEVEL_CHANGED_ACTION = "android.net.wimax.SIGNAL_LEVEL_CHANGED",
        WIMAX_NETWORK_STATE_CHANGED_ACTION = "android.net.fourG.wimax.WIMAX_NETWORK_STATE_CHANGED", EXTRA_4G_STATE = "4g_state", EXTRA_NEW_SIGNAL_LEVEL = "newSignalLevel",
        EXTRA_WIMAX_STATE = "WimaxState", EXTRA_WIMAX_STATE_DETAIL = "WimaxStateDetail";
    public static final int NET_4G_STATE_UNKNOWN = 2, NET_4G_STATE_ENABLED = 1, WIMAX_STATE_CONNECTED = 7, WIMAX_IDLE = 6;
}
