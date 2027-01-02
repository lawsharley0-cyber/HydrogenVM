package android.ddm;
/** HydrogenVM: no debugger asks for it. */
public class DdmHandleAppName {
    private static volatile String name = "";
    public static String getAppName() { return name; }
    public static void setAppName(String to) { name = to; }
}
