package org.apache.harmony.testframework.serialization;
/** Only so that the tests compile: those that write objects to a file are left out of the run. */
public class SerializationTest {
    public interface SerializableAssert { void assertDeserialized(java.io.Serializable initial, java.io.Serializable deserialized); }
    public static final SerializableAssert THROWABLE_COMPARATOR = null;
    public static void verifySelf(Object o) { throw new UnsupportedOperationException(); }
    public static void verifySelf(Object o, SerializableAssert a) { throw new UnsupportedOperationException(); }
    public static void verifyGolden(Object t, Object o) { throw new UnsupportedOperationException(); }
    public static void verifyGolden(Object t, Object o, SerializableAssert a) { throw new UnsupportedOperationException(); }
}
