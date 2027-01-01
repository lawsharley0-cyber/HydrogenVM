// HydrogenVM's own: what java.io's object streams ask Android's runtime for, and the classes that the engine itself has
// (they have no fields in Java), as Android saves them.
package libcore.io;

import java.io.File;
import java.io.ObjectStreamField;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;
import java.util.UUID;

public final class EngineObjects {
    /** A new object of a class, of which only the constructor without arguments of `from`, a class above it, has run. */
    public static native Object make(Class<?> type, Class<?> from);
    /** "(I)V" of a Method or Constructor, "I" of a Field. */
    public static native String signature(Object member);
    public static native boolean hasClinit(Class<?> type);
    /** Whether a class is Java code: of the game, or of Android and in the boot library. */
    public static native boolean isJava(Class<?> type);

    private static final class Form {
        final long uid;
        final boolean more;   // it has a writeObject
        final Object[] fields;   // name, type, name, type
        Form(long uid, boolean more, Object... fields) { this.uid = uid; this.more = more; this.fields = fields; }
    }

    private static final HashMap<Class<?>, Form> FORMS = new HashMap<Class<?>, Form>();
    static {
        FORMS.put(Boolean.class, new Form(-3665804199014368530L, false, "value", boolean.class));
        FORMS.put(Number.class, new Form(-8742448824652078965L, false));
        FORMS.put(Byte.class, new Form(-7183698231559129828L, false, "value", byte.class));
        FORMS.put(Character.class, new Form(3786198910865385080L, false, "value", char.class));
        FORMS.put(Short.class, new Form(7515723908773894738L, false, "value", short.class));
        FORMS.put(Integer.class, new Form(1360826667806852920L, false, "value", int.class));
        FORMS.put(Long.class, new Form(4290774380558885855L, false, "value", long.class));
        FORMS.put(Float.class, new Form(-2671257302660747028L, false, "value", float.class));
        FORMS.put(Double.class, new Form(-9172774392245257468L, false, "value", double.class));
        FORMS.put(UUID.class, new Form(-4856846361193249489L, false, "leastSigBits", long.class, "mostSigBits", long.class));
        FORMS.put(File.class, new Form(301077366599181567L, true, "path", String.class));
        FORMS.put(Locale.class, new Form(9149081749638150636L, true, "country", String.class, "hashcode", int.class, "language", String.class, "variant", String.class));
    }

    public static boolean holds(Class<?> type) { return FORMS.containsKey(type); }
    public static long uid(Class<?> type) { return FORMS.get(type).uid; }

    public static boolean writesMore(Class<?> type) {
        Form form = FORMS.get(type);
        return form != null && form.more;
    }

    public static ObjectStreamField[] fields(Class<?> type) {
        Object[] fields = FORMS.get(type).fields;
        ObjectStreamField[] out = new ObjectStreamField[fields.length / 2];
        for (int i = 0; i < out.length; i++) out[i] = new ObjectStreamField((String) fields[2 * i], (Class<?>) fields[2 * i + 1]);
        return out;
    }

    public static Object get(Object of, String field) {
        if (of instanceof UUID) return field.equals("leastSigBits") ? ((UUID) of).getLeastSignificantBits() : ((UUID) of).getMostSignificantBits();
        if (of instanceof File) return ((File) of).getPath();
        if (of instanceof Locale) {
            Locale locale = (Locale) of;
            return field.equals("country") ? locale.getCountry() : field.equals("language") ? locale.getLanguage() : field.equals("variant") ? locale.getVariant() : (Object) Integer.valueOf(-1);
        }
        return of;
    }

    public static Object build(Class<?> type, Map<String, Object> values) throws java.io.InvalidObjectException {
        try {
            if (type == UUID.class) return new UUID((Long) values.get("mostSigBits"), (Long) values.get("leastSigBits"));
            if (type == File.class) return new File((String) values.get("path"));
            if (type == Locale.class) return new Locale((String) values.get("language"), (String) values.get("country"), (String) values.get("variant"));
        } catch (NullPointerException missing) {
            throw new java.io.InvalidObjectException(type.getName());
        }
        Object value = values.get("value");
        if (value == null || value.getClass() != type) throw new java.io.InvalidObjectException(type.getName());
        return value;
    }
}
