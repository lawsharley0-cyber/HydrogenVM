package android.os;

import java.util.Map;

/** HydrogenVM's own: every service is in this program. */
public final class ServiceManager {
    public static IBinder getService(String name) { return com.hydrogenvm.android.Phone.service(name); }
    public static IBinder checkService(String name) { return getService(name); }
    public static void addService(String name, IBinder service) { throw new UnsupportedOperationException("addService " + name); }
    public static String[] listServices() throws RemoteException { return null; }
    public static void initServiceCache(Map<String, IBinder> cache) {}
}
