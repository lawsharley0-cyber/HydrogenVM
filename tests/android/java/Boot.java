package test;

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
    }

    static void all() {
        try {
            locks();
            queue();
            rest();
        } catch (Exception e) {
            say(false);
        }
        if (!desktop) check(0, count == 20);
    }

    public void onCreate(android.os.Bundle state) { all(); }

    public static void main(String[] args) {
        desktop = true;
        all();
    }
}
