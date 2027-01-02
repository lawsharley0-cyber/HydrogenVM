package hvm.screens;

import java.io.*;
import java.math.BigDecimal;
import java.math.BigInteger;
import java.nio.ByteBuffer;
import java.nio.channels.FileChannel;
import java.util.*;

/**
 * How a game saves: whole objects (ObjectOutputStream), records in the middle of a file (RandomAccessFile), channels and
 * PrintStream. A desktop Java gives every check too: java hvm.screens.Save DIR. SAVED is what it wrote, so a save made on a phone
 * is read here and the other way round. Rebuild with tools/android_boot.py --screens.
 */
public class Save extends android.app.Activity {
    static boolean desktop;
    static int count;

    static void say(String what, boolean good) {
        count++;
        if (desktop) System.out.println((good ? "ok   " : "FAIL ") + what);
        else {
            if (!good) android.util.Log.e("Save", "check " + count + ": " + what);
            Screens.check(count, good);
        }
    }

    enum Kind { SWORD, BOW { @Override int power() { return 7; } }; int power() { return 3; } }

    static class Thing implements Serializable {   // without a serialVersionUID: Java makes one from all that the class has
        static int made;
        protected int number = 5;
        private transient String kept = "not saved";
        String name;
        Thing(String name) { this.name = name; made++; }
        public long twice(int by, String[] words) throws IOException { return 2L * by; }
        private void secret() { }
    }

    static class Plain {   // not Serializable: its constructor runs when a save is read
        int lives = 3;
        Plain() { lives = 9; }
    }

    static class Hero extends Plain implements Serializable {
        private static final long serialVersionUID = 42;
        private final String name;
        private final int[] score = {1, -2, 300000};
        private final Integer level = 12;
        private final Object[] all = {1L << 40, 2.5, 1.5f, 'x', true, (byte) -3, (short) 700, null, "two\u00e9\u20ac"};
        private final Kind kind = Kind.BOW;
        private final Map<String, Object> bag = new LinkedHashMap<String, Object>();
        private final List<Hero> friends = new ArrayList<Hero>();
        private transient int seen = 4;
        private int version;

        Hero(String name) { this.name = name; }

        private void writeObject(ObjectOutputStream out) throws IOException {
            out.defaultWriteObject();
            out.writeInt(77);
            out.writeUTF("more");
        }

        private void readObject(ObjectInputStream in) throws IOException, ClassNotFoundException {
            in.defaultReadObject();
            version = in.readInt();
            if (!in.readUTF().equals("more")) throw new InvalidObjectException("more");
        }
    }

    static class Own implements Externalizable {
        int x;
        public Own() { }
        Own(int x) { this.x = x; }
        public void writeExternal(ObjectOutput out) throws IOException { out.writeInt(x); out.writeObject("own"); }
        public void readExternal(ObjectInput in) throws IOException, ClassNotFoundException { x = in.readInt(); if (!"own".equals(in.readObject())) x = -1; }
    }

    static class One implements Serializable {
        private static final long serialVersionUID = 1;
        static final One ONLY = new One();
        private Object readResolve() { return ONLY; }
    }

    static class Bad implements Serializable {
        final Plain no = new Plain();
    }

    static Hero hero() {
        Hero a = new Hero("Ada"), b = new Hero("Bo");
        a.lives = 1;
        a.friends.add(b);
        b.friends.add(a);
        a.bag.put("gold", new BigInteger("123456789012345678901234567890"));
        a.bag.put("price", new BigDecimal("-12.340"));
        a.bag.put("when", new Date(1234567890123L));
        a.bag.put("id", new UUID(5, -6));
        a.bag.put("where", new File("/a/b"));
        a.bag.put("names", new TreeSet<String>(Arrays.asList("z", "a")));
        a.bag.put("map", new HashMap<Integer, String>(Collections.singletonMap(3, "three")));
        a.bag.put("thing", new Thing("box"));
        a.bag.put("type", Thing.class);
        a.bag.put("grid", new byte[][] {{1, 2}, {3}});
        a.bag.put("kinds", EnumSet.of(Kind.SWORD));
        a.bag.put("own", new Own(6));
        a.bag.put("one", One.ONLY);
        return a;
    }

