package android.os;

/** The phone has one user. */
public class UserManager {
    public static boolean supportsMultipleUsers() { return false; }
    public boolean isUserAGoat() { return false; }
    public boolean isUserUnlocked() { return true; }
    public int getUserCount() { return 1; }
    public Bundle getApplicationRestrictions(String name) { return new Bundle(); }
    public Bundle getUserRestrictions() { return new Bundle(); }
    public boolean hasUserRestriction(String key) { return false; }
}
