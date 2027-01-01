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
 * A class for turning a byte stream into a character stream. Data read from the
 * source input stream is converted into characters by either a default or a
 * provided character converter.
 *
 * HydrogenVM: the characters come from TextCodec, a buffer of bytes at a time, in place of a CharsetDecoder.
 */
public class InputStreamReader extends Reader {
    private InputStream in;
    private String charset;

    private final byte[] bytes = new byte[8192];
    private int byteCount;
    private char[] chars = new char[0];
    private int next, charCount;
    private boolean started, endOfInput;
    private final int[] used = new int[1];

    public InputStreamReader(InputStream in) {
        this(in, Charset.defaultCharset());
    }

    public InputStreamReader(InputStream in, final String enc) throws UnsupportedEncodingException {
        super(in);
        if (enc == null) {
            throw new NullPointerException();
        }
        this.in = in;
        try {
            charset = Charset.forName(enc).name();
        } catch (IllegalArgumentException e) {
            throw (UnsupportedEncodingException) new UnsupportedEncodingException(enc).initCause(e);
        }
    }

    public InputStreamReader(InputStream in, Charset charset) {
        super(in);
        this.in = in;
        this.charset = charset.name();
    }

    @Override
    public void close() throws IOException {
        synchronized (lock) {
            if (in != null) {
                in.close();
                in = null;
            }
        }
    }

    public String getEncoding() {
        return in == null ? null : TextCodec.historicalName(charset);
    }

    // Reads until there is a character. False at the end.
    private boolean fill() throws IOException {
        while (next == charCount && !endOfInput) {
            int got = in.read(bytes, byteCount, bytes.length - byteCount);
            if (got == 0) {
                break;
            }
            if (got < 0) {
                endOfInput = true;
            } else {
                byteCount += got;
            }
            if (chars.length == 0) {
                chars = new char[bytes.length + 1];
            }
            next = 0;
            if (!started && byteCount > 1 && charset.equals("UTF-16") && bytes[0] == (byte) 0xff && bytes[1] == (byte) 0xfe) {
                charset = "UTF-16LE";   // which doesn't take the mark itself
                byteCount -= 2;
                System.arraycopy(bytes, 2, bytes, 0, byteCount);
                started = true;
            }
            charCount = TextCodec.decode(charset, bytes, 0, byteCount, !started, endOfInput, chars, used);
            started |= used[0] > 0;
            byteCount -= used[0];
            System.arraycopy(bytes, used[0], bytes, 0, byteCount);
        }
        return next < charCount;
    }

    @Override
    public int read() throws IOException {
        synchronized (lock) {
            checkOpen();
            return fill() ? chars[next++] : -1;
        }
    }

    @Override
    public int read(char[] buffer, int offset, int length) throws IOException {
        synchronized (lock) {
            checkOpen();
            Arrays.checkOffsetAndCount(buffer.length, offset, length);
            if (length == 0) {
                return 0;
            }
            int done = 0;
            while (done < length) {
                if (next == charCount) {
                    try {
                        if (done > 0 && in.available() == 0) {
                            // we could return the result without blocking read
                            break;
                        }
                    } catch (IOException e) {
                        // available didn't work so just try the read
                    }
                    if (!fill()) {
                        break;
                    }
                }
                int count = Math.min(length - done, charCount - next);
                System.arraycopy(chars, next, buffer, offset + done, count);
                next += count;
                done += count;
            }
            return done == 0 ? -1 : done;
        }
    }

    private void checkOpen() throws IOException {
        if (in == null) {
            throw new IOException("InputStreamReader is closed");
        }
    }

    @Override
    public boolean ready() throws IOException {
        synchronized (lock) {
            checkOpen();
            try {
                return next < charCount || byteCount > 0 || in.available() > 0;
            } catch (IOException e) {
                return false;
            }
        }
    }
}
