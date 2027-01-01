// HydrogenVM's own: files by their descriptor, for RandomAccessFile and FileChannel.
package libcore.io;

import java.io.FileDescriptor;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.MappedByteBuffer;
import java.nio.channels.ClosedChannelException;
import java.nio.channels.FileChannel;
import java.nio.channels.FileLock;
import java.nio.channels.NonReadableChannelException;
import java.nio.channels.NonWritableChannelException;
import java.nio.channels.ReadableByteChannel;
import java.nio.channels.WritableByteChannel;
import java.util.Arrays;

public final class EngineFile {
    public static final int O_RDONLY = 0, O_RDWR_CREAT = 1, O_SYNC = 2;

    private static native FileDescriptor open0(String path, int flags);   // null if it can't
    private static native int read0(FileDescriptor fd, byte[] to, int at, int count);   // -1 at the end, -2 if it can't
    private static native int write0(FileDescriptor fd, byte[] from, int at, int count);
    private static native long seek0(FileDescriptor fd, long to, boolean fromHere);
    private static native long length0(FileDescriptor fd);
    private static native boolean setLength0(FileDescriptor fd, long length);
    private static native MappedByteBuffer map0(FileDescriptor fd, long at, int count);
    private static native void close0(FileDescriptor fd);

    private static long good(long answer) throws IOException {
        if (answer < 0) throw new IOException("bad file descriptor, or the file can't do this");
        return answer;
    }

    public static FileDescriptor open(String path, int flags) throws FileNotFoundException {
        FileDescriptor fd = open0(path, flags);
        if (fd == null) throw new FileNotFoundException(path + ": open failed");
        return fd;
    }

    public static int read(FileDescriptor fd, byte[] to, int at, int count) throws IOException {
        Arrays.checkOffsetAndCount(to.length, at, count);
        if (count == 0) return 0;
        int got = read0(fd, to, at, count);
        if (got < -1) good(got);
        return got;
    }

    public static void write(FileDescriptor fd, byte[] from, int at, int count) throws IOException {
        Arrays.checkOffsetAndCount(from.length, at, count);
        while (count > 0) {
            int done = (int) good(write0(fd, from, at, count));
            at += done;
            count -= done;
        }
    }

    public static long position(FileDescriptor fd) throws IOException { return good(seek0(fd, 0, true)); }
    public static void seek(FileDescriptor fd, long to) throws IOException { good(seek0(fd, to, false)); }
    public static long length(FileDescriptor fd) throws IOException { return good(length0(fd)); }
    public static void setLength(FileDescriptor fd, long length) throws IOException { good(setLength0(fd, length) ? 0 : -1); }
    public static void close(FileDescriptor fd) { close0(fd); }
    public static FileChannel both(FileDescriptor fd, boolean writes) { return new Channel(fd, true, writes); }
    public static FileChannel channel(FileDescriptor fd, boolean reads) { return new Channel(fd, reads, !reads); }   // of a stream

    private static final class Channel extends FileChannel {
        private final FileDescriptor fd;
        private final boolean reads, writes;

        Channel(FileDescriptor fd, boolean reads, boolean writes) {
            this.fd = fd;
            this.reads = reads;
            this.writes = writes;
        }

        private void open(boolean reading, boolean writing) throws IOException {
            if (!isOpen()) throw new ClosedChannelException();
            if (reading && !reads) throw new NonReadableChannelException();
            if (writing && !writes) throw new NonWritableChannelException();
        }

        @Override public synchronized int read(ByteBuffer to) throws IOException {
            open(true, false);
            int all = 0;
            byte[] part = new byte[Math.min(to.remaining(), 65536)];
            while (to.hasRemaining()) {
                int got = EngineFile.read(fd, part, 0, Math.min(part.length, to.remaining()));
                if (got < 0) return all == 0 ? -1 : all;
                to.put(part, 0, got);
                all += got;
            }
            return all;
        }

        @Override public synchronized int write(ByteBuffer from) throws IOException {
            open(false, true);
            int all = from.remaining();
            byte[] part = new byte[Math.min(all, 65536)];
            while (from.hasRemaining()) {
                int count = Math.min(part.length, from.remaining());
                from.get(part, 0, count);
                EngineFile.write(fd, part, 0, count);
            }
            return all;
        }

