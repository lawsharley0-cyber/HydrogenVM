// HydrogenVM — audio: decoding of the file formats iOS games ship (WAV, CAF,
// AIFF, MP3) and the software mixer every audio API plays through.
//
// The mixer is the single place sound comes out of. OpenAL sources,
// AVAudioPlayer, system sounds and audio queues each own voices in it; the
// platform pulls mixed 44.1 kHz stereo float from Mixer::render() on its audio
// thread (an AVAudioSourceNode on iOS). Every voice resamples on its own, so
// sounds at different rates, pitches and volumes overlap freely.
#pragma once
#include "SoundEffect.hpp"
#include <array>
#include <cstddef>
#include <cstdint>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace Hydrogen::Runtime { class Corruptor; }
namespace Hydrogen::Runtime::Audio {

struct DecodedAudio {
    int sampleRate = 44100;
    int channels = 2;              // of the source; stereoPcm is always stereo
    double duration = 0.0;
    std::vector<int16_t> stereoPcm;   // interleaved L, R
    // True when the codec could not be decoded here (AAC in a build without a host
    // decoder) and stereoPcm is silence of the file's real length. The game keeps its
    // timing and does not take the failure path an undecodable file would send it down.
    bool silent = false;
    uint32_t codec = 0;   // the source's format id ('aac ', 'lpcm', ...) when known
};

// An MP3 stream as AudioFile presents it: compressed packets, one per MPEG frame. Apps that
// decode through an AudioQueue (FMOD in Unity games) read these packets and enqueue them.
struct Mp3Packets {
    int sampleRate = 44100;
    int channels = 2;
    uint32_t framesPerPacket = 1152;              // 1152 for MPEG-1, 576 for MPEG-2 and 2.5
    std::vector<std::pair<uint32_t, uint32_t>> packets;   // offset in the file, byte size
    uint32_t maxPacketSize = 0;
    uint32_t dataOffset = 0;                      // of the first audio packet
    uint64_t dataBytes = 0;                       // sum of the packet sizes
    // AudioFilePacketTableInfo ('pnfo'): audible length and the encoder's delay / padding,
    // from a LAME-compatible Xing or Info tag when the file has one. AudioFile reports
    // these, not the raw MPEG length (frames * 1152).
    uint64_t validFrames = 0;
    int32_t primingFrames = 0;
    int32_t remainderFrames = 0;
};
// Indexes a layer III stream: skips an ID3v2 tag and a Xing/Info header frame, stops at the
// first thing that is not a frame of the same rate and channel count. False if there is no
// such stream. Fills the packet-table fields from a LAME/Xing tag when present.
bool indexMp3(const uint8_t* data, size_t n, Mp3Packets& out);
// Decodes MP3 packets as they arrive, keeping the decoder's state between calls.
struct Mp3Stream;
std::shared_ptr<Mp3Stream> mp3StreamNew();
// Decodes the whole frames in [data, data+n), appending interleaved stereo (mono is doubled);
// returns the stream's sample rate, or 0 if nothing decoded.
int mp3StreamDecode(Mp3Stream& s, const uint8_t* data, size_t n, std::vector<int16_t>& stereoOut);

// WAV (PCM 8/16/24/32-bit, float, mono/stereo 4-bit IMA ADPCM), CAF (LPCM, IMA4), AIFF/AIFC, MP3.
// Unknown formats give no samples and an estimated duration.
DecodedAudio decode(const uint8_t* data, size_t n);

// One decoder cursor, owned by one player or file reader. PCM output is
// always interleaved stereo, with mono extended to both channels.
class AudioSource {
public:
    virtual ~AudioSource() = default;
    int sampleRate() const { return sampleRate_; }
    int channels() const { return channels_; }
    uint64_t frames() const { return frames_; }
    virtual size_t read(uint64_t first, int16_t* stereo, size_t frames) = 0;

protected:
    AudioSource(int rate, int channels, uint64_t frames)
        : sampleRate_(rate), channels_(channels), frames_(frames) {}

private:
    int sampleRate_, channels_;
    uint64_t frames_;
};

// Returns null for a small file or an unsupported streaming codec. The caller
// may fall back to decode(). A successful memory open takes ownership of bytes.
std::shared_ptr<AudioSource> openStream(const std::string& path);
std::shared_ptr<AudioSource> openStream(std::vector<uint8_t>& bytes);

// A fixed-size read cache with one extra sample for interpolation at a boundary.
class SourceWindow {
public:
    bool pair(AudioSource&, uint64_t first, int16_t (&current)[2], int16_t (&next)[2], bool loop = false);

private:
    static constexpr size_t kFrames = 4096;
    std::array<int16_t, (kFrames + 1) * 2> samples_;
    uint64_t start_ = 0;
    size_t count_ = 0;
    int16_t first_[2] = {};
    bool haveFirst_ = false;
};

using Pcm = std::shared_ptr<const std::vector<int16_t>>;   // interleaved stereo

struct VoiceParams {
    float gain = 1.0f;
    float pan = 0.0f;     // -1 left .. +1 right
    float pitch = 1.0f;   // playback rate multiplier
    bool loop = false;    // file or PCM voices: repeat forever
};

class Mixer {
public:
    static constexpr int kRate = 44100;
    // Opt-in, per guest. Retain handles only, never encode on the audio thread.
    struct Captured { Pcm pcm; int rate; };
    std::vector<Captured> collectSounds(bool enable);