    static boolean same(Object made) {
        Hero a = (Hero) made, b = a.friends.get(0);
        Map<String, Object> bag = a.bag;
        boolean basics = a.name.equals("Ada") && a.lives == 9 && a.seen == 0 && a.version == 77 && Arrays.equals(a.score, new int[] {1, -2, 300000})
                && a.level == 12 && a.kind == Kind.BOW && a.kind.power() == 7 && Arrays.equals(a.all, new Hero("").all);
        boolean round = b.name.equals("Bo") && b.friends.get(0) == a && b.bag.isEmpty();
        Thing thing = (Thing) bag.get("thing");
        boolean things = bag.get("gold").equals(new BigInteger("123456789012345678901234567890")) && bag.get("price").equals(new BigDecimal("-12.340"))
                && bag.get("when").equals(new Date(1234567890123L)) && bag.get("id").equals(new UUID(5, -6)) && bag.get("where").equals(new File("/a/b"))
                && bag.get("names").toString().equals("[a, z]") && bag.get("map").toString().equals("{3=three}") && thing.name.equals("box")
                && thing.number == 5 && thing.kept == null && bag.get("type") == Thing.class && ((byte[][]) bag.get("grid"))[1][0] == 3
                && ((Own) bag.get("own")).x == 6 && bag.get("one") == One.ONLY;
        String order = bag.keySet().toString();
        return basics && round && things && order.startsWith("[gold, price, when, id,");
    }

    static byte[] bytes(Object of) throws IOException {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        ObjectOutputStream objects = new ObjectOutputStream(out);
        objects.writeObject(of);
        objects.writeInt(5);
        objects.close();
        return out.toByteArray();
    }

    static Object read(byte[] from) throws Exception {
        ObjectInputStream in = new ObjectInputStream(new ByteArrayInputStream(from));
        Object made = in.readObject();
        if (in.readInt() != 5) throw new IOException("what comes after");
        in.close();
        return made;
    }

    static String hex(byte[] from) {
        StringBuilder out = new StringBuilder();
        for (byte b : from) out.append(Character.forDigit(b >> 4 & 15, 16)).append(Character.forDigit(b & 15, 16));
        return out.toString();
    }

    static byte[] unhex(String from) {
        byte[] out = new byte[from.length() / 2];
        for (int i = 0; i < out.length; i++) out[i] = (byte) Integer.parseInt(from.substring(2 * i, 2 * i + 2), 16);
        return out;
    }

    // Without the classes of which Android's own have other fields than a desktop Java's.
    static Object[] shared() {
        return new Object[] {new Thing("box"), 1, 2L, 'c', "text", new int[] {1, 2}, Kind.SWORD, Kind.BOW, new Date(5), new Own(6), One.ONLY, new String[] {"a", "a"}, true, 1.5, Thing.class, new UUID(5, -6), new ArrayList<Integer>(Arrays.asList(1, 2))};
    }

    static boolean fails(Object of, Class<?> with) {
        try {
            bytes(of);
            return false;
        } catch (Exception e) {
            return e.getClass() == with;
        }
    }

    static void objects(File dir) throws Exception {
        say("a game's objects are saved and read, with what points at each other", same(read(bytes(hero()))));
        say("a save made by a desktop Java is read", same(read(unhex(SaveData.HERO))));
        say("and the same objects give the same bytes here", hex(bytes(shared())).equals(SaveData.SHARED));
        say("what can't be saved says so", fails(new Bad(), NotSerializableException.class) && fails(new Object[] {1, new Object()}, NotSerializableException.class));
        byte[] old = bytes(new Hero("x"));
        int at = 0;
        while (!(old[at] == 0 && old[at + 1] == 0 && old[at + 7] == 42 && old[at + 6] == 0)) at++;
        old[at + 7] = 43;
        boolean told = false;
        try {
            read(old);
        } catch (InvalidClassException e) {
            told = true;
        }
        say("a save of another version of the class is refused", told);
        File file = new File(dir, "objects.sav");
        ObjectOutputStream out = new ObjectOutputStream(new BufferedOutputStream(new FileOutputStream(file)));
        out.writeObject(hero());
        out.writeUnshared("u");
        out.reset();
        out.writeLong(9);
        out.close();
        ObjectInputStream in = new ObjectInputStream(new BufferedInputStream(new FileInputStream(file)));
        say("through a file", same(in.readObject()) && in.readUnshared().equals("u") && in.readLong() == 9 && in.read() == -1);
        in.close();
    }