        @Override public synchronized int read(ByteBuffer to, long at) throws IOException {
            if (at < 0) throw new IllegalArgumentException("position < 0");
            open(true, false);
            long here = position();
            EngineFile.seek(fd, at);
            try {
                return read(to);
            } finally {
                EngineFile.seek(fd, here);
            }
        }

        @Override public synchronized int write(ByteBuffer from, long at) throws IOException {
            if (at < 0) throw new IllegalArgumentException("position < 0");
            open(false, true);
            long here = position();
            EngineFile.seek(fd, at);
            try {
                return write(from);
            } finally {
                EngineFile.seek(fd, here);
            }
        }

        @Override public synchronized long read(ByteBuffer[] to, int first, int count) throws IOException {
            Arrays.checkOffsetAndCount(to.length, first, count);
            long all = 0;
            for (int i = first; i < first + count; i++) {
                if (!to[i].hasRemaining()) continue;
                int got = read(to[i]);
                if (got < 0) return all == 0 ? -1 : all;
                all += got;
                if (to[i].hasRemaining()) break;
            }
            return all;
        }

        @Override public synchronized long write(ByteBuffer[] from, int first, int count) throws IOException {
            Arrays.checkOffsetAndCount(from.length, first, count);
            long all = 0;
            for (int i = first; i < first + count; i++) all += write(from[i]);
            return all;
        }

        @Override public long position() throws IOException {
            open(false, false);
            return EngineFile.position(fd);
        }

        @Override public FileChannel position(long to) throws IOException {
            open(false, false);
            if (to < 0) throw new IllegalArgumentException("position < 0");
            EngineFile.seek(fd, to);
            return this;
        }

        @Override public long size() throws IOException {
            open(false, false);
            return EngineFile.length(fd);
        }

        @Override public synchronized FileChannel truncate(long size) throws IOException {
            open(false, true);
            if (size < 0) throw new IllegalArgumentException("size < 0");
            if (size < size()) setLength(fd, size);
            if (position() > size) position(size);
            return this;
        }

        @Override public void force(boolean metadata) throws IOException {
            open(false, false);
            if (writes) fd.sync();
        }

        @Override public synchronized long transferTo(long at, long count, WritableByteChannel to) throws IOException {
            open(true, false);
            if (at < 0 || count < 0) throw new IllegalArgumentException("position or count < 0");
            long all = 0;
            while (all < count) {
                ByteBuffer part = ByteBuffer.allocate((int) Math.min(65536, count - all));
                int got = read(part, at + all);
                if (got <= 0) break;
                part.flip();
                int done = 0;
                while (part.hasRemaining()) {
                    int now = to.write(part);
                    done += now;
                    if (now <= 0) return all + done;
                }
                all += done;
            }
            return all;
        }

        @Override public synchronized long transferFrom(ReadableByteChannel from, long at, long count) throws IOException {
            open(false, true);
            if (at < 0 || count < 0) throw new IllegalArgumentException("position or count < 0");
            if (at > size()) return 0;
            long all = 0;
            while (all < count) {
                ByteBuffer part = ByteBuffer.allocate((int) Math.min(65536, count - all));
                int got = from.read(part);
                if (got <= 0) break;
                part.flip();
                write(part, at + all);
                all += got;
            }
            return all;
        }

        @Override public MappedByteBuffer map(MapMode mode, long at, long count) throws IOException {
            open(mode != MapMode.PRIVATE || reads, mode == MapMode.READ_WRITE);
            if (at < 0 || count < 0 || count > Integer.MAX_VALUE) throw new IllegalArgumentException("position or size");
            if (mode == MapMode.READ_WRITE) throw new IOException("HydrogenVM can't map a file to write to it");
            MappedByteBuffer made = map0(fd, at, (int) count);
            if (made == null) throw new IOException("map failed");
            return made;
        }

        // A game is alone with its files.
        @Override public FileLock lock(long at, long size, boolean shared) throws IOException {
            open(shared, !shared);
            return new Lock(this, at, size, shared);
        }

        @Override public FileLock tryLock(long at, long size, boolean shared) throws IOException { return lock(at, size, shared); }
        @Override protected void implCloseChannel() { close0(fd); }
    }

    private static final class Lock extends FileLock {
        private boolean held = true;
        Lock(FileChannel channel, long at, long size, boolean shared) { super(channel, at, size, shared); }
        @Override public boolean isValid() { return held && channel().isOpen(); }

        @Override public void release() throws IOException {
            if (!channel().isOpen()) throw new ClosedChannelException();
            held = false;
        }
    }
}
