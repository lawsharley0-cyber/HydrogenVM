package java.math;

import java.util.Arrays;

/**
 * HydrogenVM's own, not Android's: the whole numbers of any size under BigInteger, for which Android asks OpenSSL. The
 * lowest 32 bits come first, without zeros at the top; the slow work is in runtime/android/BigNumbers.cpp.
 */
final class BigInt {
    private static final int[] ZERO = {};
    private int[] size = ZERO;     // never changed in place
    private boolean negative;      // never for zero

    private static native int[] multiply(int[] a, int[] b);
    private static native int[] divide(int[] a, int[] b, boolean remainder);
    private static native int[] power(int[] a, int[] exponent, int[] modulus);
    private static native String text(int[] a, int base);
    /** Digits only. */
    private static native int[] read(String digits, int base);

    private static BigInt of(int[] size, boolean negative) {
        final BigInt made = new BigInt();
        made.put(size, negative);
        return made;
    }

    private void put(int[] a, boolean neg) {
        int n = a.length;
        while (n > 0 && a[n - 1] == 0) n--;
        size = n == a.length ? a : Arrays.copyOf(a, n);
        negative = neg && n > 0;
    }

    @Override public String toString() { return decString(); }

    static int compare(int[] a, int[] b) {
        if (a.length != b.length) return a.length < b.length ? -1 : 1;
        for (int i = a.length - 1; i >= 0; i--) if (a[i] != b[i]) return (a[i] & 0xffffffffL) < (b[i] & 0xffffffffL) ? -1 : 1;
        return 0;
    }

    static int cmp(BigInt a, BigInt b) {
        if (a.negative != b.negative) return a.negative ? -1 : 1;
        final int c = compare(a.size, b.size);
        return a.negative ? -c : c;
    }

    void putCopy(BigInt from) { size = from.size; negative = from.negative; }

    BigInt copy() { return of(size, negative); }

    void putLongInt(long val) { putULongInt(val < 0 ? -val : val, val < 0); }

    void putULongInt(long val, boolean neg) { put(new int[] {(int) val, (int) (val >>> 32)}, neg); }

    private static NumberFormatException invalid(String s) { return new NumberFormatException("Invalid BigInteger: " + s); }

    private void putString(String s, int base) {
        final int length = s.length();
        int start = 0;
        if (length > 0 && (s.charAt(0) == '-' || s.charAt(0) == '+')) start = 1;
        if (start == length) throw invalid(s);
        StringBuilder plain = null;
        for (int i = start; i < length; i++) {
            final int digit = Character.digit(s.charAt(i), base);
            if (digit < 0) throw invalid(s);
            if (s.charAt(i) > 127 && plain == null) plain = new StringBuilder(s.substring(start, i));
            if (plain != null) plain.append(Character.forDigit(digit, base));
        }
        put(read(plain != null ? plain.toString() : start == 0 ? s : s.substring(1), base), s.charAt(0) == '-');
    }

    void putDecString(String s) { putString(s, 10); }

    void putHexString(String s) { putString(s, 16); }

    void putBigEndian(byte[] a, boolean neg) {
        final int[] out = new int[(a.length + 3) / 4];
        for (int i = 0; i < a.length; i++) out[i / 4] |= (a[a.length - 1 - i] & 0xff) << i % 4 * 8;
        put(out, neg);
    }

    void putLittleEndianInts(int[] a, boolean neg) { put(a.clone(), neg); }

    void putBigEndianTwosComplement(byte[] a) {
        if (a.length == 0 || a[0] >= 0) {
            putBigEndian(a, false);
            return;
        }
        final byte[] b = new byte[a.length];
        boolean carry = true;
        for (int i = a.length - 1; i >= 0; i--) {
            b[i] = (byte) (~a[i] + (carry ? 1 : 0));
            carry = carry && b[i] == 0;
        }
        putBigEndian(b, true);
        if (carry) {   // 0x80 00 ...: one place more than its bytes hold
            final int[] out = new int[a.length / 4 + 1];
            out[a.length / 4] = 1 << a.length % 4 * 8;
            put(out, true);
        }
    }

    long longInt() {
        final long v = (size.length > 0 ? size[0] & 0xffffffffL : 0) | (size.length > 1 ? (long) size[1] << 32 : 0);
        return negative ? -v : v;
    }

    String decString() { return negative ? "-" + text(size, 10) : text(size, 10); }

    String hexString() { return negative ? "-" + text(size, 16) : text(size, 16); }

