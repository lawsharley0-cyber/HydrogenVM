package test;

import java.util.List;
import java.util.Map;
import java.util.Timer;
import java.util.TimerTask;
import java.util.concurrent.*;
import java.util.concurrent.atomic.*;
import java.util.concurrent.locks.*;

/**
 * Android's own java.util.concurrent (src/runtime/android/boot) on HydrogenVM's threads. Each check gives a letter; a
 * desktop Java gives them all too: java test.Boot. Rebuild boot.dex with tools/android_boot.py --test.
 */
public class Boot extends android.app.Activity {
    static native void check(int number, boolean good);
    static boolean desktop;
    static int count;

    static void say(boolean good) {
        count++;
        if (desktop) System.out.println(count + " " + good);
        else check(count, good);
    }

    static class Named {
        final int number;
        Named(int number) { this.number = number; }
        @Override public String toString() { return "n" + number; }
    }

    enum Kind {
        HARD, SOFT { @Override public String toString() { return "soft!"; } }
    }

    static final int THREADS = 4, TURNS = 150;
    static int plain;

    static void locks() throws Exception {
        final ReentrantLock lock = new ReentrantLock();
        final CountDownLatch done = new CountDownLatch(THREADS);
        for (int t = 0; t < THREADS; t++)
            new Thread(new Runnable() {
                public void run() {
                    for (int i = 0; i < TURNS; i++) {
                        lock.lock();
                        lock.lock();
                        try {
                            int seen = plain;
                            if (i % 50 == 0) Thread.yield();
                            plain = seen + 1;
                        } finally {
                            lock.unlock();
                            lock.unlock();
                        }
                    }
                    done.countDown();
                }
            }).start();
        done.await();
        say(plain == THREADS * TURNS && !lock.isLocked());
        boolean refused = false;
        try { lock.unlock(); } catch (IllegalMonitorStateException e) { refused = true; }
        say(refused);
    }

    static void queue() throws Exception {
        final ArrayBlockingQueue<Integer> queue = new ArrayBlockingQueue<Integer>(3);
        final AtomicIntegerArray seen = new AtomicIntegerArray(200);
        final CountDownLatch done = new CountDownLatch(2);
        for (int t = 0; t < 2; t++)
            new Thread(new Runnable() {
                public void run() {
                    try {
                        for (int v; (v = queue.take()) >= 0; ) seen.incrementAndGet(v);
                    } catch (InterruptedException e) { return; }
                    done.countDown();
                }
            }).start();
        for (int i = 0; i < 200; i++) queue.put(i);
        queue.put(-1);
        queue.put(-1);
        done.await();
        boolean once = true;
        for (int i = 0; i < 200; i++) once &= seen.get(i) == 1;
        say(once && queue.isEmpty());
        say(queue.poll(20, TimeUnit.MILLISECONDS) == null && queue.offer(1) && queue.offer(2) && queue.offer(3) && !queue.offer(4));
        boolean full = false;
        try { queue.add(5); } catch (IllegalStateException e) { full = true; }
        say(full && queue.contains(2) && queue.remove(2) && queue.size() == 2);
    }