    // A voice that plays `pcm` (recorded at `rate`) once, or looping.
    // autoRelease: forget the voice when it ends (fire-and-forget sounds).
    uint32_t play(Pcm pcm, int rate, const VoiceParams& p, double startSeconds = 0, bool autoRelease = false);
    uint32_t playSource(std::shared_ptr<AudioSource> source, const VoiceParams& p, double startSeconds = 0);
    // A voice fed with queued buffers (OpenAL buffer queues, audio queues).
    // It starves (plays silence) when the queue runs out.
    // finishedMix: the game mixes music and effects itself and hands over the result.
    // onlyLikely: it looks like that, until likelyMixesAreMusic() says that it was the game's music all along.
    uint32_t createStream(const VoiceParams& p, bool finishedMix = true, bool onlyLikely = false);
    void likelyMixesAreMusic();
    void enqueue(uint32_t voice, Pcm pcm, int rate, uint64_t tag);
    // Tags of buffers that finished playing, oldest first (and forgets them).
    std::vector<uint64_t> takeProcessed(uint32_t voice, size_t max = SIZE_MAX);
    size_t processedCount(uint32_t voice) const;
    size_t queuedCount(uint32_t voice) const;   // not yet finished, including the current one

    void setParams(uint32_t voice, const VoiceParams& p);
    void setPaused(uint32_t voice, bool paused);
    void stop(uint32_t voice);       // drops everything queued (counted as processed)
    void release(uint32_t voice);    // stop and forget
    bool playing(uint32_t voice) const;   // has audio left and isn't paused
    double positionSeconds(uint32_t voice) const;   // in the current buffer, for a queued stream
    // A queued stream's time since it started (or was last stopped): every finished buffer plus
    // the position in the current one. What AudioQueueGetCurrentTime's sample time counts.
    double streamSeconds(uint32_t voice) const;
    void seekSeconds(uint32_t voice, double t);
    void setMasterGain(float g);
    // The player's own levels for a game's music and its effects; 1 is how the game has it, and a change fades in. Music:
    // streams, and sounds of 8 s or more. A short loop is an effect (an engine, rain). A finished mix can't be taken apart
    // and stays as it is: Stats::finishedMixVoices says whether the game plays one.
    void setPlayerLevels(float music, float effects);
    // Whether another app is playing music, which some games ask before they start their own.
    void setOtherMusic(bool playing) { otherMusic_.store(playing, std::memory_order_relaxed); }
    bool otherMusic() const { return otherMusic_.load(std::memory_order_relaxed); }
    // Slow motion and fast forward: everything plays that much slower or faster, and deeper or higher, as on a tape.
    void setSpeed(double times) { speed_.store(float(times), std::memory_order_relaxed); }
    void setEffect(SoundEffect::Kind kind) { effect_.set(kind); }   // over all of it (SoundEffect.hpp)
    void setCorruptor(Corruptor* c) { corruptor_.store(c, std::memory_order_release); }
    void setAllPaused(bool paused);   // app in the background: silence everything, keep positions
    void stopAll();

