package android.app;

/** Whether the player took a permission back. They can't here, so what the manifest asks for is allowed. */
public class AppOpsManager {
    public static final int MODE_ALLOWED = 0, MODE_IGNORED = 1, MODE_ERRORED = 2, MODE_DEFAULT = 3;
    public int checkOp(String op, int uid, String name) { return MODE_ALLOWED; }
    public int checkOpNoThrow(String op, int uid, String name) { return MODE_ALLOWED; }
    public int noteOp(String op, int uid, String name) { return MODE_ALLOWED; }
    public int noteOpNoThrow(String op, int uid, String name) { return MODE_ALLOWED; }
    public void checkPackage(int uid, String name) {}
}