    static void rest() throws Exception {
        PriorityBlockingQueue<Integer> sorted = new PriorityBlockingQueue<Integer>();
        for (int i = 0; i < 40; i++) sorted.add(i * 7 % 40);
        boolean order = true;
        for (int i = 0; i < 40; i++) order &= sorted.take() == i;
        say(order);

        Semaphore two = new Semaphore(2);
        say(two.tryAcquire() && two.tryAcquire() && !two.tryAcquire() && !two.tryAcquire(10, TimeUnit.MILLISECONDS));
        two.release();
        say(two.availablePermits() == 1);

        ReentrantReadWriteLock both = new ReentrantReadWriteLock();
        both.readLock().lock();
        both.readLock().lock();
        say(both.getReadLockCount() == 2 && !both.writeLock().tryLock());
        both.readLock().unlock();
        both.readLock().unlock();
        say(both.writeLock().tryLock() && both.isWriteLockedByCurrentThread());

        AtomicLongArray longs = new AtomicLongArray(3);
        longs.set(1, -5L);
        say(longs.compareAndSet(1, -5L, 1L << 40) && !longs.compareAndSet(1, 0, 1) && longs.get(1) == 1L << 40 && longs.get(2) == 0);
        AtomicReferenceArray<String> names = new AtomicReferenceArray<String>(2);
        String a = "a";
        say(names.compareAndSet(0, null, a) && names.get(0) == a && names.get(1) == null);

        final CountDownLatch ticks = new CountDownLatch(3);
        Timer timer = new Timer();
        timer.schedule(new TimerTask() { public void run() { ticks.countDown(); } }, 5, 5);
        boolean ticked = ticks.await(5, TimeUnit.SECONDS);
        timer.cancel();
        say(ticked);

        // A long piece of work on a thread of its own: more than 50 million steps, which once ended the thread.
        final long[] sum = new long[1];
        Thread worker = new Thread(new Runnable() {
            public void run() {
                long all = 0;
                for (int i = 0; i < 14000000; i++) all += i & 3;
                sum[0] = all;
            }
        });
        worker.start();
        worker.join();
        say(sum[0] == 21000000L);

        boolean gone = false;
        try { Class.forName("test.NotThere"); } catch (ClassNotFoundException e) { gone = true; }
        say(gone && Class.forName("test.Boot") == Boot.class && Class.forName("java.util.ArrayList") != null);

        java.util.Currency euro = java.util.Currency.getInstance("EUR");
        say("EUR".equals(euro.getCurrencyCode()) && euro.getDefaultFractionDigits() == 2
            && "\u20ac".equals(euro.getSymbol(java.util.Locale.GERMANY)) && "$".equals(
                java.util.Currency.getInstance(java.util.Locale.US).getSymbol(java.util.Locale.US)));
        say("a+b%26%C3%A4%2F1".equals(java.net.URLEncoder.encode("a b&\u00e4/1", "UTF-8")));

        java.util.ArrayList<Object> list = new java.util.ArrayList<Object>();
        list.add(new Named(1));
        list.add(java.util.Locale.GERMANY);
        list.add(Kind.SOFT);
        say(("level_" + new Named(7)).equals("level_n7") && ("" + list).equals("[n1, de_DE, soft!]")
            && java.util.Collections.singletonMap("a", list).toString().equals("{a=" + list + "}"));
        say(String.valueOf((Object) Kind.HARD).equals("HARD") && Kind.valueOf("SOFT") == Kind.SOFT && new Object().toString().startsWith("java.lang.Object@"));

        boolean kind = false;
        try { throw new java.net.UnknownHostException("host"); }
        catch (java.io.IOException e) { kind = "host".equals(e.getMessage()); }
        say(kind);

        java.io.StreamTokenizer words = new java.io.StreamTokenizer(new java.io.StringReader("size 12.5 'a b' # no\nend"));
        words.commentChar('#');
        say(words.nextToken() == java.io.StreamTokenizer.TT_WORD && "size".equals(words.sval)
            && words.nextToken() == java.io.StreamTokenizer.TT_NUMBER && words.nval == 12.5 && words.nextToken() == '\'' && "a b".equals(words.sval)
            && words.nextToken() == java.io.StreamTokenizer.TT_WORD && words.lineno() == 2 && words.nextToken() == java.io.StreamTokenizer.TT_EOF);
    }

    static int compared;
    static class Key {
        final int x, y;
        Key(int x, int y) { this.x = x; this.y = y; }
        @Override public int hashCode() { return x * 31 + y; }
        @Override public boolean equals(Object o) { compared++; return o instanceof Key && ((Key) o).x == x && ((Key) o).y == y; }
    }