    static void files(File dir) throws Exception {
        File file = new File(dir, "scores.bin");
        file.delete();
        RandomAccessFile f = new RandomAccessFile(file, "rw");
        for (int i = 0; i < 10; i++) f.writeInt(i * 1000);
        f.seek(12);
        f.writeInt(-5);
        f.seek(8);
        say("a record in the middle of a file", f.readInt() == 2000 && f.readInt() == -5 && f.getFilePointer() == 16 && f.length() == 40);
        f.setLength(20);
        f.seek(20);
        f.writeUTF("h\u00e9llo");
        f.writeDouble(1.25);
        f.writeBoolean(true);
        f.writeBytes("line one\r\nline two\n");
        f.seek(20);
        say("numbers, words and lines", f.readUTF().equals("h\u00e9llo") && f.readDouble() == 1.25 && f.readBoolean() && f.readLine().equals("line one") && f.readLine().equals("line two") && f.readLine() == null && f.read() == -1);
        boolean ended = false;
        try {
            f.readInt();
        } catch (EOFException e) {
            ended = true;
        }
        FileChannel channel = f.getChannel();
        ByteBuffer two = ByteBuffer.allocate(8);
        channel.position(8);
        int got = channel.read(two);
        two.flip();
        say("the end is the end, and a channel is at the file's place", ended && got == 8 && two.getInt() == 2000 && two.getInt() == -5 && f.getFilePointer() == 16);
        f.close();
        boolean closed = false;
        try {
            f.read();
        } catch (IOException e) {
            closed = true;
        }
        boolean missing = false, folder = false;
        try {
            new RandomAccessFile(new File(dir, "none.bin"), "r");
        } catch (FileNotFoundException e) {
            missing = true;
        }
        try {
            new FileOutputStream(dir);
        } catch (FileNotFoundException e) {
            folder = true;
        }
        RandomAccessFile reads = new RandomAccessFile(file, "r");
        boolean readOnly = false;
        try {
            reads.write(1);
        } catch (IOException e) {
            readOnly = true;
        }
        reads.close();
        say("a closed file, a missing one, one to read only and a folder say so", closed && missing && folder && readOnly);

        Counted own = new Counted(file);   // a game's own stream over the engine's, read as a whole array
        byte[] start = new byte[8];
        int all = own.read(start);
        InputStream above = own;
        say("a game's own file stream reads arrays", all == 8 && own.read() >= 0 && above.read(start) > 0 && own.parts >= 2);
        InputStream named = new Named(file);   // one that leaves reading to the engine
        say("and so does one that only has a name", named.read(start) == 8 && named.skip(1) == 1);
        named.close();
        own.close();

        File copy = new File(dir, "copy.bin");
        FileInputStream in = new FileInputStream(file);
        FileOutputStream out = new FileOutputStream(copy);
        FileChannel from = in.getChannel(), to = out.getChannel();
        long moved = from.transferTo(0, from.size(), to);
        ByteBuffer map = from.map(FileChannel.MapMode.READ_ONLY, 4, 12);
        int first = map.getInt();
        out.write(9);
        from.close();
        to.close();
        in.close();
        out.close();
        say("a file is copied through channels, and mapped", moved == file.length() && copy.length() == moved + 1 && first == 1000 && map.remaining() == 8);
    }

