package android.media;

/** What a sound is for. */
public final class AudioAttributes {
    public static final int CONTENT_TYPE_UNKNOWN = 0, CONTENT_TYPE_SPEECH = 1, CONTENT_TYPE_MUSIC = 2, CONTENT_TYPE_MOVIE = 3, CONTENT_TYPE_SONIFICATION = 4;
    public static final int USAGE_UNKNOWN = 0, USAGE_MEDIA = 1, USAGE_VOICE_COMMUNICATION = 2, USAGE_ALARM = 4, USAGE_NOTIFICATION = 5, USAGE_NOTIFICATION_RINGTONE = 6, USAGE_ASSISTANCE_SONIFICATION = 13, USAGE_GAME = 14;
    private int usage, content, flags;
    private AudioAttributes() {}
    public int getUsage() { return usage; }
    public int getContentType() { return content; }
    public int getFlags() { return flags; }
    public int getVolumeControlStream() { return stream(); }
    int stream() {
        switch (usage) {
            case USAGE_VOICE_COMMUNICATION: return AudioManager.STREAM_VOICE_CALL;
            case USAGE_ALARM: return AudioManager.STREAM_ALARM;
            case USAGE_NOTIFICATION: return AudioManager.STREAM_NOTIFICATION;
            case USAGE_NOTIFICATION_RINGTONE: return AudioManager.STREAM_RING;
            case USAGE_ASSISTANCE_SONIFICATION: return AudioManager.STREAM_SYSTEM;
            default: return AudioManager.STREAM_MUSIC;
        }
    }
    public static class Builder {
        private final AudioAttributes one = new AudioAttributes();
        public Builder() {}
        public Builder(AudioAttributes from) { one.usage = from.usage; one.content = from.content; one.flags = from.flags; }
        public Builder setUsage(int usage) { one.usage = usage; return this; }
        public Builder setContentType(int type) { one.content = type; return this; }
        public Builder setFlags(int flags) { one.flags |= flags; return this; }
        public Builder setLegacyStreamType(int stream) {
            one.usage = stream == AudioManager.STREAM_VOICE_CALL ? USAGE_VOICE_COMMUNICATION : stream == AudioManager.STREAM_ALARM ? USAGE_ALARM
                : stream == AudioManager.STREAM_NOTIFICATION ? USAGE_NOTIFICATION : stream == AudioManager.STREAM_RING ? USAGE_NOTIFICATION_RINGTONE
                : stream == AudioManager.STREAM_SYSTEM ? USAGE_ASSISTANCE_SONIFICATION : USAGE_MEDIA;
            return this;
        }
        public AudioAttributes build() { return new Builder(one).one; }
    }
}