    /** A map finds a key by its hash, and is as right as it is quick. */
    static void maps() {
        java.util.HashMap<Key, Integer> map = new java.util.HashMap<Key, Integer>();
        for (int i = 0; i < 2000; i++) map.put(new Key(i % 50, i / 50), i);
        boolean right = map.size() == 2000;
        for (int i = 0; i < 2000; i += 3) right &= map.remove(new Key(i % 50, i / 50)) == i;
        for (int i = 0; i < 2000; i++) {
            Integer found = map.get(new Key(i % 50, i / 50));
            right &= i % 3 == 0 ? found == null : found == i;
        }
        for (int i = 0; i < 2000; i += 3) map.put(new Key(i % 50, i / 50), -i);
        for (int i = 0; i < 2000; i++) right &= map.get(new Key(i % 50, i / 50)) == (i % 3 == 0 ? -i : i);
        java.util.Iterator<Key> keys = map.keySet().iterator();
        while (keys.hasNext()) if (keys.next().x != 7) keys.remove();
        say(right && map.size() == 40 && map.containsKey(new Key(7, 3)) && !map.containsKey(new Key(8, 3)));
        say(compared < 2000 * 50);

        java.util.HashMap<Object, String> mixed = new java.util.HashMap<Object, String>();
        java.util.HashSet<String> names = new java.util.HashSet<String>();
        for (int i = 0; i < 300; i++) {
            mixed.put(i, "int");
            mixed.put((long) i, "long");
            mixed.put("" + i, "text");
            names.add("n" + i);
        }
        mixed.put(null, "none");
        right = mixed.size() == 901 && names.size() == 300 && !names.add("n" + 17) && names.contains("n299") && !names.contains("n300");
        right &= mixed.get(250).equals("int") && mixed.get(250L).equals("long") && mixed.get("250").equals("text") && mixed.get(null).equals("none");
        names.clear();
        say(right && !names.contains("n17") && names.add("n17") && names.size() == 1);
    }

    /** Android's own collections: the order, the views and the errors that games count on. */
    static void collections() {
        java.util.LinkedHashMap<String, String> linked = new java.util.LinkedHashMap<String, String>();
        linked.put("alpha", "one");
        linked.put("beta", "two");
        java.util.Iterator<String> names = linked.keySet().iterator();
        boolean right = names.next().equals("alpha") && names.next().equals("beta") && !names.hasNext();
        java.util.Map.Entry<String, String> first = linked.entrySet().iterator().next();
        right &= first.getKey().equals("alpha") && first.setValue("ONE").equals("one");
        say(right && linked.get("alpha").equals("ONE") && linked.values().toString().equals("[ONE, two]"));

        java.util.ArrayDeque<String> deque = new java.util.ArrayDeque<String>();
        deque.push("alpha");
        deque.push("beta");
        say(deque.pop().equals("beta") && deque.peekFirst().equals("alpha") && java.util.Arrays.equals(new byte[] {10, 11, 12}, new byte[] {10, 11, 12})
            && java.util.Collections.singleton("a").contains("a") && !java.util.Collections.singleton("a").contains("b"));

        java.util.TreeMap<String, Integer> tree = new java.util.TreeMap<String, Integer>();
        for (String s : new String[] {"pear", "plum", "fig"}) tree.put(s, s.length());
        say(tree.toString().equals("{fig=3, pear=4, plum=4}") && tree.firstKey().equals("fig") && tree.lastKey().equals("plum")
            && tree.headMap("plum").size() == 2 && tree.ceilingKey("g").equals("pear") && tree.descendingMap().firstKey().equals("plum"));

        java.util.PriorityQueue<String> least = new java.util.PriorityQueue<String>(java.util.Arrays.asList("plum", "fig", "pear"));
        say(least.poll().equals("fig") && least.poll().equals("pear") && least.poll().equals("plum") && least.poll() == null);

        float[] numbers = {2.5f, -1.0f, 0.5f, -0.0f, 0.0f};
        java.util.Arrays.sort(numbers);
        say(java.util.Arrays.toString(numbers).equals("[-1.0, -0.0, 0.0, 0.5, 2.5]") && java.util.Arrays.binarySearch(numbers, 2.5f) == 4);

        java.util.List<Integer> list = new java.util.ArrayList<Integer>(java.util.Arrays.asList(3, 1, 2));
        boolean caught = false;
        try { for (Integer i : list) list.remove(i); } catch (java.util.ConcurrentModificationException e) { caught = true; }
        list = new java.util.ArrayList<Integer>(java.util.Arrays.asList(5, 3, 9, 1, 7));
        java.util.Collections.sort(list, java.util.Collections.reverseOrder());
        say(caught && list.toString().equals("[9, 7, 5, 3, 1]") && list.subList(1, 3).contains(5) && java.util.Collections.max(list) == 9);

        java.util.EnumMap<Kind, String> kinds = new java.util.EnumMap<Kind, String>(Kind.class);
        kinds.put(Kind.SOFT, "s");
        kinds.put(Kind.HARD, "h");
        say(kinds.toString().equals("{HARD=h, soft!=s}") && java.util.EnumSet.allOf(Kind.class).size() == 2
            && java.util.EnumSet.complementOf(java.util.EnumSet.of(Kind.SOFT)).contains(Kind.HARD) && Kind.SOFT.getDeclaringClass() == Kind.class);
    }

