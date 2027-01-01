// HydrogenVM's own: the part of Android's class that the files here use. A game has one class loader.
package dalvik.system;

public final class VMStack {
    public static ClassLoader getCallingClassLoader() {
        return ClassLoader.getSystemClassLoader();
    }
}