    byte[] bigEndianMagnitude() {
        final byte[] out = new byte[(bitLength() + 7) / 8];
        for (int i = 0; i < out.length; i++) out[out.length - 1 - i] = (byte) (size[i / 4] >>> i % 4 * 8);
        return out;
    }

    int[] littleEndianIntsMagnitude() { return size.length == 0 ? new int[1] : size.clone(); }

    int sign() { return size.length == 0 ? 0 : negative ? -1 : 1; }

    void setSign(int val) { if (val != 0) negative = val < 0 && size.length > 0; }

    boolean twosCompFitsIntoBytes(int count) { return (bitLength() + 7) / 8 <= count; }

    /** As two's complement without the sign: -128 has 7 bits, 128 has 8. */
    int signedBitLength() {
        final int bits = bitLength();
        if (!negative || bits == 0 || (size[size.length - 1] & size[size.length - 1] - 1) != 0) return bits;
        for (int i = 0; i < size.length - 1; i++) if (size[i] != 0) return bits;
        return bits - 1;
    }

    int bitLength() { return size.length == 0 ? 0 : size.length * 32 - Integer.numberOfLeadingZeros(size[size.length - 1]); }

    boolean isBitSet(int n) { return n >= 0 && n / 32 < size.length && (size[n / 32] >>> n % 32 & 1) != 0; }

    static BigInt shift(BigInt a, int n) {
        final BigInt r = a.copy();
        r.shift(n);
        return r;
    }

    void shift(int n) {
        if (size.length == 0 || n == 0) return;
        final int words = Math.abs(n) / 32, bits = Math.abs(n) % 32;
        final int[] out;
        if (n > 0) {
            out = new int[size.length + words + 1];
            for (int i = 0; i < size.length; i++) {
                out[i + words] |= size[i] << bits;
                if (bits != 0) out[i + words + 1] = size[i] >>> 32 - bits;
            }
        } else {
            out = new int[Math.max(size.length - words, 0)];
            for (int i = 0; i < out.length; i++) out[i] = size[i + words] >>> bits | (bits != 0 && i + words + 1 < size.length ? size[i + words + 1] << 32 - bits : 0);
        }
        put(out, negative);
    }

    private static int[] plus(int[] a, int[] b) {
        if (a.length < b.length) { final int[] t = a; a = b; b = t; }
        final int[] out = new int[a.length + 1];
        long carry = 0;
        for (int i = 0; i < a.length; i++) {
            carry += (a[i] & 0xffffffffL) + (i < b.length ? b[i] & 0xffffffffL : 0);
            out[i] = (int) carry;
            carry >>>= 32;
        }
        out[a.length] = (int) carry;
        return out;
    }

    /** a >= b. */
    private static int[] minus(int[] a, int[] b) {
        final int[] out = new int[a.length];
        long borrow = 0;
        for (int i = 0; i < a.length; i++) {
            borrow += (a[i] & 0xffffffffL) - (i < b.length ? b[i] & 0xffffffffL : 0);
            out[i] = (int) borrow;
            borrow >>= 32;
        }
        return out;
    }

    private static BigInt sum(BigInt a, int[] b, boolean negative) {
        if (a.negative == negative || a.size.length == 0 || b.length == 0) return of(plus(a.size, b), a.size.length == 0 ? negative : a.negative);
        final int c = compare(a.size, b);
        return c >= 0 ? of(minus(a.size, b), a.negative) : of(minus(b, a.size), negative);
    }

    void addPositiveInt(int w) { putCopy(sum(this, word(w), false)); }

    void multiplyByPositiveInt(int w) { put(multiply(size, word(w)), negative); }

    /** A number below 2^32 as the arrays have it. */
    private static int[] word(int w) { return w == 0 ? ZERO : new int[] {w}; }

    static int remainderByPositiveInt(BigInt a, int w) {
        if (w == 0) throw divisionByZero();
        long rest = 0;
        final long by = w & 0xffffffffL;
        for (int i = a.size.length - 1; i >= 0; i--) {
            // Two halves, so that no step needs more than a long holds.
            rest = (rest << 16 | a.size[i] >>> 16) % by;
            rest = (rest << 16 | a.size[i] & 0xffff) % by;
        }
        return (int) rest;
    }

    static BigInt addition(BigInt a, BigInt b) { return sum(a, b.size, b.negative); }

    void add(BigInt a) { putCopy(addition(this, a)); }

    static BigInt subtraction(BigInt a, BigInt b) { return sum(a, b.size, !b.negative); }

    static BigInt gcd(BigInt a, BigInt b) {
        int[] x = a.size, y = b.size;
        while (y.length > 0) {
            final int[] rest = of(divide(x, y, true), false).size;
            x = y;
            y = rest;
        }
        return of(x, false);
    }

