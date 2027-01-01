/*
 *  Licensed to the Apache Software Foundation (ASF) under one or more
 *  contributor license agreements.  See the NOTICE file distributed with
 *  this work for additional information regarding copyright ownership.
 *  The ASF licenses this file to You under the Apache License, Version 2.0
 *  (the "License"); you may not use this file except in compliance with
 *  the License.  You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 *  Unless required by applicable law or agreed to in writing, software
 *  distributed under the License is distributed on an "AS IS" BASIS,
 *  WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 *  See the License for the specific language governing permissions and
 *  limitations under the License.
 */


package java.io;

import java.nio.charset.Charset;
import java.util.Arrays;
import libcore.io.TextCodec;

/**
 * A class for turning a character stream into a byte stream. Data written to
 * the target input stream is converted into bytes by either a default or a
 * provided character converter.
 *
 * HydrogenVM: String.getBytes makes the bytes, in place of a CharsetEncoder.
 */
public class OutputStreamWriter extends Writer {
    private final OutputStream out;
    private final Charset charset;
    private final char[] chars = new char[4096];
    private int count;
    private boolean started, closed;

    public OutputStreamWriter(OutputStream out) {
        this(out, Charset.defaultCharset());
    }

    public OutputStreamWriter(OutputStream out, final String enc) throws UnsupportedEncodingException {
        super(out);
        if (enc == null) {
            throw new NullPointerException();
        }
        this.out = out;
        try {
            charset = Charset.forName(enc);
        } catch (Exception e) {
            throw new UnsupportedEncodingException(enc);
        }
    }

    public OutputStreamWriter(OutputStream out, Charset cs) {
        super(out);
        this.out = out;
        charset = cs;
        cs.name();
    }

    @Override
    public void close() throws IOException {
        synchronized (lock) {
            if (!closed) {
                writeChars(true);
                out.close();
                closed = true;
            }
        }
    }

    @Override
    public void flush() throws IOException {
        synchronized (lock) {
            checkStatus();
            writeChars(false);
            out.flush();
        }
    }

    // The first half of a pair waits for the second one, if there is more to come.
    private void writeChars(boolean last) throws IOException {
        int now = !last && count > 0 && Character.isHighSurrogate(chars[count - 1]) ? count - 1 : count;
        if (now == 0) {
            return;
        }
        // UTF-16 begins with a mark of its byte order, once.
        Charset cs = started && charset.name().equals("UTF-16") ? Charset.forName("UTF-16BE") : charset;
        byte[] bytes = new String(chars, 0, now).getBytes(cs);
        started = true;
        count -= now;
        chars[0] = chars[now == chars.length ? 0 : now];
        out.write(bytes, 0, bytes.length);
    }

    private void checkStatus() throws IOException {
        if (closed) {
            throw new IOException("OutputStreamWriter is closed");
        }
    }

    public String getEncoding() {
        return closed ? null : TextCodec.historicalName(charset.name());
    }

    @Override
    public void write(char[] buffer, int offset, int count) throws IOException {
        synchronized (lock) {
            checkStatus();
            Arrays.checkOffsetAndCount(buffer.length, offset, count);
            while (count > 0) {
                if (this.count == chars.length) {
                    writeChars(false);
                }
                int part = Math.min(count, chars.length - this.count);
                System.arraycopy(buffer, offset, chars, this.count, part);
                this.count += part;
                offset += part;
                count -= part;
            }
        }
    }

    @Override
    public void write(int oneChar) throws IOException {
        synchronized (lock) {
            checkStatus();
            if (count == chars.length) {
                writeChars(false);
            }
            chars[count++] = (char) oneChar;
        }
    }

    @Override
    public void write(String str, int offset, int count) throws IOException {
        synchronized (lock) {
            if (count < 0) {
                throw new StringIndexOutOfBoundsException(count);
            }
            if (str == null) {
                throw new NullPointerException("str == null");
            }
            if ((offset | count) < 0 || offset > str.length() - count) {
                throw new StringIndexOutOfBoundsException(offset);
            }
            checkStatus();
            write(str.substring(offset, offset + count).toCharArray(), 0, count);
        }
    }

    @Override boolean checkError() {
        return out instanceof PrintStream && ((PrintStream) out).checkError();
    }
}