    // Mixes `frames` frames at kRate into separate left/right channels. Peaks of the summed bus
    // are limited to just under full scale with a smoothly released gain (no hard clipping); a mix
    // that stays under that ceiling passes through unchanged.
    void render(float* left, float* right, size_t frames);

    // What the app actually made audible (before the player's own volume), for
    // tests. Music = streams, looping voices and sounds of 8 s or more; effects =
    // the rest, and also a sharp energy rise on a stream that already had an
    // audible bed (a game that mixes effects into one OpenAL queue). A voice
    // counts once, the first time it is heard; a mixed-in rise can additionally
    // count as an effect voice. Onset detection is reporting only and does not
    // change the mixed samples.
    struct Stats {
        uint64_t framesRendered = 0, audibleFrames = 0, musicFrames = 0, effectFrames = 0;
        uint32_t musicVoices = 0, effectVoices = 0;
        uint32_t finishedMixVoices = 0;   // of the music voices
        float peak = 0;
    };
    Stats stats() const;
    // Queue ownership only. Shared PCM referenced twice is counted twice;
    // decoder/OpenAL/player caches outside the mixer are not included.
    struct MemoryStats {
        uint64_t voiceCount = 0, queuedBufferCount = 0, referencedPcmBytes = 0;
        uint64_t processedTagCount = 0, processedTagCapacityBytes = 0;
    };
    MemoryStats memoryStats() const;

private:
    bool captureSounds_ = false;
    size_t retainedSamples_ = 0;
    std::vector<Captured> captured_;
    struct Buffer { Pcm pcm; int rate; uint64_t tag; };
    struct Voice {
        std::deque<Buffer> queue;
        std::shared_ptr<AudioSource> source;
        std::unique_ptr<SourceWindow> samples;
        double pos = 0;   // in frames of the front buffer
        double playedSeconds = 0;   // queued stream: duration of the buffers already finished
        VoiceParams p;
        float glitch = 1;  // Corruption Mode: how much faster or slower than the game wants it
        float above = 0;   // how much louder than the player's level it still is, on its way there
        bool paused = false, stream = false, finishedMix = false, likelyMix = false, autoRelease = false, done = false, heard = false;
        // Anti-imaging filter for a voice whose sample rate (times pitch) is below the mixer's:
        // straight-line interpolation leaves a mirror image of the sound above the source's
        // Nyquist frequency (a 22 kHz sound got a hissy copy at 11-22 kHz only ~6 dB down).
        // An 8th-order Butterworth low-pass (four biquads per channel) at 0.46 x the effective
        // rate removes it, as iOS's own sample-rate converter does.
        struct Biquad { float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0; };
        double imageRate = 0;          // effective rate the coefficients were made for
        bool imageFilter = false;      // on only while upsampling
        Biquad image[4];
        float imageZ[2][4][2] = {};    // [channel][stage][state]
        // Onset detector (reporting only): 10 ms windows, ~400 ms of history.
        static constexpr int kOnsetHist = 40;
        static constexpr int kOnsetWindow = kRate / 100;   // 10 ms
        float onsetRms[kOnsetHist] = {};
        int onsetFilled = 0, onsetIndex = 0, onsetSamples = 0, effectHoldSamples = 0;
        double onsetSumSq = 0;
        bool onsetCounted = false;
        std::vector<uint64_t> processed;
    };
    static void designImageFilter(Voice& v, double effectiveRate);
    static float filterImage(Voice& v, int channel, float x);
    mutable std::mutex mu_;
    std::unordered_map<uint32_t, Voice> voices_;
    uint32_t next_ = 1;
    float master_ = 1.0f;
    float limiter_ = 1.0f;   // bus limiter gain, 1 = no reduction; guarded by mu_
    std::atomic<bool> allPaused_{false}, otherMusic_{false};
    std::atomic<float> speed_{1};
    std::atomic<Corruptor*> corruptor_{nullptr};
    SoundEffect effect_;
    struct Level { float now = 1, wanted = 1; };
    Level musicLevel_, effectLevel_;   // the player's; guarded by mu_
    Stats stats_;   // guarded by mu_
    uint32_t likelyMixes_ = 0;   // of stats_.finishedMixVoices; guarded by mu_
};

} // namespace Hydrogen::Runtime::Audio