    static void streams(File dir) throws Exception {
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        PrintStream print = new PrintStream(bytes, true, "UTF-8");
        print.print("a");
        print.print(1);
        print.print('\u00e9');
        print.print(true);
        print.print(2.5);
        print.print((Object) null);
        print.printf(Locale.US, "%05.1f|%s", 3.14159, Arrays.asList(1, 2));
        print.append("!").println();
        say("PrintStream", bytes.toString("UTF-8").equals("a1\u00e9true2.5null003.1|[1, 2]!" + System.getProperty("line.separator")) && !print.checkError());
        PrintStream old = System.out;
        ByteArrayOutputStream caught = new ByteArrayOutputStream();
        System.setOut(new PrintStream(caught));
        System.out.print("caught");
        System.setOut(old);
        System.out.println("a line for the log: " + 5);
        System.err.print((Object) "and one to ");
        System.err.println("the other");
        new Exception("shown").printStackTrace(new PrintStream(caught));
        say("System.out goes where the game says", caught.toString().startsWith("caughtjava.lang.Exception: shown") && System.out == old);

        PushbackInputStream push = new PushbackInputStream(new SequenceInputStream(new ByteArrayInputStream(new byte[] {1, 2}), new ByteArrayInputStream(new byte[] {3})), 2);
        int one = push.read();
        push.unread(7);
        LineNumberReader lines = new LineNumberReader(new StringReader("a\r\nb\rc\n\nd"));
        StringBuilder all = new StringBuilder();
        for (String line = lines.readLine(); line != null; line = lines.readLine()) all.append(line).append(lines.getLineNumber()).append(',');
        say("streams one after another, and pushed back", one == 1 && push.read() == 7 && push.read() == 2 && push.read() == 3 && push.read() == -1 && all.toString().startsWith("a1,b2,c3,4,d"));

        ByteArrayOutputStream record = new ByteArrayOutputStream();
        DataOutputStream data = new DataOutputStream(new BufferedOutputStream(record));
        data.writeUTF("G\u00fc"); data.write(9); data.write(new byte[] {1, 2, 3}, 1, 2); data.writeChars("z"); data.writeDouble(-1); data.writeLong(7);
        int size = data.size();
        data.close();
        DataInputStream back = new DataInputStream(new BufferedInputStream(new ByteArrayInputStream(record.toByteArray())));
        say("words and numbers through a DataOutputStream", size == 26 && record.size() == 26 && back.readUTF().equals("G\u00fc") && back.read() == 9 && back.readShort() == 0x203
                && back.readChar() == 'z' && back.readDouble() == -1 && back.readLong() == 7 && back.read() == -1);

        final PipedInputStream end = new PipedInputStream();
        final PipedOutputStream start = new PipedOutputStream(end);
        Thread writes = new Thread() {
            @Override public void run() {
                try {
                    for (int i = 0; i < 3000; i++) start.write(i);
                    start.close();
                } catch (IOException e) {
                    throw new RuntimeException(e);
                }
            }
        };
        writes.start();
        int sum = 0, count = 0;
        for (int b = end.read(); b != -1; b = end.read(), count++) sum += b;
        writes.join();
        say("a pipe between two threads", count == 3000 && sum == 11 * 32640 + 183 * 184 / 2);
    }

    // Gives three bytes at a time, so that letters are cut in the middle.
    static class Crumbs extends FilterInputStream {
        Crumbs(byte[] all) { super(new ByteArrayInputStream(all)); }
        @Override public int read(byte[] to, int at, int count) throws IOException { return super.read(to, at, Math.min(count, 3)); }
        @Override public int available() { return 0; }
    }

    // A reader of the game's own, as one that decodes its files.
    static class Shifted extends Reader {
        private final String text;
        private int at;
        Shifted(String text) { this.text = text; }
        @Override public int read(char[] to, int from, int count) {
            if (at == text.length()) return -1;
            to[from] = (char) (text.charAt(at++) - 1);
            return 1;
        }
        @Override public void close() {}
    }

    static String read(Reader from) throws IOException {
        StringBuilder out = new StringBuilder();
        for (int c = from.read(); c != -1; c = from.read()) out.append((char) c);
        from.close();
        return out.toString();
    }

