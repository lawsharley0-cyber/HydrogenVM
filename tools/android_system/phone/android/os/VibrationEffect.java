package android.os;

/** What the phone's motor does, from Android 8 on: as times of rest and movement. How strong it is counts as on or off. */
public class VibrationEffect {
    public static final int DEFAULT_AMPLITUDE = -1, EFFECT_CLICK = 0, EFFECT_DOUBLE_CLICK = 1, EFFECT_TICK = 2, EFFECT_HEAVY_CLICK = 5;

    final long[] pattern;
    final int repeat;
    private VibrationEffect(long[] pattern, int repeat) { this.pattern = pattern; this.repeat = repeat; }

    public static VibrationEffect createOneShot(long milliseconds, int amplitude) {
        if (milliseconds <= 0) throw new IllegalArgumentException("duration must be positive");
        return new VibrationEffect(new long[] {0, milliseconds}, -1);
    }
    public static VibrationEffect createWaveform(long[] timings, int repeat) { return new VibrationEffect(timings.clone(), repeat); }
    public static VibrationEffect createWaveform(long[] timings, int[] amplitudes, int repeat) {
        if (timings.length != amplitudes.length) throw new IllegalArgumentException("timing and amplitude arrays must be of equal length");
        final long[] all = new long[2 * timings.length];   // each time as a rest and a movement, one of them empty
        for (int i = 0; i < timings.length; i++) all[2 * i + (amplitudes[i] != 0 ? 1 : 0)] = timings[i];
        return new VibrationEffect(all, repeat < 0 ? repeat : 2 * repeat);
    }
    public static VibrationEffect createPredefined(int effect) {
        switch (effect) {
            case EFFECT_CLICK: return createOneShot(20, DEFAULT_AMPLITUDE);
            case EFFECT_DOUBLE_CLICK: return new VibrationEffect(new long[] {0, 20, 80, 20}, -1);
            case EFFECT_TICK: return createOneShot(10, DEFAULT_AMPLITUDE);
            case EFFECT_HEAVY_CLICK: return createOneShot(35, DEFAULT_AMPLITUDE);
            default: throw new IllegalArgumentException("Unknown effect " + effect);
        }
    }
}