    static class Point implements Cloneable {
        int x = 4;
        int[] list = {1, 2};
        Point twin() throws CloneNotSupportedException { return (Point) clone(); }
    }

    /** Numbers, letters and objects of java.lang. */
    static void language() throws Exception {
        Point point = new Point(), twin = point.twin();
        twin.x = 5;
        say(twin != point && point.x == 4 && twin.list == point.list && twin.list.clone() != twin.list);

        say(Boolean.valueOf(true) == Boolean.TRUE && Integer.valueOf(127) == Integer.valueOf(127) && Character.valueOf('a') == Character.valueOf('a')
            && !Integer.valueOf(1000).equals(1000L) && new Integer(5) != new Integer(5) && Integer.valueOf(1000).equals(1000));

        say(Double.toString(0.008567856012638986).equals("0.008567856012638986") && Double.toString(1e7).equals("1.0E7") && ("" + 123456.789f).equals("123456.79")
            && ("" + 1e-5).equals("1.0E-5") && ("" + 100.0).equals("100.0") && ("" + 0.001f).equals("0.001") && ("" + 1f / 3).equals("0.33333334"));

        say("\u00e9cole \u0434\u0430".toUpperCase().equals("\u00c9COLE \u0414\u0410") && "\u00c9".equalsIgnoreCase("\u00e9") && "TITLE".toLowerCase(new java.util.Locale("tr")).equals("t\u0131tle")
            && Character.isLetter('\u00e9') && !Character.isLetter('\u00d7') && Character.isUpperCase('\u0416') && Character.digit('\u0663', 10) == 3);

        say(String.format("%,d|%05d|%-4s|%.2f|%X|%c|%b|%2$d|%,.1f", -1234567, 42, "ab", 3.14159, 255, 'z', true, 12345.67).equals("-1,234,567|00042|ab  |3.14|FF|z|true|42|12,345.7"));
        boolean refused = false;
        try { String.format("%d", "text"); } catch (java.util.IllegalFormatException e) { refused = true; }
        say(refused && String.format("%s %d", null, null).equals("null null"));

        StringBuilder text = new StringBuilder("score: ");
        text.append(7).append('/').append(2.5f).insert(0, true).replace(0, 4, "my ").reverse();
        say(text.toString().equals("5.2/7 :erocs ym") && text.indexOf("7") == 4 && new StringBuffer("ab").insert(1, 12).toString().equals("a12b"));
        say(Integer.decode("-0x1F") == -31 && Long.decode("#ff") == 255 && Short.decode("017") == 15);
        System.setProperty("lives", "9");
        say(Integer.getInteger("lives", 3) == 9 && Integer.getInteger("none", 3) == 3 && System.getProperty("none", "x").equals("x")
            && System.getProperties().containsKey("lives") && "9".equals(System.clearProperty("lives")) && System.getProperty("lives") == null);
        Object grid = java.lang.reflect.Array.newInstance(int.class, new int[] {2, 3});
        java.lang.reflect.Array.set(java.lang.reflect.Array.get(grid, 1), 2, 7);
        Object[] points = (Object[]) java.lang.reflect.Array.newInstance(new Object[0].getClass().getComponentType(), 2);
        points[0] = new Point();
        say(((int[][]) grid)[1][2] == 7 && java.lang.reflect.Array.getInt(((int[][]) grid)[1], 2) == 7 && points.clone().length == 2
            && java.lang.reflect.Array.getLength(java.lang.reflect.Array.newInstance(Point.class, 4)) == 4);
        say((int) 1e20 == Integer.MAX_VALUE && new Double(1e20).intValue() == Integer.MAX_VALUE && new Float(Float.NaN).intValue() == 0);
    }