    static void text(File dir) throws Exception {
        String words = "Gr\u00fc\u00dfe, \u20ac5 \u65e5\u672c \ud83d\ude00!";
        String[] sets = {"UTF-8", "UTF-16", "UTF-16LE", "UTF-16BE"};
        int[] sizes = {words.getBytes("UTF-8").length, 2 + 2 * words.length(), 2 * words.length(), 2 * words.length()};
        boolean good = true;
        for (int i = 0; i < sets.length; i++) {
            byte[] bytes = words.getBytes(sets[i]);
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            Writer w = new OutputStreamWriter(out, sets[i]);
            for (int k = 0; k < words.length(); k++) { w.write(words.charAt(k)); if (k % 5 == 0) w.flush(); }
            w.close();
            good &= bytes.length == sizes[i] && Arrays.equals(bytes, out.toByteArray()) && new String(bytes, sets[i]).equals(words)
                    && read(new InputStreamReader(new Crumbs(bytes), sets[i])).equals(words) && out.toString(sets[i]).equals(words);
        }
        say("text in UTF-8 and UTF-16, in crumbs", good && read(new InputStreamReader(new Crumbs(new byte[] {-1, -2, 65, 0, 66, 1}), "UTF-16")).equals("A\u0142"));

        byte[] latin = "\u00fc\u20ac\ud83d\ude00z".getBytes("latin1");
        say("sets of one byte a letter", hex(latin).equals("fc3f3f7a") && new String(latin, 0, 1, "ISO-8859-1").equals("\u00fc") && hex("\u20ac\u00fc".getBytes("windows-1252")).equals("80fc")
                && new String(new byte[] {(byte) 0x80}, "Cp1252").equals("\u20ac") && hex("a\u00fc".getBytes("US-ASCII")).equals("613f") && hex("\u20ac".getBytes("ISO-8859-15")).equals("a4"));

        boolean refused = false, unknown = false;
        try { "a".getBytes("no-such-set"); } catch (UnsupportedEncodingException e) { refused = true; }
        try { java.nio.charset.Charset.forName("no-such-set"); } catch (java.nio.charset.UnsupportedCharsetException e) { unknown = true; }
        java.nio.charset.Charset latin1 = java.nio.charset.Charset.forName("latin1");
        say("a character set by its name", refused && unknown && latin1.name().equals("ISO-8859-1") && latin1.equals(java.nio.charset.Charset.forName("ISO-8859-1")) && hex("\u00fc".getBytes(latin1)).equals("fc")
                && java.nio.charset.Charset.isSupported("utf-8") && !java.nio.charset.Charset.isSupported("no-such-set") && java.nio.charset.Charset.defaultCharset().name().equals("UTF-8"));
        say("bytes that are no UTF-8", new String(new byte[] {65, -61, 40, -30, -126, 66, -19, -96, -128, -1, -16}, "UTF-8").equals("A\ufffd(\ufffdB\ufffd\ufffd\ufffd"));

        BufferedReader lines = new BufferedReader(new Shifted("b\u000bc\u000e\u000bd"), 2);
        lines.mark(10);
        String first = lines.readLine();
        lines.reset();
        say("a reader of the game's own", first.equals("a") && lines.readLine().equals("a") && lines.readLine().equals("b") && lines.readLine().equals("c") && lines.readLine() == null);

        File file = new File(dir, "log.txt");
        PrintWriter log = new PrintWriter(new BufferedWriter(new FileWriter(file)));
        log.printf(Locale.US, "%d of %s%n", 3, "4");
        log.print('\u00fc'); log.println(1.5f); log.println(new char[] {'x', 'y'}); log.append("end").println();
        new IllegalStateException("lost", new IOException("disk")).printStackTrace(log);
        log.close();
        String all = read(new FileReader(file));
        say("a log with an exception in it", all.startsWith("3 of 4\n\u00fc1.5\nxy\nend\njava.lang.IllegalStateException: lost\n\tat hvm.screens.Save.text(") && all.contains("\nCaused by: java.io.IOException: disk\n\t... "));
        StringWriter into = new StringWriter();
        new RuntimeException("seen").printStackTrace(new PrintWriter(into, true));
        say("an exception as text", into.toString().startsWith("java.lang.RuntimeException: seen\n\tat hvm.screens.Save.text("));
    }

