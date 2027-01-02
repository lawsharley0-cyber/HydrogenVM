package android.util;

/** Numbers by number, in order. */
public class SparseLongArray implements Cloneable {
    private int[] keys;
    private long[] values;
    private int size;

    public SparseLongArray() { this(10); }
    public SparseLongArray(int room) { keys = new int[room]; values = new long[room]; }
    @Override public SparseLongArray clone() {
        final SparseLongArray out = new SparseLongArray(size);
        System.arraycopy(keys, 0, out.keys, 0, size);
        System.arraycopy(values, 0, out.values, 0, size);
        out.size = size;
        return out;
    }
    public long get(int key) { return get(key, 0); }
    public long get(int key, long otherwise) { final int at = indexOfKey(key); return at < 0 ? otherwise : values[at]; }
    public void delete(int key) { final int at = indexOfKey(key); if (at >= 0) removeAt(at); }
    public void removeAt(int at) {
        System.arraycopy(keys, at + 1, keys, at, size - at - 1);
        System.arraycopy(values, at + 1, values, at, size - at - 1);
        --size;
    }
    public void put(int key, long value) {
        int at = indexOfKey(key);
        if (at >= 0) { values[at] = value; return; }
        at = ~at;
        if (size == keys.length) {
            keys = java.util.Arrays.copyOf(keys, size * 2 + 4);
            values = java.util.Arrays.copyOf(values, size * 2 + 4);
        }
        System.arraycopy(keys, at, keys, at + 1, size - at);
        System.arraycopy(values, at, values, at + 1, size - at);
        keys[at] = key;
        values[at] = value;
        ++size;
    }
    public void append(int key, long value) { put(key, value); }
    public int size() { return size; }
    public int keyAt(int at) { return keys[at]; }
    public long valueAt(int at) { return values[at]; }
    public int indexOfKey(int key) { return java.util.Arrays.binarySearch(keys, 0, size, key); }
    public int indexOfValue(long value) { for (int i = 0; i < size; ++i) if (values[i] == value) return i; return -1; }
    public void clear() { size = 0; }
}
