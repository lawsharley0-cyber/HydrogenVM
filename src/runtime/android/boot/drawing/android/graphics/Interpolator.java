/*
 * Copyright (C) 2007 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package android.graphics;

import android.os.SystemClock;

public class Interpolator {

    public Interpolator(int valueCount) {
        mValueCount = valueCount;
        mFrameCount = 2;
        native_instance = nativeConstructor(valueCount, 2);
    }
    
    public Interpolator(int valueCount, int frameCount) {
        mValueCount = valueCount;
        mFrameCount = frameCount;
        native_instance = nativeConstructor(valueCount, frameCount);
    }
    
    /**
     * Reset the Interpolator to have the specified number of values and an
     * implicit keyFrame count of 2 (just a start and end). After this call the
     * values for each keyFrame must be assigned using setKeyFrame().
     */
    public void reset(int valueCount) {
        reset(valueCount, 2);
    }
    
    /**
     * Reset the Interpolator to have the specified number of values and
     * keyFrames. After this call the values for each keyFrame must be assigned
     * using setKeyFrame().
     */
    public void reset(int valueCount, int frameCount) {
        mValueCount = valueCount;
        mFrameCount = frameCount;
        nativeReset(native_instance, valueCount, frameCount);
    }
    
    public final int getKeyFrameCount() {
        return mFrameCount;
    }
    
    public final int getValueCount() {
        return mValueCount;
    }
    
    /**
     * Assign the keyFrame (specified by index) a time value and an array of key
     * values (with an implicity blend array of [0, 0, 1, 1] giving linear
     * transition to the next set of key values).
     * 
     * @param index The index of the key frame to assign
     * @param msec The time (in mililiseconds) for this key frame. Based on the
     *        SystemClock.uptimeMillis() clock
     * @param values Array of values associated with theis key frame
     */
    public void setKeyFrame(int index, int msec, float[] values) {
        setKeyFrame(index, msec, values, null);
    }

    /**
     * Assign the keyFrame (specified by index) a time value and an array of key
     * values and blend array.
     * 
     * @param index The index of the key frame to assign
     * @param msec The time (in mililiseconds) for this key frame. Based on the
     *        SystemClock.uptimeMillis() clock
     * @param values Array of values associated with theis key frame
     * @param blend (may be null) Optional array of 4 blend values
     */
    public void setKeyFrame(int index, int msec, float[] values, float[] blend) {
        if (index < 0 || index >= mFrameCount) {
            throw new IndexOutOfBoundsException();
        }
        if (values.length < mValueCount) {
            throw new ArrayStoreException();
        }
        if (blend != null && blend.length < 4) {
            throw new ArrayStoreException();
        }
        nativeSetKeyFrame(native_instance, index, msec, values, blend);
    }
    
    /**
     * Set a repeat count (which may be fractional) for the interpolator, and
     * whether the interpolator should mirror its repeats. The default settings
     * are repeatCount = 1, and mirror = false.
     */
    public void setRepeatMirror(float repeatCount, boolean mirror) {
        if (repeatCount >= 0) {
            nativeSetRepeatMirror(native_instance, repeatCount, mirror);
        }
    }
    
    public enum Result {
        NORMAL,
        FREEZE_START,
        FREEZE_END
    }

    /**
     * Calls timeToValues(msec, values) with the msec set to now (by calling
     * (int)SystemClock.uptimeMillis().)
     */
    public Result timeToValues(float[] values) {
        return timeToValues((int)SystemClock.uptimeMillis(), values);
    }

    /**
     * Given a millisecond time value (msec), return the interpolated values and
     * return whether the specified time was within the range of key times
     * (NORMAL), was before the first key time (FREEZE_START) or after the last
     * key time (FREEZE_END). In any event, computed values are always returned.
     * 
     * @param msec The time (in milliseconds) used to sample into the
     *        Interpolator. Based on the SystemClock.uptimeMillis() clock
     * @param values Where to write the computed values (may be NULL).
     * @return how the values were computed (even if values == null)
     */
    public Result timeToValues(int msec, float[] values) {
        if (values != null && values.length < mValueCount) {
            throw new ArrayStoreException();
        }
        switch (nativeTimeToValues(native_instance, msec, values)) {
            case 0: return Result.NORMAL;
            case 1: return Result.FREEZE_START;
            default: return Result.FREEZE_END;
        }
    }
    
    @Override
    protected void finalize() throws Throwable {
        nativeDestructor(native_instance);
    }
    
    private int mValueCount;
    private int mFrameCount;
    private int native_instance;

    // HydrogenVM: by the rules of Skia's SkInterpolator.
    private int[] times;
    private float[][] values, blends;
    private float repeat;
    private boolean mirror;

    private int nativeConstructor(int valueCount, int frameCount) {
        nativeReset(0, valueCount, frameCount);
        return 0;
    }
    private void nativeDestructor(int native_instance) {}
    private void nativeReset(int native_instance, int valueCount, int frameCount) {
        times = new int[frameCount];
        values = new float[frameCount][valueCount];
        blends = new float[frameCount][];
        repeat = 1;
        mirror = false;
    }
    private void nativeSetKeyFrame(int native_instance, int index, int msec, float[] all, float[] blend) {
        times[index] = msec;
        System.arraycopy(all, 0, values[index], 0, mValueCount);
        blends[index] = blend == null ? null : blend.clone();
    }
    private void nativeSetRepeatMirror(int native_instance, float repeatCount, boolean back) {
        repeat = repeatCount;
        mirror = back;
    }
    private static float cubic(float a, float b, float t) {
        return 3 * a * (1 - t) * (1 - t) * t + 3 * b * (1 - t) * t * t + t * t * t;
    }
    private int nativeTimeToValues(int native_instance, int msec, float[] out) {
        int result = 0;
        final int last = mFrameCount - 1;
        long time = msec;
        final long whole = (long) times[last] - times[0];
        if (repeat != 1 && whole > 0) {
            long in = time - times[0];
            if (in >= (long) (repeat * whole)) {
                result = 2;
                in = (long) (repeat * whole);
            }
            if (in > 0) {
                final long round = in / whole;
                in %= whole;
                if (mirror && round % 2 != 0) in = whole - in;
            }
            time = in + times[0];
        }
        int next = 0;
        while (next <= last && times[next] < time) ++next;
        if (next > last) {
            next = last;
            result = 2;
            time = times[last];
        } else if (next == 0 && times[0] > time) {
            result = 1;
            time = times[0];
        }
        if (out == null) return result;
        if (times[next] == time) {
            System.arraycopy(values[next], 0, out, 0, mValueCount);
            return result;
        }
        float part = (float) (time - times[next - 1]) / (times[next] - times[next - 1]);
        final float[] blend = blends[next - 1];
        if (blend != null) {
            float low = 0, high = 1;
            for (int i = 0; i < 20; ++i) {
                final float middle = (low + high) / 2;
                if (cubic(blend[0], blend[2], middle) < part) low = middle; else high = middle;
            }
            part = cubic(blend[1], blend[3], low);
        }
        for (int i = 0; i < mValueCount; ++i) out[i] = values[next - 1][i] + (values[next][i] - values[next - 1][i]) * part;
        return result;
    }
}