    /** Saves and levels in JSON, and settings in a properties file. */
    static void files() throws Exception {
        org.json.JSONObject save = new org.json.JSONObject("{\"name\": \"Ann\", \"coins\": 250, \"levels\": [1, 2.5, true, null], \"at\": {\"x\": -3}}");
        org.json.JSONArray levels = save.getJSONArray("levels");
        boolean right = save.getString("name").equals("Ann") && save.getInt("coins") == 250 && levels.length() == 4 && levels.getDouble(1) == 2.5
            && levels.isNull(3) && save.getJSONObject("at").getInt("x") == -3 && !save.has("lives") && save.optInt("lives", 3) == 3;
        save.put("coins", 300).put("tag", "a\"b");
        org.json.JSONObject again = new org.json.JSONObject(save.toString());
        say(right && again.getInt("coins") == 300 && again.getString("tag").equals("a\"b") && again.keys().hasNext());
        boolean refused = false;
        try { new org.json.JSONObject("{\"a\": "); } catch (org.json.JSONException e) { refused = true; }
        say(refused);

        java.util.Properties settings = new java.util.Properties();
        settings.load(new java.io.ByteArrayInputStream("# sound\nvolume = 7\nname: A\\u0042\nlong=one \\\n  two\n".getBytes("UTF-8")));
        say(settings.getProperty("volume").equals("7") && settings.getProperty("name").equals("AB") && settings.getProperty("long").equals("one two")
            && settings.getProperty("none", "x").equals("x") && settings.size() == 3);
    }

    public static class Hero {
        public float speed = 1.5f;
        private int lives;
        static final long SCORE = 7;
        transient Object cache;
        public Hero() { this(3); }
        public Hero(int lives) { this.lives = lives; }
        public static String join(String text, int number, long big, float part) { return text + number + big + part; }
        public int lives() { return lives; }
        protected void lose() { throw new IllegalStateException("none left"); }
    }
    public static class Knight extends Hero implements Runnable {
        public Knight() { super(5); }
        @Override public int lives() { return super.lives() + 1; }
        public void run() { }
    }

    /** Games and their libraries look up methods and fields by name, to read levels and saves. */
    static void reflection() throws Exception {
        java.lang.reflect.Method join = Hero.class.getMethod("join", String.class, int.class, long.class, float.class);
        say(join.invoke(null, "a", 1, 2, 0.5f).equals("a120.5") && join.getReturnType() == String.class && join.getParameterTypes()[2] == long.class
            && join.toString().equals("public static java.lang.String test.Boot$Hero.join(java.lang.String,int,long,float)"));
        Hero knight = new Knight();
        say(Hero.class.getMethod("lives").invoke(knight).equals(6) && Knight.class.getMethod("run").invoke(knight) == null
            && Knight.class.getMethod("join", String.class, int.class, long.class, float.class).equals(join));
        boolean wrapped = false, missing = false, hidden = false, wrong = false;
        try { Hero.class.getDeclaredMethod("lose").invoke(knight); }
        catch (java.lang.reflect.InvocationTargetException e) { wrapped = e.getCause() instanceof IllegalStateException && e.getCause().getMessage().equals("none left"); }
        try { Hero.class.getMethod("win"); } catch (NoSuchMethodException e) { missing = true; }
        try { Knight.class.getMethod("lose"); } catch (NoSuchMethodException e) { hidden = true; }
        try { join.invoke(null, "a", 1L, 2, 0.5f); } catch (IllegalArgumentException e) { wrong = true; }
        say(wrapped && missing && hidden && wrong);

        java.lang.reflect.Field lives = Hero.class.getDeclaredField("lives"), speed = Knight.class.getField("speed");
        lives.setAccessible(true);
        lives.setInt(knight, 9);
        speed.set(knight, 4f);
        say(lives.get(knight).equals(9) && knight.speed == 4f && speed.getType() == float.class && lives.getLong(knight) == 9 && lives.getDeclaringClass() == Hero.class);
        int transients = 0, statics = 0, all = 0;
        for (java.lang.reflect.Field field : Hero.class.getDeclaredFields()) {
            ++all;
            if (java.lang.reflect.Modifier.isTransient(field.getModifiers())) ++transients;
            if (java.lang.reflect.Modifier.isStatic(field.getModifiers()) && field.getLong(null) == 7) ++statics;
        }
        boolean none = false;
        try { Hero.class.getField("lives"); } catch (NoSuchFieldException e) { none = true; }
        say(all == 4 && transients == 1 && statics == 1 && none);
        say(Hero.class.getConstructor(int.class).newInstance(2).lives() == 2 && Knight.class.getConstructors().length == 1 && Hero.class.getConstructors().length == 2
            && Hero.class.getDeclaredConstructor().newInstance().lives() == 3);
        Object text = String.class.getMethod("valueOf", Object.class).invoke(null, 5);
        StackTraceElement[] made = new IllegalStateException().getStackTrace(), divided = {};
        int zero = all - 4;
        try { all /= zero; } catch (ArithmeticException e) { divided = e.getStackTrace(); }
        boolean here = false;
        for (StackTraceElement one : Thread.currentThread().getStackTrace()) here |= one.getMethodName().equals("reflection");
        say(made[0].getMethodName().equals("reflection") && made[0].getClassName().equals("test.Boot") && made.length > 1
            && divided.length > 1 && divided[0].getMethodName().equals("reflection") && here);
        java.util.HashMap<Object, String> byClass = new java.util.HashMap<Object, String>();
        byClass.put(Hero.class, "hero");
        say(text.equals("5") && Integer.class.getMethod("parseInt", String.class).invoke(null, "12").equals(12) && "hero".equals(byClass.get(new Hero().getClass())));
    }