    static BigInt product(BigInt a, BigInt b) { return of(multiply(a.size, b.size), a.negative != b.negative); }

    static BigInt bigExp(BigInt a, BigInt p) {
        if (p.size.length > 1) throw new ArithmeticException("exponent too large");
        return exp(a, p.size.length == 0 ? 0 : p.size[0]);
    }

    static BigInt exp(BigInt a, int p) {
        BigInt result = of(new int[] {1}, false), square = a;
        for (; p != 0; p >>>= 1) {
            if ((p & 1) != 0) result = product(result, square);
            if (p >>> 1 != 0) square = product(square, square);
        }
        return result;
    }

    private static ArithmeticException divisionByZero() { return new ArithmeticException("BigInteger division by zero"); }

    static void division(BigInt dividend, BigInt divisor, BigInt quotient, BigInt remainder) {
        if (divisor.size.length == 0) throw divisionByZero();
        final int[] a = dividend.size, b = divisor.size;
        final boolean up = dividend.negative, down = divisor.negative;
        if (quotient != null) quotient.put(divide(a, b, false), up != down);
        if (remainder != null) remainder.put(divide(a, b, true), up);
    }

    static BigInt modulus(BigInt a, BigInt m) {
        if (m.size.length == 0) throw divisionByZero();
        final BigInt r = of(divide(a.size, m.size, true), a.negative);
        return r.negative ? of(minus(m.size, r.size), false) : r;
    }

    static BigInt modExp(BigInt a, BigInt p, BigInt m) { return of(power(modulus(a, m).size, p.size, m.size), false); }

    static BigInt modInverse(BigInt a, BigInt m) {
        BigInt r = of(m.size, false), next = modulus(a, m), t = new BigInt(), nextT = of(new int[] {1}, false);
        while (next.size.length > 0) {
            final BigInt q = new BigInt(), rest = new BigInt();
            division(r, next, q, rest);
            final BigInt newT = subtraction(t, product(q, nextT));
            t = nextT;
            nextT = newT;
            r = next;
            next = rest;
        }
        if (r.size.length != 1 || r.size[0] != 1) throw new ArithmeticException("BigInteger not invertible");
        return modulus(t, m);
    }

    static BigInt generatePrimeDefault(int bitLength) {
        final java.security.SecureRandom random = new java.security.SecureRandom();
        while (true) {
            final byte[] bytes = new byte[(bitLength + 7) / 8];
            random.nextBytes(bytes);
            final BigInt made = new BigInt();
            made.putBigEndian(bytes, false);
            final int[] bits = Arrays.copyOf(made.size, (bitLength + 31) / 32);
            final int top = (bitLength - 1) % 32;
            bits[bits.length - 1] = bits[bits.length - 1] & (top == 31 ? -1 : (1 << top + 1) - 1) | 1 << top;   // as long as asked
            if (bitLength > 2) bits[0] |= 1;
            made.put(bits, false);
            if (made.isPrime(100)) return made;
        }
    }

    boolean isPrime(int certainty) {   // Miller and Rabin's test
        if (negative || size.length == 0 || size.length == 1 && size[0] == 1) return false;
        final int[] small = {2, 3, 5, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47, 53};
        for (int p : small) {
            if (size.length == 1 && size[0] == p) return true;
            if (remainderByPositiveInt(this, p) == 0) return false;
        }
        final int[] one = {1}, less = of(minus(size, one), false).size;
        int twos = 0;
        while ((less[twos / 32] >>> twos % 32 & 1) == 0) twos++;
        final int[] odd = shift(of(less, false), -twos).size;
        final java.util.Random random = new java.util.Random();
        final int rounds = Math.min(Math.max(certainty / 2, 1), 30);
        for (int round = 0; round < small.length + rounds; round++) {   // the first 13 settle every number below 2^64
            final int[] base = round < small.length ? new int[] {small[round]} : new int[] {random.nextInt() & 0x7fffffff | 64};
            final int[] start = of(divide(base, size, true), false).size;
            if (start.length == 0) continue;   // a multiple of the number says nothing about it
            int[] x = of(power(start, odd, size), false).size;
            if (compare(x, one) == 0 || compare(x, less) == 0) continue;
            boolean composite = true;
            for (int i = 1; i < twos && composite; i++) {
                x = of(divide(multiply(x, x), size, true), false).size;
                composite = compare(x, less) != 0;
            }
            if (composite) return false;
        }
        return true;
    }
}
