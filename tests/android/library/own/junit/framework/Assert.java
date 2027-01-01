package junit.framework;
/** What the tests use of JUnit 3, written for HydrogenVM. */
public class Assert {
    protected Assert() {}
    public static void fail() { throw new AssertionFailedError(""); }
    public static void fail(String m) { throw new AssertionFailedError(m); }
    public static void assertTrue(String m, boolean b) { if (!b) fail(m); }
    public static void assertTrue(boolean b) { if (!b) fail("not true"); }
    public static void assertFalse(String m, boolean b) { if (b) fail(m); }
    public static void assertFalse(boolean b) { if (b) fail("not false"); }
    public static void assertNull(String m, Object o) { if (o != null) fail(m); }
    public static void assertNull(Object o) { if (o != null) fail("not null: " + o); }
    public static void assertNotNull(String m, Object o) { if (o == null) fail(m); }
    public static void assertNotNull(Object o) { if (o == null) fail("null"); }
    public static void assertSame(String m, Object a, Object b) { if (a != b) fail(m); }
    public static void assertSame(Object a, Object b) { if (a != b) fail("not the same: " + a + ", " + b); }
    public static void assertNotSame(String m, Object a, Object b) { if (a == b) fail(m); }
    public static void assertNotSame(Object a, Object b) { if (a == b) fail("the same: " + a); }
    public static void failNotEquals(String m, Object a, Object b) { fail((m == null ? "" : m + " ") + "expected:<" + a + "> but was:<" + b + ">"); }
    public static void assertEquals(String m, Object a, Object b) { if (a == null ? b != null : !a.equals(b)) failNotEquals(m, a, b); }
    public static void assertEquals(Object a, Object b) { assertEquals((String) null, a, b); }
    public static void assertEquals(String m, String a, String b) { assertEquals(m, (Object) a, (Object) b); }
    public static void assertEquals(String a, String b) { assertEquals((String) null, (Object) a, (Object) b); }
    public static void assertEquals(String m, int a, int b) { if (a != b) fail((m == null ? "" : m + " ") + "expected:<" + a + "> but was:<" + b + ">"); }
    public static void assertEquals(int a, int b) { assertEquals(null, a, b); }
    public static void assertEquals(String m, long a, long b) { if (a != b) fail((m == null ? "" : m + " ") + "expected:<" + a + "> but was:<" + b + ">"); }
    public static void assertEquals(long a, long b) { assertEquals(null, a, b); }
    public static void assertEquals(String m, short a, short b) { if (a != b) fail((m == null ? "" : m + " ") + "expected:<" + a + "> but was:<" + b + ">"); }
    public static void assertEquals(short a, short b) { assertEquals(null, a, b); }
    public static void assertEquals(String m, byte a, byte b) { if (a != b) fail((m == null ? "" : m + " ") + "expected:<" + a + "> but was:<" + b + ">"); }
    public static void assertEquals(byte a, byte b) { assertEquals(null, a, b); }
    public static void assertEquals(String m, char a, char b) { if (a != b) fail((m == null ? "" : m + " ") + "expected:<" + a + "> but was:<" + b + ">"); }
    public static void assertEquals(char a, char b) { assertEquals(null, a, b); }
    public static void assertEquals(String m, boolean a, boolean b) { if (a != b) fail((m == null ? "" : m + " ") + "expected:<" + a + "> but was:<" + b + ">"); }
    public static void assertEquals(boolean a, boolean b) { assertEquals(null, a, b); }
    public static void assertEquals(String m, double a, double b, double d) { if (Double.compare(a, b) != 0 && !(Math.abs(a - b) <= d)) fail((m == null ? "" : m + " ") + "expected:<" + a + "> but was:<" + b + ">"); }
    public static void assertEquals(double a, double b, double d) { assertEquals(null, a, b, d); }
    public static void assertEquals(String m, float a, float b, float d) { if (Float.compare(a, b) != 0 && !(Math.abs(a - b) <= d)) fail((m == null ? "" : m + " ") + "expected:<" + a + "> but was:<" + b + ">"); }
    public static void assertEquals(float a, float b, float d) { assertEquals(null, a, b, d); }
}