    /** Models and textures are read through these: the order of the bytes, the position and the limit. */
    static abstract class Deck<T extends Comparable<T>> {
        List<Key> cards;
        Map<String, List<? extends T>> piles;
        T[] hand;
        abstract List<T> deal(Map<String, T> from);
    }
    static abstract class Hand extends Deck<String> implements Comparable<Hand> {}

    static String last(Object type) { return type.toString().replaceAll("[a-zA-Z.]*[.$]", "").replace("class ", ""); }

    static void generics() throws Exception {
        final java.lang.reflect.ParameterizedType cards = (java.lang.reflect.ParameterizedType) Deck.class.getDeclaredField("cards").getGenericType();
        say(cards.getRawType() == List.class && cards.getActualTypeArguments()[0] == Key.class);
        say(last(Deck.class.getDeclaredField("piles").getGenericType()).equals("Map<String, List<? extends T>>"));
        say(Deck.class.getDeclaredField("hand").getGenericType() instanceof java.lang.reflect.GenericArrayType);
        final java.lang.reflect.Method deal = Deck.class.getDeclaredMethod("deal", Map.class);
        say(last(deal.getGenericReturnType()).equals("List<T>") && last(deal.getGenericParameterTypes()[0]).equals("Map<String, T>"));
        say(Key.class.getDeclaredFields()[0].getGenericType() instanceof Class);
        say(((java.lang.reflect.ParameterizedType) Hand.class.getGenericSuperclass()).getActualTypeArguments()[0] == String.class
            && last(Hand.class.getGenericInterfaces()[0]).equals("Comparable<Hand>"));
        say(Deck.class.getTypeParameters().length == 1 && Deck.class.getTypeParameters()[0].getName().equals("T") && Key.class.getTypeParameters().length == 0);
        String told = "";
        try { final Object text = "ace"; told = "" + (Integer) text; } catch (ClassCastException e) { told = e.getMessage(); }
        say(told.contains("java.lang.String cannot be cast to ") && told.contains("java.lang.Integer"));
        final SynchronousQueue<String> hands = new SynchronousQueue<String>();
        final Thread giver = new Thread(new Runnable() { public void run() { try { hands.put("card"); } catch (InterruptedException e) {} } });
        giver.start();
        say("card".equals(hands.poll(5, TimeUnit.SECONDS)) && !hands.offer("nobody waits"));
    }

    static void sparse() {
        final android.util.SparseArray<String> some = new android.util.SparseArray<String>();
        for (int i = 9; i > 0; i -= 2) some.put(i, "n" + i);
        some.remove(5);
        say(some.size() == 4 && some.keyAt(0) == 1 && some.valueAt(3).equals("n9") && some.indexOfKey(7) == 2 && some.get(5, "none").equals("none"));
        final android.util.LongSparseArray<String> far = new android.util.LongSparseArray<String>();
        far.put(1L << 40, "far");
        say(far.get(1L << 40).equals("far") && far.get(0) == null);
        if (desktop) { say(true); return; }   // it asks Android's LinkedHashMap for more than a desktop's has
        final android.util.LruCache<String, String> last = new android.util.LruCache<String, String>(2);
        last.put("a", "1"); last.put("b", "2"); last.get("a"); last.put("c", "3");
        say(last.get("a") != null && last.get("b") == null && last.size() == 2);
    }