    static String sum(String algorithm, byte[] all) throws Exception {
        java.security.MessageDigest whole = java.security.MessageDigest.getInstance(algorithm), parts = java.security.MessageDigest.getInstance(algorithm);
        for (int at = 0, step = 1; at < all.length; at += step, step = step * 2 % 197) {
            if (at == 7) parts = (java.security.MessageDigest) parts.clone();
            parts.update(all, at, Math.min(step, all.length - at));
        }
        String out = hex(whole.digest(all));
        return out.equals(hex(parts.digest())) && out.equals(hex(whole.digest(all))) && whole.getDigestLength() * 2 == out.length() ? out.substring(0, 16) : "parts differ";
    }

    static void sums(File dir) throws Exception {
        byte[] abc = {'a', 'b', 'c'}, many = new byte[1000];
        for (int i = 0; i < many.length; i++) many[i] = (byte) (i * 7);
        String all = "", shorts = "";
        for (String name : new String[] {"MD5", "SHA", "SHA-1", "SHA-256", "SHA-384", "SHA-512"}) {
            all += sum(name, abc) + sum(name, many);
            for (int length = 50; length < 130; length += 3) shorts += sum(name, Arrays.copyOf(many, length));
        }
        boolean unknown = false;
        try { java.security.MessageDigest.getInstance("no-such-sum"); } catch (java.security.NoSuchAlgorithmException e) { unknown = true; }
        say("checksums: " + all.hashCode() + " " + shorts.hashCode(), unknown && all.hashCode() == SUMS && shorts.hashCode() == SHORTS && all.startsWith("900150983cd24fb0"));
        java.security.DigestInputStream in = new java.security.DigestInputStream(new ByteArrayInputStream(abc), java.security.MessageDigest.getInstance("MD5"));
        while (in.read() != -1) { }
        say("a checksum of what is read", hex(in.getMessageDigest().digest()).equals("900150983cd24fb0d6963f7d28e17f72"));
    }
    private static final int SUMS = -1913228246, SHORTS = 161303872;   // what a desktop Java gives

    static void all(File dir) {
        try {
            sums(dir);
        } catch (Throwable e) {
            e.printStackTrace();
            say("sums: " + e, false);
        }
        try {
            text(dir);
        } catch (Throwable e) {
            e.printStackTrace();
            say("text: " + e, false);
        }
        try {
            objects(dir);
        } catch (Throwable e) {
            e.printStackTrace();
            say("objects: " + e, false);
        }
        try {
            files(dir);
        } catch (Throwable e) {
            e.printStackTrace();
            say("files: " + e, false);
        }
        try {
            streams(dir);
        } catch (Throwable e) {
            e.printStackTrace();
            say("streams: " + e, false);
        }
    }

    static class Named extends FileInputStream {
        Named(File file) throws IOException { super(file); }
    }

    static class Counted extends FileInputStream {
        int parts;
        Counted(File file) throws IOException { super(file); }
        @Override public int read(byte[] to, int at, int count) throws IOException { ++parts; return super.read(to, at, count); }
    }

    @Override protected void onCreate(android.os.Bundle state) {
        super.onCreate(state);
        System.loadLibrary("main");
        all(getFilesDir());
        Screens.check(0, count == 27);
        finish();
    }

    public static void main(String[] args) throws Exception {
        desktop = true;
        if (args.length > 1) {   // writes SaveData.java
            System.out.println("package hvm.screens;\n\n// Written by a desktop Java: java hvm.screens.Save DIR write\nfinal class SaveData {\n    static final String HERO = \"" + hex(bytes(hero())) + "\";\n    static final String SHARED = \"" + hex(bytes(shared())) + "\";\n}");
            return;
        }
        all(new File(args[0]));
    }
}
