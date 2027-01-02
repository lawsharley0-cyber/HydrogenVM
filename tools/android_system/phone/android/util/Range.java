package android.util;

/** From one value to another, both in it. */
public final class Range<T extends Comparable<? super T>> {
    private final T lower, upper;
    public Range(T lower, T upper) {
        if (lower.compareTo(upper) > 0) throw new IllegalArgumentException("lower must be less than or equal to upper");
        this.lower = lower;
        this.upper = upper;
    }
    public static <T extends Comparable<? super T>> Range<T> create(T lower, T upper) { return new Range<T>(lower, upper); }
    public T getLower() { return lower; }
    public T getUpper() { return upper; }
    public boolean contains(T value) { return value.compareTo(lower) >= 0 && value.compareTo(upper) <= 0; }
    public boolean contains(Range<T> other) { return contains(other.lower) && contains(other.upper); }
    public T clamp(T value) { return value.compareTo(lower) < 0 ? lower : value.compareTo(upper) > 0 ? upper : value; }
    @Override public boolean equals(Object o) { return o instanceof Range && ((Range<?>) o).lower.equals(lower) && ((Range<?>) o).upper.equals(upper); }
    @Override public int hashCode() { return lower.hashCode() * 31 + upper.hashCode(); }
    @Override public String toString() { return "[" + lower + ", " + upper + "]"; }
}