    static void buffers() {
        java.nio.ByteBuffer bytes = java.nio.ByteBuffer.allocate(32);
        bytes.putInt(0x01020304).putShort((short) -2).putFloat(1.5f).putLong(1L << 40).putDouble(-0.25).flip();
        boolean right = bytes.remaining() == 26 && bytes.get(0) == 1 && bytes.getInt() == 0x01020304 && bytes.getShort() == -2 && bytes.getFloat() == 1.5f
            && bytes.getLong() == 1L << 40 && bytes.getDouble() == -0.25 && !bytes.hasRemaining();
        boolean under = false;
        try { bytes.getShort(); } catch (java.nio.BufferUnderflowException e) { under = true; }
        say(right && under);
        bytes.clear();
        bytes.order(java.nio.ByteOrder.LITTLE_ENDIAN);
        say(bytes.getInt(0) == 0x04030201 && bytes.duplicate().order() == java.nio.ByteOrder.BIG_ENDIAN && bytes.array().length == 32);

        float[] points = {1, 2, 3, 4};
        java.nio.FloatBuffer wrapped = java.nio.FloatBuffer.wrap(points);
        wrapped.put(1, 20f);
        float[] read = new float[2];
        wrapped.get();
        wrapped.get(read);
        say(points[1] == 20f && read[0] == 20f && read[1] == 3f && wrapped.remaining() == 1);

        java.nio.FloatBuffer direct = java.nio.ByteBuffer.allocateDirect(16).order(java.nio.ByteOrder.nativeOrder()).asFloatBuffer();
        direct.put(points).position(0);
        java.nio.ShortBuffer indices = java.nio.ByteBuffer.allocateDirect(8).order(java.nio.ByteOrder.nativeOrder()).asShortBuffer();
        indices.put(new short[] {9, 1, 2, 3, 9}, 1, 3);
        indices.flip();
        boolean over = false;
        try { direct.put(points).put(1f); } catch (java.nio.BufferOverflowException e) { over = true; }
        say(over && direct.get(3) == 4f && indices.limit() == 3 && indices.get(2) == 3);

        java.nio.ByteBuffer part = java.nio.ByteBuffer.wrap(new byte[] {1, 2, 3, 4, 5});
        part.get();
        part.mark();
        part.get();
        part.reset();
        java.nio.ByteBuffer rest = part.slice();
        part.compact();
        say(rest.capacity() == 4 && part.position() == 4 && part.get(0) == 2 && java.nio.CharBuffer.wrap(new char[] {'h', 'i'}).toString().equals("hi"));
    }

    static void executors() throws Exception {
        ExecutorService two = Executors.newFixedThreadPool(2);
        final AtomicInteger sum = new AtomicInteger();
        java.util.ArrayList<Callable<Integer>> jobs = new java.util.ArrayList<Callable<Integer>>();
        for (int i = 1; i <= 20; ++i) {
            final int n = i;
            jobs.add(new Callable<Integer>() { public Integer call() { return sum.addAndGet(n) > 0 ? n * n : 0; } });
        }
        int squares = 0;
        for (Future<Integer> done : two.invokeAll(jobs)) squares += done.get();
        say(squares == 2870 && sum.getAndSet(7) == 210 && sum.get() == 7);

        Future<String> name = two.submit(new Callable<String>() {
            public String call() { return Thread.currentThread().getName(); }
        });
        Future<?> fails = two.submit(new Runnable() { public void run() { throw new IllegalStateException("no"); } });
        boolean said = false;
        try { fails.get(); } catch (ExecutionException e) { said = e.getCause() instanceof IllegalStateException; }
        say(name.get().startsWith("pool-") && said);
        two.shutdown();
        boolean refused = false;
        try { two.execute(new Runnable() { public void run() {} }); } catch (RejectedExecutionException e) { refused = true; }
        boolean ended = two.awaitTermination(5, TimeUnit.SECONDS);
        say(refused && ended && two.isTerminated());

        ScheduledExecutorService later = Executors.newScheduledThreadPool(1);
        final java.util.List<String> order = java.util.Collections.synchronizedList(new java.util.ArrayList<String>());
        later.schedule(new Runnable() { public void run() { order.add("b"); } }, 60, TimeUnit.MILLISECONDS);
        ScheduledFuture<?> first = later.schedule(new Runnable() { public void run() { order.add("a"); } }, 10, TimeUnit.MILLISECONDS);
        final CountDownLatch three = new CountDownLatch(3);
        ScheduledFuture<?> again = later.scheduleAtFixedRate(new Runnable() { public void run() { three.countDown(); } }, 0, 5, TimeUnit.MILLISECONDS);
        say(three.await(5, TimeUnit.SECONDS) && again.cancel(false) && again.isCancelled());
        first.get();
        later.shutdown();   // what waits for its time still runs
        say(later.awaitTermination(5, TimeUnit.SECONDS) && order.toString().equals("[a, b]"));
    }

    static class Runner extends Thread {
        String seen;
        Runner(Runnable work) { super(work, "own"); }
        public void run() { super.run(); seen = Thread.currentThread() == this ? getName() : "other"; }
    }

    static void threads() throws Exception {
        final int[] ran = {0};
        Runner own = new Runner(new Runnable() { public void run() { ++ran[0]; } });
        say(!own.isAlive() && !own.isInterrupted() && Thread.currentThread() == Thread.currentThread() && Thread.currentThread().isAlive());
        own.start();
        own.join();
        boolean twice = false;
        try { own.start(); } catch (IllegalThreadStateException e) { twice = true; }
        say(ran[0] == 1 && own.seen.equals("own") && !own.isAlive() && twice);

        // interrupt() ends a sleep, a wait and a park.
        final Object lock = new Object();
        final String[] ended = {"", "", ""};
        Thread sleeps = new Thread() { public void run() { try { Thread.sleep(60000); } catch (InterruptedException e) { ended[0] = "sleep" + isInterrupted(); } } };
        Thread waits = new Thread() { public void run() { synchronized (lock) { try { lock.wait(); } catch (InterruptedException e) { ended[1] = "wait" + Thread.holdsLock(lock); } } } };
        Thread parks = new Thread() { public void run() { while (!isInterrupted()) LockSupport.park(); ended[2] = "park" + Thread.interrupted() + Thread.interrupted(); } };
        for (Thread one : new Thread[] {sleeps, waits, parks}) one.start();
        Thread.sleep(20);
        for (Thread one : new Thread[] {sleeps, waits, parks}) { one.interrupt(); one.join(20000); }
        say(ended[0].equals("sleepfalse") && ended[1].equals("waittrue") && ended[2].equals("parktruefalse"));

        LockSupport.unpark(Thread.currentThread());   // before the park: it doesn't wait then
        LockSupport.park();
        say(Thread.currentThread().getThreadGroup() != null && new Thread("x").toString().contains("x,"));
    }

    static void all() {
        try {
            locks();
            queue();
            rest();
            maps();
            collections();
            language();
            files();
            buffers();
            reflection();
            executors();
            threads();
            generics();
            sparse();
        } catch (Exception e) {
            say(false);
        }
        if (!desktop) check(0, count == 80);
    }

    static int created;

    public void onCreate(android.os.Bundle state) {
        getApplication().registerActivityLifecycleCallbacks(new android.app.Application.ActivityLifecycleCallbacks() {
            public void onActivityCreated(android.app.Activity activity, android.os.Bundle saved) { if (activity instanceof Boot) created++; }
            public void onActivityStarted(android.app.Activity activity) {}
            public void onActivityResumed(android.app.Activity activity) {}
            public void onActivityPaused(android.app.Activity activity) {}
            public void onActivityStopped(android.app.Activity activity) {}
            public void onActivitySaveInstanceState(android.app.Activity activity, android.os.Bundle saved) {}
            public void onActivityDestroyed(android.app.Activity activity) {}
        });
        super.onCreate(state);
        say(created == 1 && getActionBar() == null);
        all();
    }

    public static void main(String[] args) {
        desktop = true;
        say(true);   // onCreate's own
        all();
    }
}
