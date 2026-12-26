// HydrogenVM — Audio emulation (AudioToolbox, AVAudioSession, AVAudioPlayer,
// OpenAL) and platform framework stubs (GameKit, StoreKit, MessageUI,
// SystemConfiguration).
#include "UIKit.hpp"
#include "runtime/Support.hpp"
#include "runtime/audio/Audio.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <cmath>
#include <cstring>
#include <array>
#include <fstream>
#include <map>
#include <set>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace Hydrogen::Runtime::UIKit {

void registerCoreMediaTime(Process& p);

using Foundation::autoreleased;
using Foundation::makeString;
using Foundation::utf8;

namespace {

void noteOnce(Ctx& x, const char* what) { x.proc.reportMissing(what); }

// Decoding lives in runtime/audio (WAV, CAF, AIFF, MP3); playback in the mixer.
using Audio::DecodedAudio;
// Every decode goes through here so a file played as silence (a codec this build cannot
// decode) is reported once per codec in the log and the run report.
DecodedAudio decodeAudioBytes(Ctx& x, const uint8_t* data, size_t n) {
    DecodedAudio d;
    try {
        d = Audio::decode(data, n);
    } catch (const std::bad_alloc&) {
        // A long song decoded to PCM may not fit next to the guest arena on the
        // phone. Play nothing rather than stop the game.
        noteOnce(x, "audio too large to decode in memory (played as silence)");
        return DecodedAudio{};
    }
    if (d.silent) {
        char name[48];
        const uint32_t c = d.codec;
        std::snprintf(name, sizeof name, "audio codec '%c%c%c%c' (played as silence)", char(c >> 24), char(c >> 16), char(c >> 8), char(c));
        noteOnce(x, name);
    }
    return d;
}

Audio::Mixer& MX(Process& p) { return p.mixer(); }
Audio::Pcm sharePcm(const std::vector<int16_t>& v) { return v.empty() ? nullptr : std::make_shared<const std::vector<int16_t>>(v); }
void audioTrace(const char* operation, uint32_t id = 0, uint64_t detail = 0) {
    static const bool enabled = std::getenv("HVM_AUDIO_TRACE") != nullptr;
    if (enabled) std::fprintf(stderr, "[audio-trace] %s id=%u detail=%llu\n", operation, id, (unsigned long long)detail);
}

// ============================================================= AudioToolbox ===

struct SystemSoundEntry {
    DecodedAudio audio;
    Audio::Pcm pcm;
    uint32_t completionProc = 0;
    uint32_t clientData = 0;
};

struct AudioQueueBufferInfo {
    uint32_t guestAddr = 0;
    uint32_t capacity = 0;
};

struct AudioQueueInstance {
    uint32_t id = 0;
    uint32_t callback = 0;
    uint32_t userData = 0;
    int sampleRate = 44100;
    int channels = 2;
    int bitsPerChannel = 16;
    float volume = 1.0f;
    bool running = false, isFloat = false, nonInterleaved = false;
    uint32_t voice = 0;   // mixer stream; buffers go back to the app as they finish
    std::shared_ptr<Foundation::RunLoop::Timer> pump;
    // AudioQueueAddPropertyListener: called when the property changes (IsRunning, mostly:
    // how a player learns its sound has finished).
    struct Listener { uint32_t prop, proc, userData; };
    std::vector<Listener> listeners;
    // AudioQueueStop / AudioQueueDispose with inImmediate false: what is queued plays out
    // first, then the queue stops (or goes away).
    bool draining = false, disposeWhenDrained = false;
    std::vector<AudioQueueBufferInfo> buffers;
    // Recording queues (AudioQueueNewInput): buffers wait here until they are filled
    // with microphone audio at the queue's rate.
    bool input = false, micClaimed = false;
    std::deque<uint32_t> pending;
    double dueFrames = 0, sampleTime = 0;
    std::chrono::steady_clock::time_point last{};
    uint32_t timeStamp = 0;   // guest AudioTimeStamp handed to the input callback
    // Offline rendering (AudioQueueSetOfflineRenderFormat): enqueued buffers are not
    // played; AudioQueueOfflineRender converts them to this format on request.
    // FMOD decodes compressed clips this way (Unity games' music and effects).
    bool offline = false, outFloat = false, outNonInterleaved = false;
    int outRate = 44100, outChannels = 2, outBits = 16;
    std::deque<float> offlineSource;   // converted source frames, outChannels per frame
    double offlinePhase = 0;           // fractional position in offlineSource
    // A queue created with an MP3 format: enqueued buffers hold MPEG frames, decoded here.
    std::shared_ptr<Audio::Mp3Stream> mp3;
};

// A file an app is writing (AudioFileCreateWithURL / ExtAudioFileCreateWithURL): the audio
// data so far, written out as a CAF, WAV or AIFF file when the app closes it.
struct AudioWriter;
void finishWriter(Ctx& x, AudioWriter& w);
struct AudioFileInstance {
    uint32_t id = 0;
    std::vector<uint8_t> rawBytes;
    DecodedAudio decoded;
    std::shared_ptr<AudioWriter> writer;   // set for a file being written
    // Set for an MP3 source: the file is presented as its compressed packets, as on iOS,
    // and the app decodes them through an AudioQueue. Other sources are presented decoded.
    std::shared_ptr<Audio::Mp3Packets> mp3;
    // Set for a long Ogg, WAV, CAF, AIFF or M4A: samples are read on demand through a decoder
    // cursor instead of being decoded whole at open. `path` is set when the cursor reads the file
    // itself (so the file's bytes are not kept either); otherwise `rawBytes` stays so that
    // ExtAudioFileWrapAudioFileID can open a second cursor. `sourceMu` serializes the cursor.
    std::shared_ptr<Audio::AudioSource> source;
    std::string path;
    std::shared_ptr<std::mutex> sourceMu = std::make_shared<std::mutex>();
};

struct AudioUnitInstance {
    uint32_t id = 0;
    uint32_t renderCallback = 0;
    uint32_t renderUserData = 0;
    uint32_t desc[5] = {0, 0, 0, 0, 0};
    bool initialized = false, running = false;
    double sampleRate = 44100;
    uint32_t formatFlags = 0x0C, bytesPerFrame = 4, channels = 2, bits = 16;
    uint32_t voice = 0;
    uint32_t pumpThread = 0;
    uint32_t bufferList = 0, bufferStorage = 0, bufferBytes = 0;
    uint32_t actionFlags = 0, timeStamp = 0;
    double sampleTime = 0;
    uint64_t nextTag = 1;
    // A mixer unit ('aumx') has one input per element; each is kept as a unit of its own
    // (its callback, stream format, buffers and mixer voice), found here by element number.
    std::map<uint32_t, uint32_t> buses;
    // An output unit fed by another unit instead of a callback (AUGraphConnectNodeInput,
    // kAudioUnitProperty_MakeConnection): the unit it pulls from.
    uint32_t source = 0;
    // For a mixer input: the unit connected to it (kAudioUnitProperty_MakeConnection on the
    // mixer), a converter with its own callback or another mixer.
    uint32_t feeder = 0;
    // AudioUnitAddRenderNotify: called before and after every render cycle of the chain this
    // unit is in. Apps do their sound bookkeeping there (Plants vs. Zombies starts and
    // connects its sound effects from it).
    struct Notify { uint32_t proc, userData; };
    std::vector<Notify> notifies;
    bool inputFormatSet = false;   // a converter: its input format (what its callback gives) is known
    // For a mixer input: its element number (the callback's inBusNumber) and mix settings.
    uint32_t busNumber = 0;
    bool enabled = true;
    float gain = 1.0f, pan = 0.0f, rate = 1.0f;
    bool isMixer() const { return desc[0] == 0x61756D78; }   // 'aumx'
};

struct AUGraphInstance {
    uint32_t id;
    std::vector<uint32_t> nodes;
    bool running = false;
};

struct AudioToolboxState {
    explicit AudioToolboxState(Process&) {}
    std::recursive_mutex unitsMu;
    uint32_t nextSoundId = 1;
    uint32_t nextQueueId = 1;
    uint32_t nextFileId = 1;
    uint32_t nextUnitId = 1;
    uint32_t nextGraphId = 1;
    std::unordered_map<uint32_t, SystemSoundEntry> sounds;
    std::unordered_map<uint32_t, AudioQueueInstance> queues;
    std::unordered_map<uint32_t, AudioFileInstance> files;
    std::unordered_map<uint32_t, AudioUnitInstance> units;
    std::unordered_map<uint32_t, AUGraphInstance> graphs;
    // AudioComponentFindNext results: the description asked for, by component handle.
    std::vector<std::array<uint32_t, 5>> components;
};
AudioToolboxState& ATS(Ctx& x) { return x.proc.service<AudioToolboxState>(); }

uint32_t auRenderFrames(double sampleRate, double rate = 1.0);
// The I/O buffer duration the audio session reports: what one render callback is asked for.
float ioBufferSeconds() { return float(auRenderFrames(44100.0)) / 44100.0f; }
int32_t as_init(Ctx&, uint32_t, uint32_t, uint32_t, uint32_t) { return 0; }
int32_t as_setProperty(Ctx&, uint32_t, uint32_t, uint32_t) { return 0; }
// "'chbd'" for a four-character code, "0x12" for a number that is not one.
std::string code4(uint32_t v) {
    char c[4] = {char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
    for (char ch : c) if (ch < 0x20 || ch > 0x7e) { char b[16]; std::snprintf(b, sizeof b, "0x%x", v); return b; }
    return "'" + std::string(c, 4) + "'";
}
void defaulted(Ctx& x, const std::string& what) { x.proc.reportDefaulted(what); }

int32_t as_getProperty(Ctx& x, uint32_t prop, GuestPtr size, GuestPtr out) {
    if (out && size) {
        const uint32_t n = x.mem.read<uint32_t>(size);
        if (prop == 0x63687372 /* 'chsr' hw sample rate */ && n >= 8) x.mem.write<double>(out, 44100.0);
        else if ((prop == 0x63686264 /* 'chbd' hw I/O buffer duration */ || prop == 0x696f6264 /* 'iobd' preferred */) && n >= 4)
            x.mem.write<float>(out, ioBufferSeconds());   // zero sent Minion Rush's mixer into an endless loop
        else if (prop == 0x6368766C /* 'chvl' output volume */ && n >= 4) x.mem.write<float>(out, 1.0f);
        else if (prop == 0x6f746872 /* 'othr' other audio is playing */ && n >= 4) x.mem.write<uint32_t>(out, MX(x.proc).otherMusic());
        else if (prop == 0x61696176 /* 'aiav' audio input available */ && n >= 4) x.mem.write<uint32_t>(out, 1);
        else if (prop == 0x63686963 /* 'chic' input channels */ && n >= 4) x.mem.write<uint32_t>(out, 1);
        else if (prop == 0x63686f63 /* 'choc' output channels */ && n >= 4) x.mem.write<uint32_t>(out, 2);
        else if (n >= 4) { x.mem.write<uint32_t>(out, 0); defaulted(x, "AudioSessionGetProperty(" + code4(prop) + ") answered 0"); }
    }
    return 0;
}
int32_t as_getPropertySize(Ctx& x, uint32_t prop, GuestPtr outSize) {
    if (outSize) x.mem.write<uint32_t>(outSize, prop == 0x63687372 ? 8 : 4);
    return 0;
}
int32_t as_setActive(Ctx&, bool) { return 0; }
int32_t as_addListener(Ctx&, uint32_t, uint32_t, uint32_t) { return 0; }

constexpr uint32_t kSystemSoundVibrate = 0xFFF;   // kSystemSoundID_Vibrate: an iPhone's one fixed buzz
int32_t ss_create(Ctx& x, uint32_t urlRef, GuestPtr outId) {
    auto& st = ATS(x);
    if (st.nextSoundId == kSystemSoundVibrate) ++st.nextSoundId;
    const uint32_t sid = st.nextSoundId++;
    SystemSoundEntry entry;
    if (urlRef) {
        const std::string path = Foundation::urlFilePath(x, urlRef);
        std::ifstream in(path, std::ios::binary);
        if (in) {
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
            entry.audio = decodeAudioBytes(x, bytes.data(), bytes.size());
            entry.pcm = sharePcm(entry.audio.stereoPcm);
        }
    }
    st.sounds[sid] = std::move(entry);
    if (outId) x.mem.write<uint32_t>(outId, sid);
    return 0;
}
constexpr double kBuzzSeconds = 0.4;              // about how long it takes, for games that start the next one after it
void ss_play(Ctx& x, uint32_t sid) {
    auto& st = ATS(x);
    const bool buzz = sid == kSystemSoundVibrate;
    if (buzz) x.proc.vibrate({.classic = true, .pattern = {}});
    auto it = st.sounds.find(sid);
    if (it == st.sounds.end()) return;
    if (!buzz) MX(x.proc).play(it->second.pcm, it->second.audio.sampleRate, {}, 0, true);
    if (it->second.completionProc) {
        const uint32_t fn = it->second.completionProc, ud = it->second.clientData;
        Process* p = &x.proc;
        const double after = buzz ? kBuzzSeconds : std::max(0.01, it->second.audio.duration);
        Foundation::mainRunLoop(x.proc).addTimer(after, after, false, [p, fn, sid, ud](CPU::Cpu& c) { p->callGuest(c, fn, {sid, ud}); });
    }
}
// An alert is a sound and a buzz on an iPhone.
void ss_playAlert(Ctx& x, uint32_t sid) {
    if (sid != kSystemSoundVibrate && ATS(x).sounds.count(sid)) x.proc.vibrate({.classic = true, .pattern = {}});
    ss_play(x, sid);
}
int32_t ss_dispose(Ctx& x, uint32_t sid) { ATS(x).sounds.erase(sid); return 0; }
int32_t ss_addCompletion(Ctx& x, uint32_t sid, uint32_t, uint32_t, uint32_t proc, uint32_t userData) {
    auto& st = ATS(x);
    st.sounds[sid].completionProc = proc;
    st.sounds[sid].clientData = userData;
    return 0;
}
void ss_removeCompletion(Ctx& x, uint32_t sid) {
    auto& st = ATS(x);
    if (st.sounds.count(sid)) st.sounds[sid].completionProc = 0;
}

constexpr uint32_t kFormatMp3 = 0x2E6D7033;   // '.mp3'
// Decodes the MPEG frames in an enqueued buffer of an MP3 queue to interleaved stereo.
// Returns the stream's sample rate, 0 if nothing decoded. The header is guest memory: the
// data pointer and size are used only inside the block recorded when the buffer was allocated.
int decodeMp3Buffer(Ctx& x, AudioQueueInstance& q, uint32_t buf, std::vector<int16_t>& stereo) {
    uint32_t capacity = 0;
    for (const auto& b : q.buffers) if (b.guestAddr == buf) capacity = b.capacity;
    const uint32_t data = x.mem.read<uint32_t>(buf + 4), bytes = std::min(x.mem.read<uint32_t>(buf + 8), capacity);
    if (!capacity || data != buf + 32 || !bytes) return 0;
    std::vector<uint8_t> host(bytes);
    x.mem.copyOut(host.data(), data, bytes);
    return Audio::mp3StreamDecode(*q.mp3, host.data(), host.size(), stereo);
}

// AudioQueue API
int32_t aq_newOutput(Ctx& x, GuestPtr format, uint32_t callbackProc, uint32_t userData, uint32_t, uint32_t, uint32_t, GuestPtr outAQ) {
    auto& st = ATS(x);
    const uint32_t qid = st.nextQueueId++;
    AudioQueueInstance q;
    q.id = qid;
    q.callback = callbackProc;
    q.userData = userData;
    if (format) {
        const double sr = x.mem.read<double>(format);
        const uint32_t ch = x.mem.read<uint32_t>(format + 28);
        const uint32_t bits = x.mem.read<uint32_t>(format + 32);
        if (sr >= 4000 && sr <= 192000) q.sampleRate = int(sr);
        if (ch >= 1 && ch <= 8) q.channels = int(ch);
        if (bits == 8 || bits == 16 || bits == 32) q.bitsPerChannel = int(bits);
        const uint32_t flags = x.mem.read<uint32_t>(format + 12);
        q.isFloat = flags & 1;
        q.nonInterleaved = flags & 0x20;
        const uint32_t formatID = x.mem.read<uint32_t>(format + 8);
        if (formatID == kFormatMp3) {   // buffers will hold MPEG frames
            q.mp3 = Audio::mp3StreamNew();
            q.bitsPerChannel = 16;
            q.isFloat = q.nonInterleaved = false;
        } else if (formatID && formatID != 0x6C70636D /* 'lpcm' */) {
            char name[5] = {char(formatID >> 24), char(formatID >> 16), char(formatID >> 8), char(formatID), 0};
            x.proc.reportMissing(std::string("AudioQueue in the compressed format '") + name + "' (its buffers are not decoded)");
        }
    }
    q.voice = MX(x.proc).createStream({q.volume, 0, 1, false}, !q.mp3);   // a song, or whatever the game has mixed
    audioTrace("AudioQueueNewOutput", qid, (uint64_t(q.sampleRate) << 32) | uint32_t(q.channels));
    MX(x.proc).setPaused(q.voice, true);   // until AudioQueueStart
    st.queues[qid] = std::move(q);
    if (outAQ) x.mem.write<uint32_t>(outAQ, qid);
    return 0;
}
int32_t aq_allocateBuffer(Ctx& x, uint32_t qid, uint32_t byteSize, GuestPtr outBuf) {
    audioTrace("AudioQueueAllocateBuffer", qid, byteSize);
    auto& st = ATS(x);
    if (!outBuf || !st.queues.count(qid)) return -50;
    // AudioQueueBuffer layout on 32-bit iOS (28 bytes + audio data):
    //   0: uint32_t mAudioDataBytesCapacity
    //   4: void*    mAudioData
    //   8: uint32_t mAudioDataByteSize
    //  12: void*    mUserData
    //  16: uint32_t mPacketDescriptionCapacity
    //  20: void*    mPacketDescriptions
    //  24: uint32_t mPacketDescriptionCount
    // A 32-bit device has no room for a buffer near 4 GB; AudioQueue fails such a request.
    if (byteSize > (64u << 20)) return -108;   // kAudio_MemFullError
    const uint32_t cap = std::max(byteSize, 16u);
    const uint32_t hdr = x.proc.heap().allocZeroed(32 + cap);
    if (!hdr) return -108;
    const uint32_t dataPtr = hdr + 32;
    x.mem.write<uint32_t>(hdr + 0, cap);
    x.mem.write<uint32_t>(hdr + 4, dataPtr);
    x.mem.write<uint32_t>(hdr + 8, 0);
    st.queues[qid].buffers.push_back({hdr, cap});
    x.mem.write<uint32_t>(outBuf, hdr);
    return 0;
}
// Same buffer with room for packet descriptions (16-byte AudioStreamPacketDescription each).
int32_t aq_freeBuffer(Ctx& x, uint32_t qid, GuestPtr buf);
int32_t aq_allocateBufferWithPacketDescriptions(Ctx& x, uint32_t qid, uint32_t byteSize, uint32_t descs, GuestPtr outBuf) {
    const int32_t r = aq_allocateBuffer(x, qid, byteSize, outBuf);
    if (r != 0) return r;
    const uint32_t hdr = x.mem.read<uint32_t>(outBuf);
    // A compressed file is presented to the app as PCM, one frame per "packet". A game written
    // for the compressed file asks for no descriptions when it sees a constant packet size, yet
    // still copies one description per packet it read (PvZ's music stream, between its primed
    // and its queue buffers). Give the buffer room for as many as it can hold frames.
    if (!descs) descs = std::min<uint32_t>(std::max(byteSize, 16u) / 2, (8u << 20) / 16);
    // 16-byte AudioStreamPacketDescriptions: refuse a count whose size wraps or cannot be allocated.
    const uint32_t descBlock = descs <= (64u << 20) / 16 ? x.proc.heap().allocZeroed(descs * 16) : 0;
    if (!descBlock) { aq_freeBuffer(x, qid, hdr); x.mem.write<uint32_t>(outBuf, 0); return -108; }
    x.mem.write<uint32_t>(hdr + 16, descs);
    x.mem.write<uint32_t>(hdr + 20, descBlock);
    return 0;
}
int32_t aq_freeBuffer(Ctx& x, uint32_t qid, GuestPtr buf) {
    auto& st = ATS(x);
    if (st.queues.count(qid) && buf) {
        if (const uint32_t pd = x.mem.read<uint32_t>(buf + 20)) x.proc.heap().free(pd);
        auto& v = st.queues[qid].buffers;
        v.erase(std::remove_if(v.begin(), v.end(), [&](const auto& b) { return b.guestAddr == buf; }), v.end());
        x.proc.heap().free(buf);
    }
    return 0;
}
// Hands finished buffers back to the app's callback (on the main run loop).
void aqPumpInput(Process& p, CPU::Cpu& c, uint32_t qid);
int32_t aq_dispose(Ctx& x, uint32_t qid, bool immediate);
constexpr uint32_t kAqIsRunning = 0x6171726E;   // 'aqrn' kAudioQueueProperty_IsRunning
// Tells the queue's listeners that a property changed: proc(userData, queue, property).
void aqNotify(Process& p, CPU::Cpu& c, uint32_t qid, uint32_t prop) {
    auto& st = p.service<AudioToolboxState>();
    auto it = st.queues.find(qid);
    if (it == st.queues.end() || p.terminating() || p.stopping()) return;
    const std::vector<AudioQueueInstance::Listener> listeners = it->second.listeners;   // a listener may remove itself
    for (const auto& l : listeners) {
        if (l.prop != prop || !l.proc || !st.queues.count(qid)) continue;
        p.callGuest(c, l.proc, {l.userData, qid, prop});
    }
}
// The same, from the main run loop's next pass (the caller is inside an AudioQueue call).
void aqNotifyLater(Process& p, uint32_t qid, uint32_t prop) {
    Process* process = &p;
    Foundation::mainRunLoop(p).post([process, qid, prop](CPU::Cpu& c) { aqNotify(*process, c, qid, prop); });
}
void aqPump(Process& p, CPU::Cpu& c, uint32_t qid) {
    auto& st = p.service<AudioToolboxState>();
    auto it = st.queues.find(qid);
    if (it == st.queues.end()) return;
    if (it->second.input) { aqPumpInput(p, c, qid); return; }
    const uint32_t cb = it->second.callback, ud = it->second.userData;
    for (uint64_t buf : MX(p).takeProcessed(it->second.voice)) {
        if (p.terminating() || p.stopping() || !cb || !st.queues.count(qid)) break;
        p.callGuest(c, cb, {ud, qid, uint32_t(buf)});
    }
    // A queue asked to stop once its sound has played out: nothing left, so it stops now.
    it = st.queues.find(qid);
    if (it == st.queues.end() || !it->second.draining) return;
    AudioQueueInstance& q = it->second;
    if (MX(p).queuedCount(q.voice) != 0 || MX(p).processedCount(q.voice) != 0) return;
    q.draining = false;
    q.running = false;
    audioTrace("AudioQueueDrained", qid);
    MX(p).setPaused(q.voice, true);
    const bool dispose = q.disposeWhenDrained;
    aqNotify(p, c, qid, kAqIsRunning);
    if (dispose && st.queues.count(qid)) { Ctx x{p, c, p.mem()}; aq_dispose(x, qid, true); }
}
int32_t aq_enqueueBuffer(Ctx& x, uint32_t qid, GuestPtr buf, uint32_t, GuestPtr);
// AudioQueueEnqueueBufferWithParameters(q, buf, nDescs, descs, trimStart, trimEnd, nParams, params, startTime, actualStart)
void aq_enqueueWithParams(Ctx& x) {
    const uint32_t sp = x.cpu.r[13];
    const uint32_t actual = x.mem.read<uint32_t>(sp + 20);
    if (actual) for (uint32_t i = 0; i < 64; i += 4) x.mem.write<uint32_t>(actual + i, 0);   // AudioTimeStamp: "now"
    x.cpu.r[0] = uint32_t(aq_enqueueBuffer(x, x.cpu.r[0], x.cpu.r[1], x.cpu.r[2], x.cpu.r[3]));
}
int32_t aq_addPropertyListener(Ctx& x, uint32_t qid, uint32_t prop, uint32_t proc, uint32_t userData) {
    auto& st = ATS(x);
    auto it = st.queues.find(qid);
    if (it == st.queues.end()) return -50;
    audioTrace("AudioQueueAddPropertyListener", qid, prop);
    if (!proc) return -50;
    if (it->second.listeners.size() >= 64) return -108;   // no room: the caller must not wait for a notice that never comes
    it->second.listeners.push_back({prop, proc, userData});
    return 0;
}
int32_t aq_removePropertyListener(Ctx& x, uint32_t qid, uint32_t prop, uint32_t proc, uint32_t userData) {
    auto& st = ATS(x);
    auto it = st.queues.find(qid);
    if (it == st.queues.end()) return -50;
    auto& v = it->second.listeners;
    v.erase(std::remove_if(v.begin(), v.end(), [&](const auto& l) { return l.prop == prop && l.proc == proc && l.userData == userData; }), v.end());
    return 0;
}
int32_t aq_getProperty(Ctx& x, uint32_t qid, uint32_t prop, GuestPtr outData, GuestPtr ioSize) {
    if (outData && ioSize) {
        const uint32_t sz = x.mem.read<uint32_t>(ioSize);
        if ((prop == kAqIsRunning || prop == 0x61717275 /* 'aqru', an older spelling here */) && sz >= 4) {
            bool running = false;
            auto& st = ATS(x);
            if (st.queues.count(qid)) running = st.queues[qid].running;
            x.mem.write<uint32_t>(outData, running ? 1 : 0);
        } else if (prop == 0x61717372 /* 'aqsr' kAudioQueueDeviceProperty_SampleRate */ && sz >= 8) {
            // Float64, in the units AudioQueueGetCurrentTime's mSampleTime uses: the mixer's 44.1 kHz
            // for playback, the queue's own rate for recording. Tap Tap Revenge 2 divides the queue
            // time by it for the song's progress; answering 0 ended every song at once.
            double rate = 44100.0;
            auto& st = ATS(x);
            if (st.queues.count(qid) && st.queues[qid].input) rate = double(st.queues[qid].sampleRate);
            x.mem.write<double>(outData, rate);
            x.mem.write<uint32_t>(ioSize, 8);
        } else if (prop == 0x61716463 /* 'aqdc' kAudioQueueDeviceProperty_NumberChannels */ && sz >= 4) {
            x.mem.write<uint32_t>(outData, 2);
        } else if (sz >= 4) {
            x.mem.write<uint32_t>(outData, 0);
            defaulted(x, "AudioQueueGetProperty(" + code4(prop) + ") answered 0");
        }
    }
    return 0;
}
int32_t aq_getPropertySize(Ctx& x, uint32_t, uint32_t prop, GuestPtr outSize) {
    if (outSize) x.mem.write<uint32_t>(outSize, prop == 0x61717372 /* 'aqsr': Float64 */ ? 8 : 4);
    return 0;
}
// Recording: AudioQueueNewInput(format, callback, userData, runLoop, mode, flags, outAQ). The
// callback is AudioQueueInputCallback(userData, queue, buffer, const AudioTimeStamp*, numPackets,
// packetDescs); buffers are filled with linear PCM from the host microphone in real time.
int32_t aq_newInput(Ctx& x, GuestPtr format, uint32_t callbackProc, uint32_t userData, uint32_t runLoop, uint32_t runLoopMode, uint32_t flags, GuestPtr outAQ) {
    const int32_t r = aq_newOutput(x, format, callbackProc, userData, runLoop, runLoopMode, flags, outAQ);
    if (r != 0 || !outAQ) return r;
    auto& q = ATS(x).queues[x.mem.read<uint32_t>(outAQ)];
    MX(x.proc).release(q.voice);
    q.voice = 0;
    q.input = true;
    q.timeStamp = x.proc.heap().allocZeroed(64);
    return 0;
}
void aqPumpInput(Process& p, CPU::Cpu& c, uint32_t qid) {
    auto& st = p.service<AudioToolboxState>();
    auto it = st.queues.find(qid);
    if (it == st.queues.end() || !it->second.running) return;
    AudioQueueInstance* qp = &it->second;
#define q (*qp)
    const auto now = std::chrono::steady_clock::now();
    q.dueFrames += std::chrono::duration<double>(now - q.last).count() * q.sampleRate;
    q.last = now;
    const int bps = std::max(1, q.bitsPerChannel / 8), ch = std::max(1, q.channels);
    const uint32_t bytesPerFrame = uint32_t(bps * (q.nonInterleaved ? 1 : ch));
    // Never more than two buffers in one go (after a stall, catch up gently).
    for (int filled = 0; filled < 2 && !q.pending.empty(); ++filled) {
        const uint32_t buf = q.pending.front();
        const uint32_t cap = p.mem().read<uint32_t>(buf);
        const uint32_t data = p.mem().read<uint32_t>(buf + 4);
        const uint32_t frames = bytesPerFrame ? cap / bytesPerFrame : 0;
        if (!frames || !data || q.dueFrames < frames) break;
        std::vector<float> mono(frames);
        p.pullMicrophone(mono.data(), frames, q.sampleRate);
        for (uint32_t f = 0; f < frames; ++f) {
            const float v = std::clamp(mono[f], -1.0f, 1.0f);
            for (int k = 0; k < (q.nonInterleaved ? 1 : ch); ++k) {
                const uint32_t a = data + (f * uint32_t(q.nonInterleaved ? 1 : ch) + uint32_t(k)) * uint32_t(bps);
                if (q.isFloat && bps == 4) p.mem().write<float>(a, v);
                else if (bps == 4) p.mem().write<int32_t>(a, int32_t(v * 2147483647.0f));
                else if (bps == 2) p.mem().write<int16_t>(a, int16_t(std::lrint(v * 32767.0f)));
                else p.mem().write<uint8_t>(a, uint8_t(std::lrint(v * 127.0f) + 128));
            }
        }
        p.mem().write<uint32_t>(buf + 8, frames * bytesPerFrame);   // mAudioDataByteSize
        p.mem().write<double>(q.timeStamp, q.sampleTime);         // mSampleTime
        p.mem().write<uint32_t>(q.timeStamp + 56, 1);             // kAudioTimeStampSampleTimeValid
        q.sampleTime += frames;
        q.dueFrames -= frames;
        q.pending.pop_front();
        const uint32_t cb = q.callback, ud = q.userData, ts = q.timeStamp;
        if (p.terminating() || p.stopping() || !cb) break;
        p.callGuest(c, cb, {ud, qid, buf, ts, frames, 0});
        it = st.queues.find(qid);          // the callback may have stopped or disposed the queue
        if (it == st.queues.end() || !it->second.running) return;
        qp = &it->second;
    }
    if (q.pending.empty()) q.dueFrames = std::min(q.dueFrames, double(q.sampleRate) / 10);   // no buffer waiting: don't bank time
}
#undef q
int32_t aq_setProperty(Ctx&, uint32_t, uint32_t, GuestPtr, uint32_t) { return 0; }   // channel layout, converter quality, ...
int32_t aq_createTimeline(Ctx& x, uint32_t, GuestPtr out) { if (out) x.mem.write<uint32_t>(out, 0x71740001); return 0; }
int32_t aq_disposeTimeline(Ctx&, uint32_t, uint32_t) { return 0; }
// AudioQueueGetCurrentTime(q, timeline, AudioTimeStamp* outTime, Boolean* discontinuity): mSampleTime from the
// mixer, counted from AudioQueueStart across every buffer played (not reset at each buffer: Tap Tap Revenge 2
// times its notes with it, and the per-buffer position made the song jump back every ~0.9 s).
int32_t aq_getCurrentTime(Ctx& x, uint32_t qid, uint32_t, GuestPtr outTime, GuestPtr disc) {
    if (outTime) {
        for (uint32_t i = 0; i < 64; i += 4) x.mem.write<uint32_t>(outTime + i, 0);
        double t = 0;
        auto& st = ATS(x);
        if (st.queues.count(qid))
            t = st.queues[qid].input ? st.queues[qid].sampleTime : MX(x.proc).streamSeconds(st.queues[qid].voice) * 44100.0;
        x.mem.write<double>(outTime, t);              // mSampleTime
        x.mem.write<uint32_t>(outTime + 56, 1);       // mFlags: kAudioTimeStampSampleTimeValid
    }
    if (disc) x.mem.write<uint8_t>(disc, 0);
    return 0;
}
int32_t aq_enqueueBuffer(Ctx& x, uint32_t qid, GuestPtr buf, uint32_t, GuestPtr) {
    auto& st = ATS(x);
    auto it = st.queues.find(qid);
    if (it == st.queues.end() || !buf) return -50;
    AudioQueueInstance& q = it->second;
    if (q.offline) {   // waits for AudioQueueOfflineRender
        audioTrace("AudioQueueEnqueueOffline", qid, x.mem.read<uint32_t>(buf + 8));
        q.pending.push_back(buf);
        return 0;
    }
    if (q.input) {   // an empty buffer for the recorder to fill
        q.pending.push_back(buf);
        if (!q.pump) {
            Process* p = &x.proc;
            q.pump = Foundation::mainRunLoop(x.proc).addTimer(0.01, 0.01, true, [p, qid](CPU::Cpu& c) { aqPump(*p, c, qid); });
        }
        return 0;
    }
    const uint32_t dataPtr = x.mem.read<uint32_t>(buf + 4);
    const uint32_t byteSize = x.mem.read<uint32_t>(buf + 8);
    audioTrace("AudioQueueEnqueueBuffer", qid, byteSize);
    std::vector<int16_t> stereo;
    if (q.mp3) {
        if (const int rate = decodeMp3Buffer(x, q, buf, stereo)) q.sampleRate = rate;
    } else if (dataPtr && byteSize > 0) {
        const int bps = std::max(1, q.bitsPerChannel / 8), ch = std::max(1, q.channels);
        const size_t frames = byteSize / size_t(bps * (q.nonInterleaved ? 1 : ch));
        stereo.resize(frames * 2);
        auto sample = [&](size_t frame, int c) -> int16_t {
            const size_t idx = q.nonInterleaved ? frame : frame * size_t(ch) + size_t(std::min(c, ch - 1));
            const uint32_t a = dataPtr + uint32_t(idx * size_t(bps));
            if (q.isFloat && bps == 4) return int16_t(std::clamp(x.mem.read<float>(a) * 32767.0f, -32768.0f, 32767.0f));
            if (bps == 4) return int16_t(x.mem.read<int32_t>(a) >> 16);
            if (bps == 2) return x.mem.read<int16_t>(a);
            return int16_t((int(x.mem.read<uint8_t>(a)) - 128) * 256);
        };
        for (size_t f = 0; f < frames; ++f) { stereo[f * 2] = sample(f, 0); stereo[f * 2 + 1] = sample(f, 1); }
    }
    MX(x.proc).enqueue(q.voice, sharePcm(stereo), q.sampleRate, buf);
    if (!q.pump) {
        Process* p = &x.proc;
        q.pump = Foundation::mainRunLoop(x.proc).addTimer(0.01, 0.01, true, [p, qid](CPU::Cpu& c) { aqPump(*p, c, qid); });
    }
    return 0;
}
// Stop and reset discard what an offline queue holds; the next render starts from what is enqueued after.
void offlineDiscard(AudioQueueInstance& q) {
    q.pending.clear();
    q.offlineSource.clear();
    q.offlinePhase = 0;
}
void micRelease(Ctx& x, AudioQueueInstance& q) {
    if (q.micClaimed) { q.micClaimed = false; x.proc.microphoneUser(false); }
}
int32_t aq_start(Ctx& x, uint32_t qid, GuestPtr) {
    audioTrace("AudioQueueStart", qid);
    if (!ATS(x).queues.count(qid)) return 0;
    auto& q = ATS(x).queues[qid];
    const bool wasRunning = q.running;
    q.running = true;
    // A stop asked for before the start (AudioQueueStop(queue, false) right after the last
    // buffer, then AudioQueueStart: how Talking Larry plays its answer) still ends the queue
    // once what is queued has played.
    if (!q.draining) q.disposeWhenDrained = false;
    if (!wasRunning) aqNotifyLater(x.proc, qid, kAqIsRunning);
    if (q.input) {
        q.last = std::chrono::steady_clock::now();
        q.dueFrames = 0;
        if (!q.micClaimed) { q.micClaimed = true; x.proc.microphoneUser(true); }
        if (!q.pump) {
            Process* p = &x.proc;
            q.pump = Foundation::mainRunLoop(x.proc).addTimer(0.01, 0.01, true, [p, qid](CPU::Cpu& c) { aqPump(*p, c, qid); });
        }
        return 0;
    }
    MX(x.proc).setPaused(q.voice, false);
    return 0;
}
int32_t aq_pause(Ctx& x, uint32_t qid) {
    if (!ATS(x).queues.count(qid)) return 0;
    auto& q = ATS(x).queues[qid];
    q.running = false;
    if (q.input) { micRelease(x, q); return 0; }
    MX(x.proc).setPaused(q.voice, true);
    return 0;
}
int32_t aq_stop(Ctx& x, uint32_t qid, bool immediate) {
    audioTrace("AudioQueueStop", qid, immediate);
    if (!ATS(x).queues.count(qid)) return 0;
    auto& q = ATS(x).queues[qid];
    // Not immediate: the sound already queued plays to its end, and the queue stops then
    // (aqPump). Stopping at once cut a Talking game's answer off after its first buffer.
    if (!immediate && !q.input && !q.offline && q.pump && (MX(x.proc).queuedCount(q.voice) != 0 || MX(x.proc).processedCount(q.voice) != 0)) {
        q.draining = true;   // also before the queue has started: it stops after playing what is queued
        return 0;
    }
    const bool wasRunning = q.running;
    q.running = false;
    q.draining = false;
    if (wasRunning) aqNotifyLater(x.proc, qid, kAqIsRunning);
    if (q.input) { micRelease(x, q); q.pending.clear(); return 0; }
    if (q.offline) offlineDiscard(q);
    MX(x.proc).stop(q.voice);
    MX(x.proc).takeProcessed(q.voice);   // stopped buffers are not called back
    MX(x.proc).setPaused(q.voice, true);
    return 0;
}
int32_t aq_flush(Ctx&, uint32_t) { return 0; }
// The mixer pulls enqueued buffers when it plays them, so there is nothing to decode ahead of Start.
// Reports no frames prepared, which callers treat as "priming done".
int32_t aq_prime(Ctx& x, uint32_t qid, uint32_t, GuestPtr outPrepared) {
    if (!ATS(x).queues.count(qid)) return -50;   // kAudio_ParamError
    if (outPrepared) x.mem.write<uint32_t>(outPrepared, 0);
    return 0;
}
int32_t aq_reset(Ctx& x, uint32_t qid) {
    if (!ATS(x).queues.count(qid)) return 0;
    auto& q = ATS(x).queues[qid];
    if (q.input) q.pending.clear();
    else MX(x.proc).stop(q.voice);
    if (q.offline) offlineDiscard(q);
    return 0;
}
int32_t aq_dispose(Ctx& x, uint32_t qid, bool immediate) {
    audioTrace("AudioQueueDispose", qid, immediate);
    if (std::getenv("HVM_AUDIO_TRACE")) {
        static int dumps = 0;
        if (dumps++ < 8) {
            std::fprintf(stderr, "[audio-trace] Dispose lr=%08x sp=%08x stack",
                         x.cpu.r[14], x.cpu.r[13]);
            const uint32_t sp = x.cpu.r[13];
            for (int i = 0; i < 12; ++i) {
                const uint32_t addr = sp + uint32_t(i) * 4;
                if (!x.mem.isMapped(addr)) break;
                std::fprintf(stderr, " %08x", x.mem.read<uint32_t>(addr));
            }
            std::fputc('\n', stderr);
        }
    }
    auto& st = ATS(x);
    if (st.queues.count(qid)) {
        auto& q = st.queues[qid];
        // Not immediate: the queue goes away once what is queued has played.
        if (!immediate && !q.input && !q.offline && q.running && q.pump && (MX(x.proc).queuedCount(q.voice) != 0 || MX(x.proc).processedCount(q.voice) != 0)) {
            q.draining = q.disposeWhenDrained = true;
            return 0;
        }
        if (q.pump) q.pump->valid = false;
        micRelease(x, q);
        if (q.timeStamp) x.proc.heap().free(q.timeStamp);
        if (q.voice) MX(x.proc).release(q.voice);
        for (const auto& b : q.buffers) {
            if (!b.guestAddr) continue;
            if (const uint32_t descs = x.mem.read<uint32_t>(b.guestAddr + 20)) x.proc.heap().free(descs);   // its packet descriptions
            x.proc.heap().free(b.guestAddr);
        }
        st.queues.erase(qid);
    }
    return 0;
}
int32_t aq_setParam(Ctx& x, uint32_t qid, uint32_t param, float val) {
    if (ATS(x).queues.count(qid) && param == 1 /* kAudioQueueParam_Volume */) {
        auto& q = ATS(x).queues[qid];
        q.volume = val;
        MX(x.proc).setParams(q.voice, {val, 0, 1, false});
    }
    return 0;
}
int32_t aq_getParam(Ctx& x, uint32_t qid, uint32_t, GuestPtr outVal) {
    if (outVal) x.mem.write<float>(outVal, ATS(x).queues.count(qid) ? ATS(x).queues[qid].volume : 1.0f);
    return 0;
}

// Offline rendering. AudioQueueSetOfflineRenderFormat(q, format, layout) switches the
// queue from playing to converting: AudioQueueOfflineRender(q, timeStamp, buffer, frames)
// then fills the buffer from the enqueued audio, handing each consumed buffer back to the
// queue's callback on the calling thread so the app can enqueue more. The source is linear
// PCM (AudioFile presents every file decoded), resampled linearly to the offline rate.
int32_t aq_setOfflineFormat(Ctx& x, uint32_t qid, GuestPtr format, GuestPtr) {
    auto& st = ATS(x);
    auto it = st.queues.find(qid);
    if (it == st.queues.end()) return -50;
    AudioQueueInstance& q = it->second;
    if (!format) { q.offline = false; return 0; }
    const double sr = x.mem.read<double>(format);
    const uint32_t id = x.mem.read<uint32_t>(format + 8), flags = x.mem.read<uint32_t>(format + 12);
    const uint32_t ch = x.mem.read<uint32_t>(format + 28), bits = x.mem.read<uint32_t>(format + 32);
    if (id != 0x6C70636D /* 'lpcm' */ || !(sr >= 4000 && sr <= 192000) || ch < 1 || ch > 8 ||
        !(bits == 8 || bits == 16 || bits == 32) || ((flags & 1) && bits != 32)) return 0x666D743F;   // 'fmt?'
    q.offline = true;
    q.outRate = int(sr);
    q.outChannels = int(ch);
    q.outBits = int(bits);
    q.outFloat = flags & 1;
    q.outNonInterleaved = flags & 0x20;
    q.offlineSource.clear();
    q.offlinePhase = 0;
    MX(x.proc).setPaused(q.voice, true);
    audioTrace("AudioQueueSetOfflineRenderFormat", qid, (uint64_t(q.outRate) << 32) | (uint32_t(q.outChannels) << 8) | uint32_t(q.outBits));
    return 0;
}
namespace {
// Appends one enqueued source buffer to q.offlineSource, converted to the output channel count.
void offlineTake(Ctx& x, AudioQueueInstance& q, uint32_t buf) {
    // The header is guest memory: trust only the capacity recorded at allocation.
    uint32_t capacity = 0;
    for (const auto& b : q.buffers) if (b.guestAddr == buf) capacity = b.capacity;
    if (q.mp3) {   // MPEG frames: decode, then the same channel mapping as below
        std::vector<int16_t> stereo;
        if (const int rate = decodeMp3Buffer(x, q, buf, stereo)) q.sampleRate = rate;
        for (size_t f = 0; f + 1 < stereo.size(); f += 2) {
            const float l = float(stereo[f]) / 32768.0f, r = float(stereo[f + 1]) / 32768.0f;
            if (q.outChannels == 1) { q.offlineSource.push_back(0.5f * (l + r)); continue; }
            for (int c = 0; c < q.outChannels; ++c) q.offlineSource.push_back(c == 0 ? l : r);
        }
        return;
    }
    const uint32_t data = x.mem.read<uint32_t>(buf + 4), bytes = std::min(x.mem.read<uint32_t>(buf + 8), capacity);
    const int bps = std::max(1, q.bitsPerChannel / 8), ch = std::max(1, q.channels);
    const size_t frames = data ? bytes / size_t(bps * ch) : 0;
    auto sample = [&](size_t frame, int c) -> float {
        const size_t idx = q.nonInterleaved ? size_t(c) * frames + frame : frame * size_t(ch) + size_t(c);
        const uint32_t a = data + uint32_t(idx * size_t(bps));
        if (q.isFloat && bps == 4) return x.mem.read<float>(a);
        if (bps == 4) return float(x.mem.read<int32_t>(a)) / 2147483648.0f;
        if (bps == 2) return float(x.mem.read<int16_t>(a)) / 32768.0f;
        return float(int(x.mem.read<uint8_t>(a)) - 128) / 128.0f;
    };
    for (size_t f = 0; f < frames; ++f) {
        if (q.outChannels == 1 && ch > 1) {
            q.offlineSource.push_back(0.5f * (sample(f, 0) + sample(f, 1)));
            continue;
        }
        for (int c = 0; c < q.outChannels; ++c) q.offlineSource.push_back(sample(f, std::min(c, ch - 1)));
    }
}
}
int32_t aq_offlineRender(Ctx& x, uint32_t qid, GuestPtr, GuestPtr buffer, uint32_t frames) {
    auto& st = ATS(x);
    auto it = st.queues.find(qid);
    if (it == st.queues.end() || !buffer) return -50;
    if (!it->second.offline) return -66626;   // kAudioQueueErr_InvalidOfflineMode
    const uint32_t cap = x.mem.read<uint32_t>(buffer), out = x.mem.read<uint32_t>(buffer + 4);
    const int outCh = it->second.outChannels, obps = it->second.outBits / 8;
    frames = std::min<uint32_t>(frames, out ? cap / uint32_t(obps * outCh) : 0);
    const double step = double(it->second.sampleRate) / double(it->second.outRate);
    uint32_t done = 0;
    for (; done < frames; ++done) {
        // Source frames needed for this output frame: floor(phase) and the one after it.
        for (;;) {
            AudioQueueInstance& q = it->second;
            const size_t have = q.offlineSource.size() / size_t(outCh);
            if (have >= size_t(q.offlinePhase) + 2 || q.pending.empty()) break;
            const uint32_t buf = q.pending.front();
            q.pending.pop_front();
            offlineTake(x, q, buf);
            const uint32_t cb = q.callback, ud = q.userData;
            if (cb && !x.proc.stopping() && !x.proc.terminating()) x.proc.callGuest(x.cpu, cb, {ud, qid, buf});
            it = st.queues.find(qid);   // the callback may dispose the queue
            if (it == st.queues.end()) return 0;
        }
        AudioQueueInstance& q = it->second;
        const size_t have = q.offlineSource.size() / size_t(outCh);
        const size_t i0 = size_t(q.offlinePhase);
        if (i0 >= have) break;   // the app has nothing more enqueued
        const size_t i1 = std::min(i0 + 1, have - 1);
        const float t = float(q.offlinePhase - double(i0));
        for (int c = 0; c < outCh; ++c) {
            const float v = std::clamp(q.offlineSource[i0 * size_t(outCh) + size_t(c)] * (1 - t) +
                                       q.offlineSource[i1 * size_t(outCh) + size_t(c)] * t, -1.0f, 1.0f);
            const size_t idx = q.outNonInterleaved ? size_t(c) * frames + done : size_t(done) * size_t(outCh) + size_t(c);
            const uint32_t a = out + uint32_t(idx * size_t(obps));
            if (q.outFloat) x.mem.write<float>(a, v);
            else if (obps == 4) x.mem.write<int32_t>(a, int32_t(std::lrint(double(v) * 2147483647.0)));
            else if (obps == 2) x.mem.write<int16_t>(a, int16_t(std::lrint(v * 32767.0f)));
            else x.mem.write<uint8_t>(a, uint8_t(std::lrint(v * 127.0f) + 128));
        }
        q.offlinePhase += step;
        // Drop whole source frames already passed.
        const size_t drop = std::min(size_t(q.offlinePhase), have);
        if (drop) {
            q.offlineSource.erase(q.offlineSource.begin(), q.offlineSource.begin() + std::ptrdiff_t(drop * size_t(outCh)));
            q.offlinePhase -= double(drop);
        }
    }
    x.mem.write<uint32_t>(buffer + 8, done * uint32_t(obps * outCh));
    audioTrace("AudioQueueOfflineRender", qid, (uint64_t(frames) << 32) | done);
    return 0;
}

// AudioFile & AudioUnit stubs
bool afIndexMp3(AudioFileInstance& af);
// True when the first bytes name a container the streaming decoders read (Ogg, RIFF/WAVE, CAF,
// AIFF/AIFC, MP4/M4A). An MP3 is not one: it is presented as packets, not decoded.
bool afStreamableMagic(const uint8_t* head, size_t n) {
    if (n < 4) return false;
    if (!std::memcmp(head, "OggS", 4) || !std::memcmp(head, "RIFF", 4) || !std::memcmp(head, "caff", 4) ||
        !std::memcmp(head, "FORM", 4)) return true;
    return n >= 8 && !std::memcmp(head + 4, "ftyp", 4);
}
int32_t af_openURL(Ctx& x, uint32_t urlRef, int32_t, uint32_t, GuestPtr outFile) {
    if (!urlRef || !outFile) return -50;
    const std::string path = Foundation::urlFilePath(x, urlRef);
    std::ifstream in(path, std::ios::binary);
    if (!in) return -43;
    auto& st = ATS(x);
    const uint32_t fid = st.nextFileId++;
    AudioFileInstance af;
    af.id = fid;
    uint8_t head[8] = {};
    in.read(reinterpret_cast<char*>(head), sizeof head);
    if (afStreamableMagic(head, size_t(in.gcount()))) {
        // A long track is read from the file as the app asks for it; neither its bytes nor its
        // decoded PCM are held. A short file, or a codec with no streaming decoder, gets null here.
        af.source = Audio::openStream(path);
        if (af.source) af.path = path;
    }
    if (!af.source) {
        in.clear();
        in.seekg(0);
        af.rawBytes.assign((std::istreambuf_iterator<char>(in)), {});
        if (!afIndexMp3(af)) af.decoded = decodeAudioBytes(x, af.rawBytes.data(), af.rawBytes.size());
    }
    if (!af.mp3 && !af.source && af.decoded.stereoPcm.empty()) { x.mem.write<uint32_t>(outFile, 0); return 1954115647; }
    st.files[fid] = std::move(af);
    x.mem.write<uint32_t>(outFile, fid);
    return 0;
}
// kAudioFileUnsupportedPropertyError: what AudioFile returns for a property it does not
// have. Returning 0 without writing leaves the caller's variable as stack garbage (Fruit
// Ninja then sized a music buffer at 1.7 GB from it).
constexpr int32_t kAudioFileUnsupportedProperty = 0x7074793F;   // 'pty?'
// An MP3 source is presented as its packets (one MPEG frame each), not decoded.
bool afIndexMp3(AudioFileInstance& af) {
    auto index = std::make_shared<Audio::Mp3Packets>();
    if (!Audio::indexMp3(af.rawBytes.data(), af.rawBytes.size(), *index)) return false;
    af.mp3 = std::move(index);
    return true;
}
// The size of each property AudioFileGetProperty answers; 0 for one it does not.
uint32_t afPropertySize(const AudioFileInstance& af, uint32_t prop) {
    if (af.mp3) switch (prop) {
    case 0x666C7374: return 48;   // 'flst' one AudioFormatListItem: the stream's format and channel layout tag
    case 0x646F6666: return 8;    // 'doff' offset of the audio data
    case 0x62726174: return 4;    // 'brat' bit rate
    default: break;
    }
    switch (prop) {
    case 0x64666D74: return 40;   // 'dfmt' AudioStreamBasicDescription
    case 0x706E666F: return 16;   // 'pnfo' AudioFilePacketTableInfo
    case 0x62636E74: case 0x65647572: case 0x70636E74: return 8;   // 'bcnt' 'edur' 'pcnt'
    case 0x70737A65: case 0x706B7562: case 0x66666D74: return 4;   // 'psze' 'pkub' 'ffmt'
    case 0x6672706B: case 0x706B6672: return 20;   // 'frpk' 'pkfr' AudioFramePacketTranslation (20 bytes on 32-bit)
    default: return 0;
    }
}
int32_t af_getPropertyInfo(Ctx& x, uint32_t fid, uint32_t prop, GuestPtr outSize, GuestPtr outWritable) {
    if (!ATS(x).files.count(fid)) return -50;
    const uint32_t sz = afPropertySize(ATS(x).files[fid], prop);
    audioTrace("AudioFileGetPropertyInfo", prop, sz);
    if (!sz) return kAudioFileUnsupportedProperty;
    if (outWritable) x.mem.write<uint32_t>(outWritable, 0);
    if (outSize) x.mem.write<uint32_t>(outSize, sz);
    return 0;
}
// AudioFile presents 16-bit LPCM in the source's own channel count (mono files
// stay mono): apps such as Talking John size their read buffers from the file's
// real layout, and a stereo view overran them by 2x.
uint32_t afChannels(const AudioFileInstance& af) { return (af.source ? af.source->channels() : af.decoded.channels) == 1 ? 1 : 2; }
uint64_t afFrames(const AudioFileInstance& af) { return af.source ? af.source->frames() : af.decoded.stereoPcm.size() / 2; }
double afSampleRate(const AudioFileInstance& af) { return af.source ? double(af.source->sampleRate()) : double(af.decoded.sampleRate); }
double afDuration(const AudioFileInstance& af) {
    if (!af.source) return af.decoded.duration;
    return af.source->sampleRate() > 0 ? double(af.source->frames()) / double(af.source->sampleRate()) : 0.0;
}
// Copies frames [first, first+n) to guest memory in the file's layout and returns how many were
// copied: n, unless a decoder cursor stops short.
uint64_t afCopyFrames(Ctx& x, const AudioFileInstance& af, uint64_t first, uint64_t n, GuestPtr out) {
    if (!af.source) {
        const auto& pcm = af.decoded.stereoPcm;
        if (afChannels(af) == 2) { x.mem.copyIn(out, reinterpret_cast<const uint8_t*>(pcm.data() + first * 2), size_t(n * 4)); return n; }
        std::vector<int16_t> mono(n);
        for (uint64_t i = 0; i < n; ++i) mono[i] = pcm[(first + i) * 2];
        x.mem.copyIn(out, reinterpret_cast<const uint8_t*>(mono.data()), size_t(n * 2));
        return n;
    }
    constexpr size_t kChunk = 4096;   // frames decoded per cursor read
    const bool stereo = afChannels(af) == 2;
    std::lock_guard<std::mutex> lock(*af.sourceMu);
    std::vector<int16_t> window(kChunk * 2), mono(kChunk);
    uint64_t done = 0;
    while (done < n) {
        const size_t got = af.source->read(first + done, window.data(), size_t(std::min<uint64_t>(kChunk, n - done)));
        if (!got) break;
        if (stereo) {
            x.mem.copyIn(out + uint32_t(done * 4), reinterpret_cast<const uint8_t*>(window.data()), got * 4);
        } else {
            for (size_t i = 0; i < got; ++i) mono[i] = window[i * 2];
            x.mem.copyIn(out + uint32_t(done * 2), reinterpret_cast<const uint8_t*>(mono.data()), got * 2);
        }
        done += got;
    }
    return done;
}
int32_t af_getProperty(Ctx& x, uint32_t fid, uint32_t prop, GuestPtr ioSize, GuestPtr outData) {
    auto& st = ATS(x);
    if (!st.files.count(fid) || !outData || !ioSize) return -50;
    const AudioFileInstance& af = st.files[fid];
    const uint32_t cap = x.mem.read<uint32_t>(ioSize);
    const uint32_t size = afPropertySize(af, prop);
    audioTrace("AudioFileGetProperty", prop, cap);
    if (!size) return kAudioFileUnsupportedProperty;
    if (cap < size) return 0x2173697A;   // '!siz' kAudioFileBadPropertySizeError
    x.mem.write<uint32_t>(ioSize, size);
    if (af.mp3) {
        const Audio::Mp3Packets& m = *af.mp3;
        const uint64_t frames = m.validFrames ? m.validFrames : uint64_t(m.packets.size()) * m.framesPerPacket;
        const double seconds = m.sampleRate ? double(frames) / double(m.sampleRate) : 0.0;
        auto format = [&](GuestPtr at) {   // AudioStreamBasicDescription of a variable-bit-rate compressed stream
            x.mem.write<double>(at, double(m.sampleRate));
            x.mem.write<uint32_t>(at + 8, kFormatMp3);
            x.mem.write<uint32_t>(at + 12, 0);
            x.mem.write<uint32_t>(at + 16, 0);                  // bytes per packet vary
            x.mem.write<uint32_t>(at + 20, m.framesPerPacket);
            x.mem.write<uint32_t>(at + 24, 0);
            x.mem.write<uint32_t>(at + 28, uint32_t(m.channels));
            x.mem.write<uint32_t>(at + 32, 0);
            x.mem.write<uint32_t>(at + 36, 0);
        };
        switch (prop) {
        case 0x64666D74: format(outData); break;                                       // 'dfmt'
        case 0x666C7374:                                                               // 'flst'
            format(outData);
            x.mem.write<uint32_t>(outData + 40, m.channels == 1 ? 0x00640001u : 0x00650002u);   // kAudioChannelLayoutTag_Mono / _Stereo
            x.mem.write<uint32_t>(outData + 44, 0);
            break;
        case 0x706E666F:                                                               // 'pnfo'
            x.mem.write<uint64_t>(outData, frames);
            x.mem.write<uint32_t>(outData + 8, uint32_t(m.primingFrames));
            x.mem.write<uint32_t>(outData + 12, uint32_t(m.remainderFrames));
            break;
        case 0x62636E74: x.mem.write<uint64_t>(outData, m.dataBytes); break;           // 'bcnt'
        case 0x65647572: x.mem.write<double>(outData, seconds); break;                 // 'edur'
        case 0x70636E74: x.mem.write<uint64_t>(outData, m.packets.size()); break;      // 'pcnt'
        case 0x70737A65: case 0x706B7562: x.mem.write<uint32_t>(outData, m.maxPacketSize); break;   // 'psze' 'pkub'
        case 0x66666D74: x.mem.write<uint32_t>(outData, 0x4D504733); break;            // 'ffmt' = 'MPG3'
        case 0x646F6666: x.mem.write<uint64_t>(outData, m.dataOffset); break;          // 'doff'
        case 0x62726174: x.mem.write<uint32_t>(outData, seconds > 0 ? uint32_t(double(m.dataBytes) * 8.0 / seconds) : 0); break;   // 'brat'
        case 0x6672706B: {   // 'frpk' FrameToPacket: mFrame in, mPacket and mFrameOffsetInPacket out
            const int64_t fpp = int64_t(m.framesPerPacket ? m.framesPerPacket : 1);
            const int64_t frame = int64_t(x.mem.read<uint64_t>(outData));
            const int64_t packet = frame / fpp;
            x.mem.write<uint64_t>(outData + 8, uint64_t(packet));
            x.mem.write<uint32_t>(outData + 16, uint32_t(frame - packet * fpp));
            break;
        }
        case 0x706B6672: {   // 'pkfr' PacketToFrame: mPacket in, mFrame out
            const int64_t packet = int64_t(x.mem.read<uint64_t>(outData + 8));
            x.mem.write<uint64_t>(outData, uint64_t(packet * int64_t(m.framesPerPacket)));
            x.mem.write<uint32_t>(outData + 16, 0);
            break;
        }
        default: defaulted(x, "AudioFileGetProperty(" + code4(prop) + ") of an MP3 left the output unwritten"); break;
        }
        if (std::getenv("HVM_AUDIO_TRACE")) {
            const char a = char(prop >> 24), b = char(prop >> 16), c = char(prop >> 8), d = char(prop);
            if (prop == 0x706E666F)
                std::fprintf(stderr, "[audio-trace] AudioFileGetProperty 'pnfo' valid=%llu priming=%d remainder=%d\n",
                             (unsigned long long)x.mem.read<uint64_t>(outData),
                             int(x.mem.read<uint32_t>(outData + 8)), int(x.mem.read<uint32_t>(outData + 12)));
            else if (prop == 0x65647572)
                std::fprintf(stderr, "[audio-trace] AudioFileGetProperty 'edur' %f\n", x.mem.read<double>(outData));
            else if (prop == 0x62636E74)
                std::fprintf(stderr, "[audio-trace] AudioFileGetProperty 'bcnt' %llu\n", (unsigned long long)x.mem.read<uint64_t>(outData));
            else if (prop == 0x70636E74)
                std::fprintf(stderr, "[audio-trace] AudioFileGetProperty 'pcnt' %llu\n", (unsigned long long)x.mem.read<uint64_t>(outData));
            else if (prop == 0x70737A65 || prop == 0x706B7562)
                std::fprintf(stderr, "[audio-trace] AudioFileGetProperty '%c%c%c%c' %u\n", a, b, c, d, x.mem.read<uint32_t>(outData));
            else if (prop == 0x64666D74)
                std::fprintf(stderr, "[audio-trace] AudioFileGetProperty 'dfmt' rate=%g fmt=%08x fpp=%u ch=%u\n",
                             x.mem.read<double>(outData), x.mem.read<uint32_t>(outData + 8),
                             x.mem.read<uint32_t>(outData + 20), x.mem.read<uint32_t>(outData + 28));
            else if (prop == 0x6672706B)
                std::fprintf(stderr, "[audio-trace] AudioFileGetProperty 'frpk' frame=%llu packet=%llu offset=%u\n",
                             (unsigned long long)x.mem.read<uint64_t>(outData),
                             (unsigned long long)x.mem.read<uint64_t>(outData + 8),
                             x.mem.read<uint32_t>(outData + 16));
        }
        return 0;
    }
    if (prop == 0x706E666F /* 'pnfo' packet table: decoded PCM has no priming or remainder */) {
        noteOnce(x, "AudioFile packet table priming/remainder (reported as 0; the source's are not read)");
        x.mem.write<uint64_t>(outData, afFrames(af));
        x.mem.write<uint32_t>(outData + 8, 0);
        x.mem.write<uint32_t>(outData + 12, 0);
    } else if (prop == 0x64666D74 /* 'dfmt' AudioStreamBasicDescription */ && cap >= 40) {
        x.mem.write<double>(outData + 0, afSampleRate(af));
        x.mem.write<uint32_t>(outData + 8, 0x6C70636D /* 'lpcm' */);
        x.mem.write<uint32_t>(outData + 12, 0x0C /* signed int | packed */);
        x.mem.write<uint32_t>(outData + 16, 2 * afChannels(af));
        x.mem.write<uint32_t>(outData + 20, 1);
        x.mem.write<uint32_t>(outData + 24, 2 * afChannels(af));
        x.mem.write<uint32_t>(outData + 28, afChannels(af));
        x.mem.write<uint32_t>(outData + 32, 16);
        x.mem.write<uint32_t>(outData + 36, 0);
    } else if (prop == 0x62636E74 /* 'bcnt' byte count */ && cap >= 8) {
        x.mem.write<uint64_t>(outData, afFrames(af) * 2 * afChannels(af));
    } else if (prop == 0x65647572 /* 'edur' estimated duration */ && cap >= 8) {
        x.mem.write<double>(outData, afDuration(af));
    } else if (prop == 0x70636E74 /* 'pcnt' audio data packet count */ && cap >= 8) {
        x.mem.write<uint64_t>(outData, afFrames(af));
    } else if ((prop == 0x70737A65 /* 'psze' */ || prop == 0x706B7562 /* 'pkub' */) && cap >= 4) {
        x.mem.write<uint32_t>(outData, 2 * afChannels(af));
    } else if (prop == 0x66666D74 /* 'ffmt' file format */ && cap >= 4) {
        x.mem.write<uint32_t>(outData, 0x63616666 /* 'caff' */);
    } else if (prop == 0x6672706B /* 'frpk' FrameToPacket: decoded PCM is one frame per packet */) {
        const int64_t frame = int64_t(x.mem.read<uint64_t>(outData));
        x.mem.write<uint64_t>(outData + 8, uint64_t(frame));
        x.mem.write<uint32_t>(outData + 16, 0);
    } else if (prop == 0x706B6672 /* 'pkfr' PacketToFrame */) {
        const int64_t packet = int64_t(x.mem.read<uint64_t>(outData + 8));
        x.mem.write<uint64_t>(outData, uint64_t(packet));
        x.mem.write<uint32_t>(outData + 16, 0);
    }
    return 0;
}
int32_t af_readBytes(Ctx& x, uint32_t fid, bool, int64_t inStartingByte, GuestPtr ioNumBytes, GuestPtr outBuffer) {
    auto& st = ATS(x);
    if (!st.files.count(fid) || !ioNumBytes || !outBuffer) return -50;
    const AudioFileInstance& af = st.files[fid];
    if (af.mp3) {   // bytes of the audio data, counted from its first packet
        const uint64_t start = std::min<uint64_t>(uint64_t(std::max<int64_t>(0, inStartingByte)), af.mp3->dataBytes);
        const uint32_t n = uint32_t(std::min<uint64_t>(x.mem.read<uint32_t>(ioNumBytes), af.mp3->dataBytes - start));
        if (n) x.mem.copyIn(outBuffer, af.rawBytes.data() + af.mp3->dataOffset + start, n);
        x.mem.write<uint32_t>(ioNumBytes, n);
        return n ? 0 : -39;   // kAudioFileEndOfFileError
    }
    const uint32_t bpf = 2 * afChannels(af);
    const uint64_t frames = afFrames(af);
    const uint32_t req = x.mem.read<uint32_t>(ioNumBytes);
    const uint64_t first = std::min<uint64_t>(uint64_t(std::max<int64_t>(0, inStartingByte)) / bpf, frames);
    const uint64_t want = std::min<uint64_t>(req / bpf, frames - first);
    const uint64_t n = want ? afCopyFrames(x, af, first, want, outBuffer) : 0;
    x.mem.write<uint32_t>(ioNumBytes, uint32_t(n * bpf));
    return 0;
}
int32_t af_close(Ctx& x, uint32_t fid) {
    auto& st = ATS(x);
    auto it = st.files.find(fid);
    if (it == st.files.end()) return -50;
    std::shared_ptr<AudioWriter> w = it->second.writer;
    st.files.erase(it);
    if (w) finishWriter(x, *w);
    return 0;
}

// AudioFileOpenWithCallbacks(clientData, read, write, getSize, setSize, typeHint, outFile):
// pull the whole file through the app's callbacks, then decode it like AudioFileOpenURL.
//   getSize(clientData) -> SInt64
//   read(clientData, SInt64 position, UInt32 count, void* buffer, UInt32* actual) -> OSStatus
// (32-bit iOS passes the SInt64 position in r1:r2, no register pairing.)
void af_openWithCallbacks(Ctx& x) {
    const uint32_t client = x.cpu.r[0], readFn = x.cpu.r[1], getSizeFn = x.cpu.r[3];
    const uint32_t sp = x.cpu.r[13];
    const uint32_t outFile = x.mem.read<uint32_t>(sp + 8);
    if (!readFn || !getSizeFn || !outFile) { x.cpu.r[0] = uint32_t(-50); return; }
    const int64_t size = int64_t(x.proc.callGuest(x.cpu, getSizeFn, {client}));
    if (size <= 0 || size > (256ll << 20)) { x.cpu.r[0] = uint32_t(1954115647); return; }   // 'typ?'
    const uint32_t chunk = 64u << 10;
    const uint32_t buf = x.proc.heap().alloc(chunk), actual = x.proc.heap().allocZeroed(4);
    std::vector<uint8_t> bytes;
    bytes.reserve(size_t(size));
    while (int64_t(bytes.size()) < size) {
        const uint64_t pos = bytes.size();
        const uint32_t want = uint32_t(std::min<int64_t>(chunk, size - int64_t(pos)));
        x.mem.write<uint32_t>(actual, 0);
        const int32_t rc = int32_t(uint32_t(x.proc.callGuest(x.cpu, readFn, {client, uint32_t(pos), uint32_t(pos >> 32), want, buf, actual})));
        const uint32_t got = x.mem.read<uint32_t>(actual);
        if (got) { const uint8_t* p = x.mem.host(buf); bytes.insert(bytes.end(), p, p + got); }
        if (rc != 0 || got == 0) break;
    }
    x.proc.heap().free(buf);
    x.proc.heap().free(actual);
    auto& st = ATS(x);
    AudioFileInstance af;
    af.id = st.nextFileId++;
    af.rawBytes = std::move(bytes);
    if (afStreamableMagic(af.rawBytes.data(), af.rawBytes.size())) {
        // openStream takes the bytes it is given, so it gets a copy; the file keeps its own for
        // ExtAudioFileWrapAudioFileID, which needs a second cursor.
        std::vector<uint8_t> copy = af.rawBytes;
        af.source = Audio::openStream(copy);
    }
    if (!af.source && !afIndexMp3(af)) af.decoded = decodeAudioBytes(x, af.rawBytes.data(), af.rawBytes.size());
    audioTrace("AudioFileOpenWithCallbacks", uint32_t(af.rawBytes.size()), af.mp3 ? af.mp3->packets.size() : afFrames(af));
    if (!af.mp3 && !af.source && af.decoded.stereoPcm.empty()) { x.cpu.r[0] = uint32_t(1954115647); return; }
    x.mem.write<uint32_t>(outFile, af.id);
    st.files[af.id] = std::move(af);
    x.cpu.r[0] = 0;
}
// AudioFileReadPacketData / AudioFileReadPackets(fid, useCache, ioNumBytes*, packetDescs, SInt64 startPacket,
// ioNumPackets*, outBuffer). Our files present 16-bit stereo LPCM: one packet = one 4-byte frame.
void af_readPackets(Ctx& x, bool numBytesIsInOut) {
    const uint32_t fid = x.cpu.r[0], ioNumBytes = x.cpu.r[2];
    const uint32_t sp = x.cpu.r[13];
    const int64_t start = int64_t((uint64_t(x.mem.read<uint32_t>(sp + 4)) << 32) | x.mem.read<uint32_t>(sp));
    const uint32_t ioNumPackets = x.mem.read<uint32_t>(sp + 8), out = x.mem.read<uint32_t>(sp + 12);
    auto& st = ATS(x);
    if (!st.files.count(fid) || !ioNumPackets || !out) { x.cpu.r[0] = uint32_t(-50); return; }
    const AudioFileInstance& af = st.files[fid];
    if (af.mp3) {
        // Whole packets, back to back, with a description of each: its offset in the caller's
        // buffer and its size. AudioFileReadPacketData stops at the buffer size it was given;
        // AudioFileReadPackets trusts the caller to have sized the buffer from the packet
        // size upper bound.
        const auto& packets = af.mp3->packets;
        const uint32_t descs = x.cpu.r[3];
        const uint64_t first = uint64_t(std::max<int64_t>(0, start));
        const uint32_t want = x.mem.read<uint32_t>(ioNumPackets);
        const uint64_t room = numBytesIsInOut && ioNumBytes ? x.mem.read<uint32_t>(ioNumBytes) : ~0ull;
        uint32_t n = 0, bytes = 0;
        while (n < want && first + n < packets.size()) {
            const auto& [offset, size] = packets[size_t(first + n)];
            if (uint64_t(bytes) + size > room) break;
            x.mem.copyIn(out + bytes, af.rawBytes.data() + offset, size);
            if (descs) {
                x.mem.write<uint64_t>(descs + n * 16, bytes);       // mStartOffset
                x.mem.write<uint32_t>(descs + n * 16 + 8, 0);        // mVariableFramesInPacket
                x.mem.write<uint32_t>(descs + n * 16 + 12, size);    // mDataByteSize
            }
            bytes += size;
            ++n;
        }
        audioTrace("AudioFileReadPackets", uint32_t(first), n);
        x.mem.write<uint32_t>(ioNumPackets, n);
        if (ioNumBytes) x.mem.write<uint32_t>(ioNumBytes, bytes);
        x.cpu.r[0] = 0;
        return;
    }
    const uint32_t bpf = 2 * afChannels(af);
    const uint64_t frames = afFrames(af);
    uint64_t want = x.mem.read<uint32_t>(ioNumPackets);
    if (numBytesIsInOut && ioNumBytes) want = std::min<uint64_t>(want, x.mem.read<uint32_t>(ioNumBytes) / bpf);
    const uint64_t first = uint64_t(std::max<int64_t>(0, start));
    const uint64_t asked = first >= frames ? 0 : std::min<uint64_t>(want, frames - first);
    const uint64_t n = asked ? afCopyFrames(x, af, first, asked, out) : 0;
    audioTrace("AudioFileReadPackets", uint32_t(first), n);
    x.mem.write<uint32_t>(ioNumPackets, uint32_t(n));
    if (ioNumBytes) x.mem.write<uint32_t>(ioNumBytes, uint32_t(n * bpf));
    x.cpu.r[0] = 0;
}

// ------------------------------------------------------------- ExtAudioFile ---
// Reads decoded audio in the app's "client" format: linear PCM of any common
// layout (int16, float32, 8.24 fixed, 8-bit; interleaved or not; mono/stereo),
// resampled linearly when the client rate differs.

struct Asbd {
    double sampleRate = 44100;
    uint32_t formatID = 0x6C70636D, flags = 0x0C, bytesPerPacket = 4, framesPerPacket = 1, bytesPerFrame = 4, channels = 2, bits = 16;
};
Asbd readAsbd(Ctx& x, GuestPtr p) {
    Asbd a;
    a.sampleRate = x.mem.read<double>(p);
    a.formatID = x.mem.read<uint32_t>(p + 8);
    a.flags = x.mem.read<uint32_t>(p + 12);
    a.bytesPerPacket = x.mem.read<uint32_t>(p + 16);
    a.framesPerPacket = x.mem.read<uint32_t>(p + 20);
    a.bytesPerFrame = x.mem.read<uint32_t>(p + 24);
    a.channels = x.mem.read<uint32_t>(p + 28);
    a.bits = x.mem.read<uint32_t>(p + 32);
    return a;
}
void writeAsbd(Ctx& x, GuestPtr p, const Asbd& a) {
    x.mem.write<double>(p, a.sampleRate);
    x.mem.write<uint32_t>(p + 8, a.formatID);
    x.mem.write<uint32_t>(p + 12, a.flags);
    x.mem.write<uint32_t>(p + 16, a.bytesPerPacket);
    x.mem.write<uint32_t>(p + 20, a.framesPerPacket);
    x.mem.write<uint32_t>(p + 24, a.bytesPerFrame);
    x.mem.write<uint32_t>(p + 28, a.channels);
    x.mem.write<uint32_t>(p + 32, a.bits);
    x.mem.write<uint32_t>(p + 36, 0);
}

struct AudioWriter {
    std::string path;
    uint32_t fileType = 0x63616666;   // 'caff'
    Asbd format;
    std::vector<uint8_t> data;        // the audio data, in `format`
    bool written = false;
};
uint32_t be32(uint32_t v) { return __builtin_bswap32(v); }
// Writes the collected data as the container the app asked for. Linear PCM only is laid out
// for WAV and AIFF; anything else goes into a CAF with the app's own format description.
void finishWriter(Ctx& x, AudioWriter& w) {
    if (w.written) return;
    w.written = true;
    std::vector<uint8_t> out;
    auto put = [&](const void* p, size_t n) { const uint8_t* b = static_cast<const uint8_t*>(p); out.insert(out.end(), b, b + n); };
    auto le32 = [&](uint32_t v) { put(&v, 4); };
    auto le16 = [&](uint16_t v) { put(&v, 2); };
    auto b32 = [&](uint32_t v) { v = be32(v); put(&v, 4); };
    auto b16 = [&](uint16_t v) { v = __builtin_bswap16(v); put(&v, 2); };
    auto b64 = [&](uint64_t v) { v = __builtin_bswap64(v); put(&v, 8); };
    const Asbd& f = w.format;
    const bool lpcm = f.formatID == 0x6C70636D;
    const bool isFloat = f.flags & 1, bigEndian = f.flags & 2;
    const uint32_t bytesPerSample = std::max<uint32_t>(1, f.bits / 8);
    auto swapped = [&](bool wantBig) {   // the data in the requested byte order
        std::vector<uint8_t> d = w.data;
        if (wantBig != bigEndian && bytesPerSample > 1)
            for (size_t i = 0; i + bytesPerSample <= d.size(); i += bytesPerSample) std::reverse(d.begin() + i, d.begin() + i + bytesPerSample);
        return d;
    };
    if (lpcm && w.fileType == 0x57415645 /* 'WAVE' */) {
        const auto d = swapped(false);
        put("RIFF", 4); le32(uint32_t(36 + d.size())); put("WAVEfmt ", 8); le32(16);
        le16(isFloat ? 3 : 1); le16(uint16_t(f.channels)); le32(uint32_t(f.sampleRate));
        le32(uint32_t(f.sampleRate) * f.bytesPerFrame); le16(uint16_t(f.bytesPerFrame)); le16(uint16_t(f.bits));
        put("data", 4); le32(uint32_t(d.size())); put(d.data(), d.size());
    } else if (lpcm && (w.fileType == 0x41494646 || w.fileType == 0x41494643) /* 'AIFF' 'AIFC' */) {
        const auto d = swapped(true);
        const uint32_t frames = f.bytesPerFrame ? uint32_t(d.size() / f.bytesPerFrame) : 0;
        put("FORM", 4); b32(uint32_t(4 + 8 + 18 + 8 + 8 + d.size())); put("AIFF", 4);
        put("COMM", 4); b32(18); b16(uint16_t(f.channels)); b32(frames); b16(uint16_t(f.bits));
        // 80-bit extended sample rate
        int exponent = 0; double m = std::frexp(f.sampleRate, &exponent);
        b16(uint16_t(exponent - 1 + 16383)); b64(uint64_t(std::ldexp(m, 64)));
        put("SSND", 4); b32(uint32_t(8 + d.size())); b32(0); b32(0); put(d.data(), d.size());
    } else {
        put("caff", 4); b16(1); b16(0);
        put("desc", 4); b64(32);
        uint64_t rate; std::memcpy(&rate, &f.sampleRate, 8); b64(rate);
        b32(f.formatID); b32(lpcm ? ((isFloat ? 1u : 0u) | (bigEndian ? 0u : 2u)) : f.flags);
        b32(f.bytesPerPacket); b32(f.framesPerPacket); b32(f.channels); b32(f.bits);
        put("data", 4); b64(4 + w.data.size()); b32(0); put(w.data.data(), w.data.size());
    }
    std::ofstream o(x.proc.fenced(w.path), std::ios::binary | std::ios::trunc);
    o.write(reinterpret_cast<const char*>(out.data()), std::streamsize(out.size()));
    if (!o) x.proc.logf(LogLevel::Warning, "AudioFile: could not write %s", w.path.c_str());
}
std::shared_ptr<AudioWriter> newWriter(Ctx& x, uint32_t url, uint32_t fileType, GuestPtr fmt) {
    auto w = std::make_shared<AudioWriter>();
    w->path = Foundation::urlFilePath(x, url);
    w->fileType = fileType;
    w->format = readAsbd(x, fmt);
    if (!w->format.bytesPerFrame && w->format.formatID == 0x6C70636D)
        w->format.bytesPerFrame = w->format.bytesPerPacket = std::max<uint32_t>(1, w->format.bits / 8) * std::max<uint32_t>(1, w->format.channels);
    return w;
}
void writeAt(AudioWriter& w, uint64_t offset, const uint8_t* p, size_t n) {
    if (offset + n > (512ull << 20)) return;   // a recording, not a disk filler
    if (w.data.size() < offset + n) w.data.resize(size_t(offset + n));
    std::memcpy(w.data.data() + offset, p, n);
}
// AudioFileCreateWithURL(url, fileType, format, flags, outFile)
int32_t af_createWithURL(Ctx& x, uint32_t url, uint32_t fileType, GuestPtr fmt, uint32_t, GuestPtr outFile) {
    if (!url || !fmt || !outFile) return -50;
    auto& st = ATS(x);
    AudioFileInstance af;
    af.id = st.nextFileId++;
    af.writer = newWriter(x, url, fileType, fmt);
    { std::ofstream touch(af.writer->path, std::ios::binary | std::ios::trunc); if (!touch) return -54; }   // permErr
    x.mem.write<uint32_t>(outFile, af.id);
    st.files[af.id] = std::move(af);
    return 0;
}
// AudioFileWriteBytes(fid, useCache, SInt64 startingByte (r2:r3), UInt32* ioNumBytes, const void* buffer)
void af_writeBytes(Ctx& x) {
    auto& st = ATS(x);
    const uint32_t fid = x.cpu.r[0], sp = x.cpu.r[13];
    const uint64_t start = (uint64_t(x.cpu.r[3]) << 32) | x.cpu.r[2];
    const uint32_t ioNum = x.mem.read<uint32_t>(sp), buf = x.mem.read<uint32_t>(sp + 4);
    auto it = st.files.find(fid);
    if (it == st.files.end() || !it->second.writer || !ioNum || !buf) { x.cpu.r[0] = uint32_t(-50); return; }
    const uint32_t n = x.mem.read<uint32_t>(ioNum);
    writeAt(*it->second.writer, start, x.mem.host(buf), n);
    x.cpu.r[0] = 0;
}
// AudioFileWritePackets(fid, useCache, numBytes, packetDescs, SInt64 startPacket (stack), UInt32* ioNumPackets, buffer)
void af_writePackets(Ctx& x) {
    auto& st = ATS(x);
    const uint32_t fid = x.cpu.r[0], numBytes = x.cpu.r[2], sp = x.cpu.r[13];
    const uint64_t startPacket = (uint64_t(x.mem.read<uint32_t>(sp + 4)) << 32) | x.mem.read<uint32_t>(sp);
    const uint32_t ioPackets = x.mem.read<uint32_t>(sp + 8), buf = x.mem.read<uint32_t>(sp + 12);
    auto it = st.files.find(fid);
    if (it == st.files.end() || !it->second.writer || !buf) { x.cpu.r[0] = uint32_t(-50); return; }
    AudioWriter& w = *it->second.writer;
    const uint64_t offset = w.format.bytesPerPacket ? startPacket * w.format.bytesPerPacket : w.data.size();
    writeAt(w, offset, x.mem.host(buf), numBytes);
    (void)ioPackets;   // all packets are written
    x.cpu.r[0] = 0;
}
// Properties of a file being written (a magic cookie, a channel layout): accepted. A file
// opened for reading has none to set.
int32_t af_setProperty(Ctx& x, uint32_t fid, uint32_t, uint32_t, GuestPtr) {
    auto& st = ATS(x);
    auto it = st.files.find(fid);
    if (it == st.files.end()) return -50;
    return it->second.writer ? 0 : 0x7074793F;   // 'pty?'
}

struct ExtFile {
    DecodedAudio audio;
    std::shared_ptr<Audio::AudioSource> source;
    std::unique_ptr<Audio::SourceWindow> window;
    uint64_t frames() const { return source ? source->frames() : audio.stereoPcm.size() / 2; }
    Asbd file, client;
    double pos = 0;   // in source frames
    std::shared_ptr<AudioWriter> writer;   // set for a file being written
};
struct ExtAudioState { explicit ExtAudioState(Process&) {} uint32_t next = 0x45580001; std::unordered_map<uint32_t, ExtFile> files; };
ExtAudioState& EAS(Ctx& x) { return x.proc.service<ExtAudioState>(); }

Asbd fileFormatOf(const DecodedAudio& d) {
    Asbd a;
    a.sampleRate = d.sampleRate;
    a.channels = uint32_t(std::clamp(d.channels, 1, 2));
    a.bits = 16;
    a.flags = 0x0C;   // signed integer, packed
    a.bytesPerFrame = a.bytesPerPacket = 2 * a.channels;
    return a;
}

uint32_t newExtFile(Ctx& x, DecodedAudio audio, std::shared_ptr<Audio::AudioSource> source = {}) {
    ExtFile f;
    f.audio = std::move(audio);
    if (source) {
        f.audio.sampleRate = source->sampleRate();
        f.audio.channels = source->channels();
        f.source = std::move(source);
        f.window = std::make_unique<Audio::SourceWindow>();
    }
    f.file = f.client = fileFormatOf(f.audio);
    auto& st = EAS(x);
    const uint32_t id = st.next++;
    st.files[id] = std::move(f);
    return id;
}

int32_t eaf_openURL(Ctx& x, uint32_t url, GuestPtr out) {
    if (!url || !out) return -50;
    const std::string path = Foundation::urlFilePath(x, url);
    if (auto source = Audio::openStream(path)) {
        x.mem.write<uint32_t>(out, newExtFile(x, {}, std::move(source)));
        return 0;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) return -43;   // fnfErr
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    DecodedAudio d = decodeAudioBytes(x, bytes.data(), bytes.size());
    if (d.stereoPcm.empty()) {
        x.proc.reportMissing("ExtAudioFile: audio format of " + path.substr(path.find_last_of('/') + 1) + " (needs a decoder; plays silence)");
        d.stereoPcm.assign(size_t(std::max(1.0, d.duration * d.sampleRate)) * 2, 0);
    }
    x.mem.write<uint32_t>(out, newExtFile(x, std::move(d)));
    return 0;
}
int32_t eaf_wrap(Ctx& x, uint32_t afid, bool, GuestPtr out) {
    auto& st = ATS(x);
    if (!st.files.count(afid) || !out) return -50;
    AudioFileInstance& af = st.files[afid];
    // ExtAudioFile hands out decoded audio. An MP3 AudioFile holds only its packets until now, and a
    // streamed one only its cursor; ExtAudioFile gets a cursor of its own.
    if ((af.mp3 || af.source) && af.decoded.stereoPcm.empty()) {
        std::shared_ptr<Audio::AudioSource> source;
        if (!af.path.empty()) {
            source = Audio::openStream(x.proc.fenced(af.path));
        } else {
            auto bytes = af.rawBytes;
            source = Audio::openStream(bytes);
        }
        if (source) {
            x.mem.write<uint32_t>(out, newExtFile(x, {}, std::move(source)));
            return 0;
        }
    }
    if (af.mp3 && af.decoded.stereoPcm.empty()) af.decoded = decodeAudioBytes(x, af.rawBytes.data(), af.rawBytes.size());
    if (af.decoded.stereoPcm.empty()) return 1954115647;   // 'typ?' nothing this file's audio can be decoded to
    x.mem.write<uint32_t>(out, newExtFile(x, af.decoded));
    return 0;
}
int32_t eaf_dispose(Ctx& x, uint32_t id) {
    auto& st = EAS(x);
    auto it = st.files.find(id);
    if (it == st.files.end()) return -50;
    std::shared_ptr<AudioWriter> w = it->second.writer;
    st.files.erase(it);
    if (w) finishWriter(x, *w);
    return 0;
}
// ExtAudioFileCreateWithURL(url, fileType, streamDesc, channelLayout, flags, outRef)
int32_t eaf_createWithURL(Ctx& x, uint32_t url, uint32_t fileType, GuestPtr desc, GuestPtr, uint32_t, GuestPtr out) {
    if (!url || !desc || !out) return -50;
    ExtFile f;
    f.writer = newWriter(x, url, fileType, desc);
    f.file = f.client = f.writer->format;
    { std::ofstream touch(f.writer->path, std::ios::binary | std::ios::trunc); if (!touch) return -54; }
    auto& st = EAS(x);
    const uint32_t id = st.next++;
    st.files[id] = std::move(f);
    x.mem.write<uint32_t>(out, id);
    return 0;
}
// ExtAudioFileWrite(ref, frames, AudioBufferList*): client frames appended in the file format.
// Interleaved 16-bit and 32-bit float client data convert to a 16-bit or float file format.
int32_t eaf_write(Ctx& x, uint32_t id, uint32_t frames, GuestPtr abl) {
    auto& st = EAS(x);
    auto it = st.files.find(id);
    if (it == st.files.end() || !it->second.writer || !abl) return -50;
    ExtFile& f = it->second;
    if (!x.mem.read<uint32_t>(abl)) return 0;
    const uint32_t data = x.mem.read<uint32_t>(abl + 12), bytes = x.mem.read<uint32_t>(abl + 8);
    if (!data) return -50;
    const Asbd& c = f.client;
    const Asbd& fileFmt = f.file;
    const uint32_t channels = std::max<uint32_t>(1, c.channels);
    const uint32_t samples = std::min<uint32_t>(frames * channels, bytes / std::max<uint32_t>(1, c.bits / 8));
    std::vector<uint8_t> out;
    if (c.bits == fileFmt.bits && (c.flags & 1) == (fileFmt.flags & 1) && c.channels == fileFmt.channels) {
        out.assign(x.mem.host(data), x.mem.host(data) + std::min<size_t>(bytes, size_t(frames) * c.bytesPerFrame));
    } else {
        for (uint32_t i = 0; i < samples; ++i) {
            double s;
            if (c.flags & 1) { float v; std::memcpy(&v, x.mem.host(data + i * 4), 4); s = v; }
            else s = int16_t(x.mem.read<uint16_t>(data + i * 2)) / 32768.0;
            if (fileFmt.flags & 1) { const float v = float(s); const uint8_t* b = reinterpret_cast<const uint8_t*>(&v); out.insert(out.end(), b, b + 4); }
            else { const int16_t v = int16_t(std::clamp(s * 32767.0, -32768.0, 32767.0)); const uint8_t* b = reinterpret_cast<const uint8_t*>(&v); out.insert(out.end(), b, b + 2); }
        }
    }
    writeAt(*f.writer, f.writer->data.size(), out.data(), out.size());
    return 0;
}

constexpr uint32_t kEafFileFormat = 0x66666D74 /* ffmt */, kEafClientFormat = 0x63666D74 /* cfmt */,
                   kEafLengthFrames = 0x2366726D /* #frm */, kEafAudioFile = 0x6166696C /* afil */;

int32_t eaf_getPropertyInfo(Ctx& x, uint32_t, uint32_t prop, GuestPtr outSize, GuestPtr outWritable) {
    if (outSize) x.mem.write<uint32_t>(outSize, prop == kEafLengthFrames ? 8 : prop == kEafAudioFile ? 4 : 40);
    if (outWritable) x.mem.write<uint8_t>(outWritable, prop == kEafClientFormat ? 1 : 0);
    return 0;
}
int32_t eaf_getProperty(Ctx& x, uint32_t id, uint32_t prop, GuestPtr ioSize, GuestPtr out) {
    auto it = EAS(x).files.find(id);
    if (it == EAS(x).files.end() || !out) return -50;
    const ExtFile& f = it->second;
    if (prop == kEafFileFormat || prop == kEafClientFormat) {
        writeAsbd(x, out, prop == kEafFileFormat ? f.file : f.client);
        if (ioSize) x.mem.write<uint32_t>(ioSize, 40);
    } else if (prop == kEafLengthFrames) {
        x.mem.write<uint64_t>(out, f.frames());
        if (ioSize) x.mem.write<uint32_t>(ioSize, 8);
    } else if (prop == kEafAudioFile) {
        x.mem.write<uint32_t>(out, 0);
        if (ioSize) x.mem.write<uint32_t>(ioSize, 4);
    } else if (prop == 0x61636E76) {   // 'acnv' kExtAudioFileProperty_AudioConverter: the file stands for its converter
        x.mem.write<uint32_t>(out, id);
        if (ioSize) x.mem.write<uint32_t>(ioSize, 4);
    } else {
        return 0x77686174;   // 'what': kAudioFileUnsupportedPropertyError-ish
    }
    return 0;
}
int32_t eaf_setProperty(Ctx& x, uint32_t id, uint32_t prop, uint32_t, GuestPtr data) {
    auto it = EAS(x).files.find(id);
    if (it == EAS(x).files.end() || !data) return -50;
    if (prop == kEafClientFormat) {
        Asbd c = readAsbd(x, data);
        if (c.formatID != 0x6C70636D) return 0x666D743F;   // 'fmt?'
        c.channels = std::clamp<uint32_t>(c.channels, 1, 8);
        if (!c.bits) c.bits = 16;
        if (c.sampleRate <= 0) c.sampleRate = it->second.file.sampleRate;
        it->second.client = c;
    }
    return 0;
}

int32_t eaf_read(Ctx& x, uint32_t id, GuestPtr ioFrames, GuestPtr abl) {
    auto it = EAS(x).files.find(id);
    if (it == EAS(x).files.end() || !ioFrames || !abl) return -50;
    ExtFile& f = it->second;
    const Asbd& c = f.client;
    const bool isFloat = c.flags & 1, nonInterleaved = c.flags & 0x20;
    const uint32_t bps = std::max<uint32_t>(1, c.bits / 8);
    const uint32_t fracBits = (c.flags >> 7) & 0x3F;     // kLinearPCMFormatFlagsSampleFraction (8.24 fixed)
    const uint32_t nbuf = x.mem.read<uint32_t>(abl);
    const uint32_t chPerBuf = nonInterleaved ? 1 : c.channels;
    // Frames that fit in the smallest buffer.
    uint32_t want = x.mem.read<uint32_t>(ioFrames);
    for (uint32_t b = 0; b < nbuf; ++b) {
        const uint32_t cap = x.mem.read<uint32_t>(abl + 4 + b * 12 + 4);
        want = std::min(want, cap / std::max<uint32_t>(1, bps * chPerBuf));
    }
    const uint64_t srcFrames = f.frames();
    const double step = double(f.audio.sampleRate) / std::max(1.0, c.sampleRate);
    uint32_t done = 0;
    auto put = [&](uint32_t b, uint32_t index, float v) {
        const uint32_t base = x.mem.read<uint32_t>(abl + 4 + b * 12 + 8);
        const uint32_t a = base + index * bps;
        if (isFloat && bps == 4) x.mem.write<float>(a, v);
        else if (bps == 4) x.mem.write<int32_t>(a, int32_t(std::clamp(double(v), -1.0, 0.9999999) * double(fracBits ? (1u << fracBits) : 2147483648.0)));
        else if (bps == 2) x.mem.write<int16_t>(a, int16_t(std::clamp(v * 32767.0f, -32768.0f, 32767.0f)));
        else if (bps == 1) x.mem.write<uint8_t>(a, uint8_t(std::clamp(v * 127.0f + 128.0f, 0.0f, 255.0f)));
    };
    for (; done < want; ++done) {
        const double sp = f.pos + double(done) * step;
        const size_t i0 = size_t(sp);
        if (i0 >= srcFrames) break;
        const uint64_t i1 = std::min<uint64_t>(i0 + 1, srcFrames - 1);
        const float t = float(sp - double(i0));
        float lr[2];
        int16_t current[2], next[2];
        if (f.source) {
            if (!f.window->pair(*f.source, i0, current, next)) break;
        } else {
            std::copy_n(f.audio.stereoPcm.data() + i0 * 2, 2, current);
            std::copy_n(f.audio.stereoPcm.data() + i1 * 2, 2, next);
        }
        for (int ch = 0; ch < 2; ++ch)
            lr[ch] = (float(current[ch]) * (1 - t) + float(next[ch]) * t) / 32768.0f;
        for (uint32_t ch = 0; ch < c.channels; ++ch) {
            const float v = c.channels == 1 ? (lr[0] + lr[1]) * 0.5f : lr[std::min<uint32_t>(ch, 1)];
            if (nonInterleaved) { if (ch < nbuf) put(ch, done, v); }
            else put(0, done * c.channels + ch, v);
        }
    }
    f.pos += double(done) * step;
    for (uint32_t b = 0; b < nbuf; ++b) x.mem.write<uint32_t>(abl + 4 + b * 12 + 4, done * bps * chPerBuf);
    x.mem.write<uint32_t>(ioFrames, done);
    return 0;
}
// ExtAudioFileSeek(ref, SInt64 frame): frame in r1:r2 (iOS passes 64-bit arguments without register pairing).
void eaf_seek(Ctx& x) {
    auto it = EAS(x).files.find(x.cpu.r[0]);
    if (it == EAS(x).files.end()) { x.cpu.r[0] = uint32_t(-50); return; }
    const int64_t frame = int64_t((uint64_t(x.cpu.r[2]) << 32) | x.cpu.r[1]);
    auto& f = it->second;
    f.pos = double(std::max<int64_t>(0, frame)) * double(f.audio.sampleRate) / std::max(1.0, f.client.sampleRate);
    if (f.source) f.pos = std::min(f.pos, double(f.frames()));
    x.cpu.r[0] = 0;
}
int32_t eaf_tell(Ctx& x, uint32_t id, GuestPtr out) {
    auto it = EAS(x).files.find(id);
    if (it == EAS(x).files.end() || !out) return -50;
    x.mem.write<uint64_t>(out, uint64_t(it->second.pos * std::max(1.0, it->second.client.sampleRate) / double(it->second.audio.sampleRate)));
    return 0;
}

// The component handle is 1 + the index of the description asked for, so the unit made
// from it knows whether it is an output unit or a mixer.
uint32_t ac_findNext(Ctx& x, uint32_t, GuestPtr desc) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    std::array<uint32_t, 5> d{};
    if (desc) for (int i = 0; i < 5; ++i) d[size_t(i)] = x.mem.read<uint32_t>(desc + uint32_t(i) * 4);
    for (size_t i = 0; i < st.components.size(); ++i) if (st.components[i] == d) return uint32_t(i + 1);
    if (st.components.size() >= 256) return 1;
    st.components.push_back(d);
    return uint32_t(st.components.size());
}
int32_t ac_instanceNew(Ctx& x, uint32_t component, GuestPtr outUnit) {
    if (!outUnit) return -50;
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    const uint32_t uid = st.nextUnitId++;
    st.units[uid].id = uid;
    if (component >= 1 && component <= st.components.size())
        for (int i = 0; i < 5; ++i) st.units[uid].desc[i] = st.components[component - 1][size_t(i)];
    audioTrace("AudioComponentInstanceNew", uid, (uint64_t(st.units[uid].desc[0]) << 32) | st.units[uid].desc[1]);
    x.mem.write<uint32_t>(outUnit, uid);
    return 0;
}
void auReleaseBuffers(Ctx& x, AudioUnitInstance& u) {
    if (u.bufferList) x.proc.heap().free(u.bufferList);
    if (u.bufferStorage) x.proc.heap().free(u.bufferStorage);
    u.bufferList = u.bufferStorage = u.bufferBytes = 0;
}
void auRelease(Ctx& x, AudioUnitInstance& u) {
    u.running = false;
    if (u.voice) MX(x.proc).release(u.voice);
    u.voice = 0;
    auReleaseBuffers(x, u);
    if (u.actionFlags) x.proc.heap().free(u.actionFlags);
    if (u.timeStamp) x.proc.heap().free(u.timeStamp);
    u.actionFlags = u.timeStamp = 0;
}
int32_t ac_dispose(Ctx& x, uint32_t uid) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.units.find(uid);
    if (it == st.units.end()) return -50;
    const std::map<uint32_t, uint32_t> buses = it->second.buses;
    auRelease(x, it->second);
    st.units.erase(it);
    for (const auto& [element, bus] : buses) {
        auto b = st.units.find(bus);
        if (b == st.units.end()) continue;
        auRelease(x, b->second);
        st.units.erase(b);
    }
    return 0;
}
// The unit that stands for one input of a mixer, made the first time the input is named.
AudioUnitInstance& auBus(AudioToolboxState& st, AudioUnitInstance& mixer, uint32_t element) {
    auto it = mixer.buses.find(element);
    if (it != mixer.buses.end()) return st.units[it->second];
    const uint32_t uid = st.nextUnitId++;
    mixer.buses[element] = uid;   // before st.units grows: `mixer` lives in that map (references stay valid)
    AudioUnitInstance& b = st.units[uid];
    b.id = uid;
    b.busNumber = element;
    return b;
}
Audio::VoiceParams auVoiceParams(const AudioUnitInstance& u) {
    Audio::VoiceParams p;
    p.gain = u.gain;
    p.pan = u.pan;
    p.pitch = u.rate;
    return p;
}
// The mixer inputs an output unit plays: those of the mixer connected to it.
std::vector<uint32_t> auSourceBuses(AudioToolboxState& st, const AudioUnitInstance& out) {
    std::vector<uint32_t> ids;
    auto src = out.source ? st.units.find(out.source) : st.units.end();
    if (src != st.units.end()) for (const auto& [element, bus] : src->second.buses) ids.push_back(bus);
    return ids;
}
// Stack of the thread that calls an AudioUnit render callback (CoreAudio I/O thread size).
constexpr uint32_t kAudioRenderStack = 512u << 10;
int32_t au_init(Ctx& x, uint32_t uid) {
    audioTrace("AudioUnitInitialize", uid);
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.units.find(uid);
    if (it == st.units.end()) return -50;
    it->second.initialized = true;
    return 0;
}
// Pauses the units a mixer renders: its inputs' voices and the units connected to its inputs
// (converters with queued sound, nested mixers), without starting anything.
void auPauseFeeders(Ctx& x, AudioToolboxState& st, uint32_t mixer, int depth) {
    auto m = st.units.find(mixer);
    if (m == st.units.end() || depth > 3) return;
    std::vector<uint32_t> buses;
    for (const auto& [element, bus] : m->second.buses) buses.push_back(bus);
    for (uint32_t bus : buses) {
        auto b = st.units.find(bus);
        if (b == st.units.end()) continue;
        b->second.running = false;   // an input with its own callback (a nested mixer's inputs too)
        if (b->second.voice) MX(x.proc).setPaused(b->second.voice, true);
        if (!b->second.feeder) continue;
        auto f = st.units.find(b->second.feeder);
        if (f == st.units.end()) continue;
        if (f->second.isMixer()) { auPauseFeeders(x, st, f->first, depth + 1); continue; }
        f->second.running = false;
        if (f->second.voice) MX(x.proc).setPaused(f->second.voice, true);
    }
}
int32_t au_stop(Ctx& x, uint32_t uid) {
    audioTrace("AudioOutputUnitStop", uid);
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.units.find(uid);
    if (it == st.units.end()) return -50;
    it->second.running = false;
    if (it->second.voice) MX(x.proc).setPaused(it->second.voice, true);
    for (uint32_t bus : auSourceBuses(st, it->second)) {
        AudioUnitInstance& b = st.units[bus];
        b.running = false;
        if (b.voice) MX(x.proc).setPaused(b.voice, true);
    }
    if (it->second.source) auPauseFeeders(x, st, it->second.source, 0);
    if (it->second.isMixer()) auPauseFeeders(x, st, uid, 0);
    return 0;
}
int32_t au_uninit(Ctx& x, uint32_t uid) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.units.find(uid);
    if (it == st.units.end()) return -50;
    au_stop(x, uid);
    it->second.initialized = false;
    return 0;
}
// Frames per render call. iOS asks a RemoteIO callback for a power of two (1024 by default,
// 256-512 with a short preferred I/O duration), and mixers written for it process in blocks
// that divide it: Minion Rush's mixer loops forever when asked for 441 frames. About 10 ms,
// rounded up to a power of two; an input played faster or slower is consumed at that rate.
uint32_t auRenderFrames(double sampleRate, double rate) {
    const double ideal = sampleRate * 0.01;
    uint32_t n = 64;
    while (n < ideal && n < 4096) n <<= 1;
    if (rate == 1.0) return n;
    return std::clamp<uint32_t>(uint32_t(std::lround(n * rate)), 1, 4096);
}
bool auPrepareBuffers(Ctx& x, AudioUnitInstance& u, uint32_t frames) {
    const bool nonInterleaved = (u.formatFlags & 32) != 0;
    const uint32_t bps = u.bits / 8, nbuf = nonInterleaved ? u.channels : 1;
    const uint32_t bytesPerBuffer = frames * (nonInterleaved ? bps : u.bytesPerFrame);
    const uint32_t total = bytesPerBuffer * nbuf;
    if (!bps || !nbuf || !bytesPerBuffer || total / nbuf != bytesPerBuffer) return false;
    if (!u.bufferList) u.bufferList = x.proc.heap().allocZeroed(4 + nbuf * 12);
    if (total > u.bufferBytes) {
        if (u.bufferStorage) x.proc.heap().free(u.bufferStorage);
        u.bufferStorage = x.proc.heap().alloc(total);
        u.bufferBytes = total;
    }
    if (!u.actionFlags) u.actionFlags = x.proc.heap().allocZeroed(4);
    if (!u.timeStamp) u.timeStamp = x.proc.heap().allocZeroed(64);
    std::memset(x.mem.host(u.bufferStorage), 0, total);
    x.mem.write<uint32_t>(u.bufferList, nbuf);
    for (uint32_t b = 0; b < nbuf; ++b) {
        const uint32_t at = u.bufferList + 4 + b * 12;
        x.mem.write<uint32_t>(at, nonInterleaved ? 1 : u.channels);
        x.mem.write<uint32_t>(at + 4, bytesPerBuffer);
        x.mem.write<uint32_t>(at + 8, u.bufferStorage + b * bytesPerBuffer);
    }
    x.mem.write<uint32_t>(u.actionFlags, 0);
    x.mem.write<double>(u.timeStamp, u.sampleTime);
    x.mem.write<uint32_t>(u.timeStamp + 56, 1); // kAudioTimeStampSampleTimeValid
    return true;
}
void auPump(Process& p, CPU::Cpu& c, uint32_t uid) {
    auto& st = p.service<AudioToolboxState>();
    auto it = st.units.find(uid);
    if (it == st.units.end()) { audioTrace("AudioUnitPumpMissing", uid); return; }
    if (!it->second.running) { audioTrace("AudioUnitPumpStopped", uid); return; }
    if (!it->second.renderCallback) { audioTrace("AudioUnitPumpNoCallback", uid); return; }
    AudioUnitInstance& u = it->second;
    // A mixer input played faster or slower is consumed at that rate.
    const uint32_t frames = auRenderFrames(u.sampleRate, double(u.rate));
    Ctx x{p, c, p.mem()};
    if (!auPrepareBuffers(x, u, frames)) { audioTrace("AudioUnitPumpBufferFailure", uid); return; }
    const uint32_t cb = u.renderCallback, ud = u.renderUserData;
    const uint32_t flags = u.actionFlags, ts = u.timeStamp, abl = u.bufferList;
    const bool first = u.sampleTime == 0;
    if (first) audioTrace("AudioUnitRenderBegin", uid, cb);
    const int32_t status = int32_t(uint32_t(p.callGuest(c, cb, {ud, flags, ts, u.busNumber, frames, abl})));
    if (first) audioTrace("AudioUnitRenderEnd", uid, uint32_t(status));
    it = st.units.find(uid); // the callback may stop, uninitialize or dispose the unit
    if (it == st.units.end()) { audioTrace("AudioUnitPumpDisposed", uid); return; }
    if (status != 0) { audioTrace("AudioUnitPumpCallbackError", uid, uint32_t(status)); return; }
    u = it->second;
    if (!u.running) { audioTrace("AudioUnitPumpStoppedByCallback", uid); return; }
    u.sampleTime += frames;
    const bool nonInterleaved = (u.formatFlags & 32) != 0;
    const uint32_t bps = u.bits / 8, expectedBuffers = nonInterleaved ? u.channels : 1;
    if (x.mem.read<uint32_t>(abl) != expectedBuffers) { audioTrace("AudioUnitPumpBufferCount", uid); return; }
    std::vector<uint32_t> data(expectedBuffers);
    for (uint32_t b = 0; b < expectedBuffers; ++b) {
        const uint32_t at = abl + 4 + b * 12;
        const uint32_t size = x.mem.read<uint32_t>(at + 4);
        data[b] = x.mem.read<uint32_t>(at + 8);
        const uint32_t need = frames * (nonInterleaved ? bps : u.bytesPerFrame);
        if (!data[b] || size < need) { audioTrace("AudioUnitPumpShortBuffer", uid, size); return; }
    }
    const bool isFloat = (u.formatFlags & 1) != 0, isSigned = (u.formatFlags & 4) != 0;
    const bool bigEndian = (u.formatFlags & 2) != 0;
    auto sample = [&](uint32_t frame, uint32_t channel) -> int16_t {
        const uint32_t b = nonInterleaved ? channel : 0;
        const uint32_t offset = nonInterleaved ? frame * bps : frame * u.bytesPerFrame + channel * bps;
        uint64_t raw = 0;
        for (uint32_t i = 0; i < bps; ++i) {
            const uint32_t j = bigEndian ? bps - 1 - i : i;
            raw |= uint64_t(x.mem.read<uint8_t>(data[b] + offset + j)) << (i * 8);
        }
        double v = 0;
        if (isFloat && bps == 4) {
            const uint32_t bits = uint32_t(raw);
            float f;
            std::memcpy(&f, &bits, sizeof f);
            v = f;
        } else if (isFloat && bps == 8) {
            double d;
            std::memcpy(&d, &raw, sizeof d);
            v = d;
        } else {
            const uint32_t sign = u.bits - 1;
            int64_t s = int64_t(raw);
            if (isSigned && (raw & (uint64_t(1) << sign))) s = int64_t(raw | (~uint64_t(0) << u.bits));
            if (!isSigned) s -= int64_t(uint64_t(1) << sign);
            v = double(s) / double(uint64_t(1) << sign);
        }
        return int16_t(std::clamp(v * 32767.0, -32768.0, 32767.0));
    };
    std::vector<int16_t> stereo(size_t(frames) * 2);
    for (uint32_t f = 0; f < frames; ++f) {
        stereo[f * 2] = sample(f, 0);
        stereo[f * 2 + 1] = sample(f, u.channels > 1 ? 1 : 0);
    }
    if (first || (uint64_t(u.sampleTime) / frames) % 100 == 1) {
        audioTrace("AudioUnitFormat", uid, (uint64_t(u.formatFlags) << 32) | u.channels);
        audioTrace("AudioUnitRate", uid, uint32_t(std::lround(u.sampleRate)));
        audioTrace("AudioUnitPcmNonzero", uid, uint64_t(std::count_if(stereo.begin(), stereo.end(), [](int16_t s) { return s != 0; })));
    }
    MX(p).enqueue(u.voice, sharePcm(stereo), int(std::lround(u.sampleRate)), u.nextTag++);
}
// Plays a mixer's inputs: each enabled input is pulled from its callback, or from the unit
// connected to it, into a host voice of its own, so the host mixer does the resampling, gain
// and panning. An input fed by another mixer plays that mixer's inputs.
void auPumpMixerInputs(Ctx& x, AudioToolboxState& st, uint32_t mixer, int depth) {
    auto m = st.units.find(mixer);
    if (m == st.units.end() || depth > 3) return;
    std::vector<uint32_t> buses;
    for (const auto& [element, bus] : m->second.buses) buses.push_back(bus);
    for (uint32_t bus : buses) {
        auto b = st.units.find(bus);
        if (b == st.units.end() || !b->second.enabled) continue;
        if (b->second.renderCallback) {
            if (!b->second.voice) b->second.voice = MX(x.proc).createStream(auVoiceParams(b->second), true);
            if (!b->second.running) { b->second.running = true; MX(x.proc).setPaused(b->second.voice, false); }
            auPump(x.proc, x.cpu, bus);
            continue;
        }
        auto f = b->second.feeder ? st.units.find(b->second.feeder) : st.units.end();
        if (f == st.units.end()) continue;
        if (f->second.isMixer()) { auPumpMixerInputs(x, st, f->first, depth + 1); continue; }
        if (!f->second.renderCallback) continue;
        const Audio::VoiceParams params = auVoiceParams(b->second);   // the input's gain and pan
        if (!f->second.voice) f->second.voice = MX(x.proc).createStream(params, true);
        else MX(x.proc).setParams(f->second.voice, params);
        if (!f->second.running) { f->second.running = true; MX(x.proc).setPaused(f->second.voice, false); }
        auPump(x.proc, x.cpu, f->first);
    }
}
// The units of an output unit's chain that asked for render notifications: the output unit
// itself, the mixer feeding it and the mixers feeding that.
void auChainUnits(AudioToolboxState& st, uint32_t uid, int depth, std::vector<uint32_t>& out) {
    auto it = st.units.find(uid);
    if (it == st.units.end() || depth > 4) return;
    if (!it->second.notifies.empty()) out.push_back(uid);
    if (it->second.source) auChainUnits(st, it->second.source, depth + 1, out);
    std::vector<uint32_t> feeders;
    for (const auto& [element, bus] : it->second.buses) {
        auto b = st.units.find(bus);
        if (b != st.units.end() && b->second.feeder) feeders.push_back(b->second.feeder);
    }
    for (uint32_t f : feeders) {
        auto fu = st.units.find(f);
        if (fu == st.units.end()) continue;
        if (fu->second.isMixer()) auChainUnits(st, f, depth + 1, out);
        else if (!fu->second.notifies.empty()) out.push_back(f);
    }
}
// Calls a unit's render notifications: proc(userData, &flags, &timeStamp, bus, frames, buffers),
// with kAudioUnitRenderAction_PreRender (4) or _PostRender (8) in the flags.
void auNotify(Ctx& x, AudioToolboxState& st, uint32_t uid, uint32_t action) {
    auto it = st.units.find(uid);
    if (it == st.units.end() || it->second.notifies.empty()) return;
    AudioUnitInstance& u = it->second;
    const uint32_t frames = auRenderFrames(u.sampleRate);
    // After a render of the unit's own callback, the post-render notice sees what was rendered
    // and that render's time stamp: the buffers are left as the render filled them.
    const bool rendered = action == 8 && u.renderCallback && u.bufferList;
    if (!rendered && !auPrepareBuffers(x, u, frames)) return;
    const uint32_t flags = u.actionFlags, ts = u.timeStamp, abl = u.bufferList;
    if (action == 8 && !u.renderCallback) u.sampleTime += frames;   // a pumped unit's render already advanced it
    const std::vector<AudioUnitInstance::Notify> list = u.notifies;   // a notification may remove itself
    for (const auto& n : list) {
        if (!st.units.count(uid) || x.proc.stopping()) return;
        x.mem.write<uint32_t>(flags, action);
        x.proc.callGuest(x.cpu, n.proc, {n.userData, flags, ts, 0, frames, abl});
    }
}
void au_thread(Ctx& x, uint32_t uid) {
    if (GuestThread* t = x.proc.currentThreadIfGuest()) t->role.store("audio render thread: runs the app's AudioUnit callback");
    // RemoteIO has real-time deadlines independent of the app's main run loop.
    // A guest thread gives its callback a real CPU context without letting a
    // slow Unity/CADisplayLink frame starve music and sound effects.
    auto next = GuestClock::now();
    while (!x.proc.stopping()) {
        std::chrono::microseconds period(10000);   // one render's worth of the output unit's time
        {
            auto& st = ATS(x);
            std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
            auto it = st.units.find(uid);
            if (it == st.units.end()) return;
            std::vector<uint32_t> notified;
            if (it->second.sampleRate > 0)
                period = std::chrono::microseconds(int64_t(1e6 * auRenderFrames(it->second.sampleRate) / it->second.sampleRate));
            if (it->second.running) auChainUnits(st, uid, 0, notified);
            for (uint32_t n : notified) auNotify(x, st, n, 4);
            it = st.units.find(uid);
            if (it == st.units.end()) return;   // a notification disposed the output unit
            if (!it->second.running) notified.clear();   // ...or stopped it: no render, no post-render notice
            if (it->second.running && it->second.renderCallback) auPump(x.proc, x.cpu, uid);
            else if (it->second.running) {
                // Fed by a mixer: each enabled input is pulled from its own callback and played as
                // its own voice, so the host mixer does the resampling, gain and panning.
                auPumpMixerInputs(x, st, it->second.source, 0);
                if (st.units.find(uid) == st.units.end()) return;   // a callback disposed the output unit
            }
            for (uint32_t n : notified) auNotify(x, st, n, 8);
            if (st.units.find(uid) == st.units.end()) return;
        }
        next += period;
        if (const auto now = GuestClock::now(); next + std::chrono::milliseconds(50) < now) next = now;
        // In short slices: with a new speed the sound that is ready is over sooner or later.
        GuestClock::sleepUntil(next, [&] { return x.proc.stopping(); });
    }
}
int32_t au_start(Ctx& x, uint32_t uid) {
    audioTrace("AudioOutputUnitStart", uid);
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.units.find(uid);
    if (it == st.units.end()) return -50;
    AudioUnitInstance& u = it->second;
    u.running = true;
    if (!u.voice) u.voice = MX(x.proc).createStream({}, true);
    MX(x.proc).setPaused(u.voice, false);
    // The render callback runs on this thread. iOS runs it on CoreAudio's I/O thread, whose
    // stack is 512 KB; Smash Hit mixes into two 128 KB stack buffers there and overflowed 256 KB.
    if (!u.pumpThread)
        u.pumpThread = x.proc.startThread(*x.proc.lookupSymbol("__hvm_audio_unit_pump"), uid, kAudioRenderStack, true);
    return 0;
}
int32_t au_setProp(Ctx& x, uint32_t uid, uint32_t propId, uint32_t scope, uint32_t element, GuestPtr data, uint32_t size) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.units.find(uid);
    audioTrace("AudioUnitSetProperty", uid, (uint64_t(propId) << 32) | (uint64_t(scope & 0xFF) << 16) | (element & 0xFFFF));
    if (it == ATS(x).units.end() || !data) return -50;
    if (propId == 1 /* kAudioUnitProperty_MakeConnection: {source unit, source output, this input} */) {
        if (size < 12) return -50;
        const uint32_t src = x.mem.read<uint32_t>(data);
        if (it->second.isMixer()) {
            // One mixer input fed by a unit: a converter with its own callback (Plants vs. Zombies
            // plays every sound effect this way) or another mixer.
            if (element >= 64) return -10877;   // kAudioUnitErr_InvalidElement
            auBus(st, it->second, element).feeder = st.units.count(src) && src != uid ? src : 0;
            return 0;
        }
        it->second.source = st.units.count(src) ? src : 0;
        return 0;
    }
    // A mixer keeps a callback and a stream format per input; its output format is the host mixer's.
    if (it->second.isMixer() && (propId == 23 || propId == 8)) {
        if (scope != 1 /* kAudioUnitScope_Input */) return 0;
        if (element >= 64) return -10877;   // kAudioUnitErr_InvalidElement
    }
    AudioUnitInstance& u = it->second.isMixer() && (propId == 23 || propId == 8) ? auBus(st, it->second, element) : it->second;
    if (propId == 23 /* kAudioUnitProperty_SetRenderCallback */) {
        if (size < 8) return -50;
        u.renderCallback = x.mem.read<uint32_t>(data);
        u.renderUserData = x.mem.read<uint32_t>(data + 4);
    } else if (propId == 8 /* kAudioUnitProperty_StreamFormat */) {
        if (size < 40) return -50;
        const Asbd a = readAsbd(x, data);
        const uint32_t bps = a.bits / 8;
        // A converter's callback gives audio in its input format; its output format is the
        // host mixer's business.
        const bool converter = !u.isMixer() && u.desc[0] == 0x61756663;   // 'aufc'
        if (converter && scope != 1 && u.inputFormatSet) return 0;
        if (a.formatID != 0x6C70636D || a.framesPerPacket != 1 || !(a.flags & 8) ||
            a.sampleRate < 1000 || a.sampleRate > 192000 || a.channels < 1 || a.channels > 8 ||
            !(a.bits == 8 || a.bits == 16 || a.bits == 24 || a.bits == 32 || ((a.flags & 1) && a.bits == 64)) ||
            !a.bytesPerFrame || a.bytesPerFrame < ((a.flags & 32) ? bps : bps * a.channels)) return 0x666D743F; // 'fmt?'
        u.sampleRate = a.sampleRate;
        u.formatFlags = a.flags;
        u.bytesPerFrame = a.bytesPerFrame;
        u.channels = a.channels;
        u.bits = a.bits;
        if (converter && scope == 1) u.inputFormatSet = true;
        auReleaseBuffers(x, u);
    }
    return 0;
}
int32_t au_getProp(Ctx& x, uint32_t unit, uint32_t prop, uint32_t scope, uint32_t element, GuestPtr outData, GuestPtr ioDataSize) {
    audioTrace("AudioUnitGetProperty", unit, (uint64_t(prop) << 32) | (uint64_t(scope & 0xFF) << 16) | (element & 0xFFFF));
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.units.find(unit);
    if (it == ATS(x).units.end()) return -50;
    if (!outData || !ioDataSize) return -50;
    const uint32_t size = x.mem.read<uint32_t>(ioDataSize);
    if (prop == 8 /* kAudioUnitProperty_StreamFormat */) {
        if (size >= 40) {
            // A mixer input reads back the format set on it.
            const bool input = it->second.isMixer() && scope == 1 && element < 64;
            const AudioUnitInstance& u = input ? auBus(st, it->second, element) : it->second;
            x.mem.write<double>(outData, u.sampleRate);
            x.mem.write<uint32_t>(outData + 8, 0x6c70636d /* 'lpcm' */);
            x.mem.write<uint32_t>(outData + 12, u.formatFlags);
            x.mem.write<uint32_t>(outData + 16, u.bytesPerFrame);
            x.mem.write<uint32_t>(outData + 20, 1);
            x.mem.write<uint32_t>(outData + 24, u.bytesPerFrame);
            x.mem.write<uint32_t>(outData + 28, u.channels);
            x.mem.write<uint32_t>(outData + 32, u.bits);
            x.mem.write<uint32_t>(outData + 36, 0);
            x.mem.write<uint32_t>(ioDataSize, 40);
        }
    } else if (prop == 14 /* kAudioUnitProperty_MaximumFramesPerSlice */) {
        if (size >= 4) {
            x.mem.write<uint32_t>(outData, 4096);
            x.mem.write<uint32_t>(ioDataSize, 4);
        }
    } else {
        defaulted(x, "AudioUnitGetProperty(" + std::to_string(prop) + ", scope " + std::to_string(scope) + ") succeeded without writing");
    }
    return 0;
}
// Mixer input settings. The 3D mixer ('3dem') takes gain in decibels, an azimuth in degrees and
// a playback rate; the multichannel mixer ('mcmx') a 0..1 volume and a pan. Distance, elevation
// and reverb are not applied.
int32_t au_setParam(Ctx& x, uint32_t uid, uint32_t param, uint32_t scope, uint32_t element, float value, uint32_t) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.units.find(uid);
    audioTrace("AudioUnitSetParameter", uid, (uint64_t(param) << 32) | (uint64_t(scope & 0xFF) << 16) | (element & 0xFFFF));
    if (it == st.units.end()) return -50;
    if (!it->second.isMixer() || scope != 1 /* kAudioUnitScope_Input */ || element >= 64 || !std::isfinite(value)) return 0;
    const bool threeD = it->second.desc[1] != 0x6D636D78;   // not 'mcmx'
    AudioUnitInstance& b = auBus(st, it->second, element);
    if (threeD) {
        switch (param) {
            case 0: b.pan = std::clamp(float(std::sin(double(value) * 3.14159265358979 / 180.0)), -1.0f, 1.0f); break;
            case 3: b.gain = value <= -120.0f ? 0.0f : float(std::pow(10.0, double(std::min(value, 20.0f)) / 20.0)); break;
            case 4: b.rate = std::clamp(value, 0.25f, 4.0f); break;
            case 5: b.enabled = value != 0.0f; break;
            default: return 0;
        }
    } else {
        switch (param) {
            case 0: b.gain = std::clamp(value, 0.0f, 1.0f); break;
            case 1: b.enabled = value != 0.0f; break;
            case 2: b.pan = std::clamp(value, -1.0f, 1.0f); break;
            default: return 0;
        }
    }
    if (b.voice) MX(x.proc).setParams(b.voice, auVoiceParams(b));
    return 0;
}
int32_t au_getParam(Ctx& x, uint32_t, uint32_t param, uint32_t scope, uint32_t, GuestPtr out) {
    if (out) x.mem.write<float>(out, 1.0f);
    defaulted(x, "AudioUnitGetParameter(" + std::to_string(param) + ", scope " + std::to_string(scope) + ") answered 1.0");
    return 0;
}
int32_t au_render(Ctx& x, uint32_t, GuestPtr, GuestPtr, uint32_t, uint32_t nFrames, GuestPtr ioData) {
    if (ioData) {
        const uint32_t nbuf = x.mem.read<uint32_t>(ioData);
        for (uint32_t b = 0; b < nbuf; ++b) {
            const uint32_t sz = x.mem.read<uint32_t>(ioData + 4 + b * 12 + 4);
            const uint32_t ptr = x.mem.read<uint32_t>(ioData + 4 + b * 12 + 8);
            if (ptr && sz) std::memset(x.mem.host(ptr), 0, std::min<uint32_t>(sz, nFrames * 8));
        }
    }
    return 0;
}
int32_t au_addRenderNotify(Ctx& x, uint32_t uid, uint32_t proc, uint32_t userData) {
    audioTrace("AudioUnitAddRenderNotify", uid, proc);
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.units.find(uid);
    if (it == st.units.end() || !proc) return -50;
    if (it->second.notifies.size() >= 16) return -10868;   // kAudioUnitErr_TooManyFramesToProcess stands in for "no room"
    it->second.notifies.push_back({proc, userData});
    return 0;
}
int32_t au_removeRenderNotify(Ctx& x, uint32_t uid, uint32_t proc, uint32_t userData) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.units.find(uid);
    if (it == st.units.end()) return -50;
    auto& v = it->second.notifies;
    v.erase(std::remove_if(v.begin(), v.end(), [&](const auto& n) { return n.proc == proc && n.userData == userData; }), v.end());
    return 0;
}
int32_t aug_new(Ctx& x, GuestPtr outGraph) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    const uint32_t gid = st.nextGraphId++;
    st.graphs[gid].id = gid;
    if (outGraph) x.mem.write<uint32_t>(outGraph, gid);
    return 0;
}
int32_t aug_ok1(Ctx&, uint32_t) { return 0; }
int32_t aug_ok2(Ctx&, uint32_t, uint32_t) { return 0; }
int32_t aug_ok3(Ctx&, uint32_t, uint32_t, uint32_t) { return 0; }
int32_t aug_addNode(Ctx& x, uint32_t graph, GuestPtr desc, GuestPtr outNode) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    const uint32_t uid = st.nextUnitId++;
    st.units[uid].id = uid;
    if (desc) {
        for (int i = 0; i < 5; ++i) st.units[uid].desc[i] = x.mem.read<uint32_t>(desc + i * 4);
    }
    if (st.graphs.count(graph)) st.graphs[graph].nodes.push_back(uid);
    if (outNode) x.mem.write<int32_t>(outNode, int32_t(uid));
    return 0;
}
int32_t aug_nodeInfo(Ctx& x, uint32_t, int32_t node, GuestPtr outDesc, GuestPtr outUnit) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    const uint32_t uid = node > 0 ? uint32_t(node) : st.nextUnitId++;
    st.units[uid].id = uid;
    if (outDesc) {
        for (int i = 0; i < 5; ++i) x.mem.write<uint32_t>(outDesc + i * 4, st.units[uid].desc[i]);
    }
    if (outUnit) x.mem.write<uint32_t>(outUnit, uid);
    return 0;
}
int32_t aug_isRunning(Ctx& x, uint32_t graph, GuestPtr outRunning) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.graphs.find(graph);
    if (outRunning) x.mem.write<uint8_t>(outRunning, it != st.graphs.end() && it->second.running ? 1 : 0);
    return 0;
}
int32_t aug_isOpen(Ctx& x, uint32_t, GuestPtr out) { if (out) x.mem.write<uint8_t>(out, 1); return 0; }
// AUGraphSetNodeInputCallback(graph, node, input, AURenderCallbackStruct*): the callback that
// feeds one input of a node (a mixer input, or the output unit itself).
int32_t aug_setInputCallback(Ctx& x, uint32_t, uint32_t node, uint32_t input, GuestPtr cb) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.units.find(node);
    if (it == st.units.end() || !cb) return -50;
    if (it->second.isMixer() && input >= 64) return -10877;
    AudioUnitInstance& u = it->second.isMixer() ? auBus(st, it->second, input) : it->second;
    u.renderCallback = x.mem.read<uint32_t>(cb);
    u.renderUserData = x.mem.read<uint32_t>(cb + 4);
    return 0;
}
int32_t aug_connect(Ctx& x, uint32_t, uint32_t srcNode, uint32_t, uint32_t dstNode, uint32_t) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto dst = st.units.find(dstNode);
    if (dst == st.units.end() || !st.units.count(srcNode)) return -10860;   // kAUGraphErr_NodeNotFound
    if (!dst->second.isMixer()) dst->second.source = srcNode;
    return 0;
}
int32_t aug_disconnect(Ctx& x, uint32_t, uint32_t dstNode, uint32_t) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto dst = st.units.find(dstNode);
    if (dst != st.units.end()) dst->second.source = 0;
    return 0;
}
// The units a running graph plays through: its nodes that are not mixers.
std::vector<uint32_t> augOutputs(AudioToolboxState& st, uint32_t graph) {
    std::vector<uint32_t> out;
    auto it = st.graphs.find(graph);
    if (it == st.graphs.end()) return out;
    std::set<uint32_t> fed;   // units feeding a mixer input: that mixer renders them
    for (const auto& [uid, unit] : st.units) if (unit.feeder) fed.insert(unit.feeder);
    for (uint32_t n : it->second.nodes) {
        auto u = st.units.find(n);
        if (u != st.units.end() && !u->second.isMixer() && !fed.count(n) && (u->second.renderCallback || u->second.source)) out.push_back(n);
    }
    return out;
}
int32_t aug_start(Ctx& x, uint32_t graph) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.graphs.find(graph);
    if (it == st.graphs.end()) return -50;
    it->second.running = true;
    for (uint32_t n : augOutputs(st, graph)) au_start(x, n);
    return 0;
}
int32_t aug_stop(Ctx& x, uint32_t graph) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.graphs.find(graph);
    if (it == st.graphs.end()) return -50;
    it->second.running = false;
    for (uint32_t n : augOutputs(st, graph)) au_stop(x, n);
    return 0;
}
int32_t au_converterSetProperty(Ctx&, uint32_t, uint32_t, uint32_t, GuestPtr) { return 0; }
// AudioConverterGetProperty, for the converter an ExtAudioFile hands out ('acnv'): its input
// ('acid', the file's format) and output ('acod', the client format) descriptions. Anything else
// is kAudioConverterErr_PropertyNotSupported, as a real converter answers for what it lacks.
int32_t au_converterGetProperty(Ctx& x, uint32_t conv, uint32_t prop, GuestPtr ioSize, GuestPtr out) {
    auto it = EAS(x).files.find(conv);
    if (it == EAS(x).files.end()) return -50;
    if ((prop == 0x61636964 || prop == 0x61636F64) && out) {   // 'acid' / 'acod'
        writeAsbd(x, out, prop == 0x61636964 ? it->second.file : it->second.client);
        if (ioSize) x.mem.write<uint32_t>(ioSize, 40);
        return 0;
    }
    return 0x70726F70;   // 'prop'
}
int32_t aug_dispose(Ctx& x, uint32_t graph) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.graphs.find(graph);
    if (it == st.graphs.end()) return -50;
    const std::vector<uint32_t> nodes = it->second.nodes;
    st.graphs.erase(it);
    for (uint32_t n : nodes) ac_dispose(x, n);
    return 0;
}
int32_t aug_update(Ctx& x, uint32_t, GuestPtr outUpdated) { if (outUpdated) x.mem.write<uint8_t>(outUpdated, 1); return 0; }

int32_t aug_getIndNode(Ctx& x, uint32_t graph, uint32_t index, GuestPtr outNode) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.graphs.find(graph);
    if (it == st.graphs.end() || index >= it->second.nodes.size()) return -50;
    if (outNode) x.mem.write<int32_t>(outNode, int32_t(it->second.nodes[index]));
    return 0;
}
int32_t aug_getNodeCount(Ctx& x, uint32_t graph, GuestPtr outCount) {
    auto& st = ATS(x);
    std::lock_guard<std::recursive_mutex> lk(st.unitsMu);
    auto it = st.graphs.find(graph);
    if (outCount) x.mem.write<uint32_t>(outCount, it == st.graphs.end() ? 0 : uint32_t(it->second.nodes.size()));
    return 0;
}

// ============================================================= AudioFormat ===
// No encoder/decoder catalogue: every property reports kAudioFormatUnsupportedPropertyError,
// which apps treat as "not available" (Talking Bacteria checks for an AAC encoder).
constexpr int32_t kAudioFormatUnsupportedProperty = 0x70726F70;   // 'prop'
int32_t afmt_getPropertyInfo(Ctx& x, uint32_t, uint32_t, GuestPtr, GuestPtr outSize) {
    if (outSize) x.mem.write<uint32_t>(outSize, 0);
    return kAudioFormatUnsupportedProperty;
}
int32_t afmt_getProperty(Ctx& x, uint32_t, uint32_t, GuestPtr, GuestPtr ioSize, GuestPtr) {
    if (ioSize) x.mem.write<uint32_t>(ioSize, 0);
    return kAudioFormatUnsupportedProperty;
}

// =========================================================== AVAudioSession ===

// The session keeps what the app set (category, options, mode), as AVAudioSession does.
struct SessionData : ObjC::HostObject {
    std::recursive_mutex mu;
    id category = 0, mode = 0, route = 0;
    uint32_t categoryOptions = 0, options = 0;
};
SessionData* ses(Ctx& x, id self) { return rt(x).hostIf<SessionData>(self); }
id avs_shared(Ctx& x, id self, SEL) {
    static const char sharedKey = 0; uint32_t& shared = x.proc.processSlot(&sharedKey);
    if (!shared) {
        shared = rt(x).createInstance(self);
        rt(x).setHost(shared, std::make_unique<SessionData>());
        rt(x).makeImmortal(shared);
    }
    return shared;
}
void avs_keep(Ctx& x, id& slot, id value) {
    const id old = slot;
    slot = value ? id(rt(x).send(x.cpu, value, "copy")) : 0;
    if (old) rt(x).release(x.cpu, old);
}
void avs_recomputeOptions(Ctx& x, SessionData& d) {
    d.options = d.categoryOptions;
    const auto category = d.category ? Foundation::utf8(x, d.category) : "";
    const auto mode = d.mode ? Foundation::utf8(x, d.mode) : "";
    const bool playAndRecord = category == "AVAudioSessionCategoryPlayAndRecord";
    // Apple adds MixWithOthers implicitly for Ambient and whenever DuckOthers is set.
    if (category == "AVAudioSessionCategoryAmbient" || (d.categoryOptions & 2u)) d.options |= 1u;
    if (mode == "AVAudioSessionModeVoiceChat" && playAndRecord)
        d.options |= 4u;  // allow Bluetooth HFP
    else if (mode == "AVAudioSessionModeVideoChat" &&
             (playAndRecord || category == "AVAudioSessionCategoryRecord"))
        d.options |= 4u | 8u;  // also default to speaker
}
// The session stores the category but the mixer does not change with it. Record silences playback on iOS; say so
// rather than pretend the category took effect.
void avs_noteUnapplied(Ctx& x, id category) {
    const std::string name = category ? Foundation::utf8(x, category) : "";
    if (name == "AVAudioSessionCategoryRecord" || name == "AVAudioSessionCategoryAudioProcessing")
        x.proc.reportMissing("AVAudioSession category " + name + " (stored; playback is not silenced)");
}
bool avs_setCategory(Ctx& x, id self, SEL, id category, GuestPtr) {
    if (SessionData* d = ses(x, self)) { std::lock_guard<std::recursive_mutex> lk(d->mu); avs_keep(x, d->category, category); d->categoryOptions = 0; avs_recomputeOptions(x, *d); }
    avs_noteUnapplied(x, category);
    return true;
}
bool avs_setCategoryOptions(Ctx& x, id self, SEL, id category, uint32_t options, GuestPtr) {
    if (SessionData* d = ses(x, self)) { std::lock_guard<std::recursive_mutex> lk(d->mu); avs_keep(x, d->category, category); d->categoryOptions = options; avs_recomputeOptions(x, *d); }
    avs_noteUnapplied(x, category);
    return true;
}
void avs_applyMode(Ctx& x, SessionData& d, id mode) {
    avs_keep(x, d.mode, mode);
    avs_recomputeOptions(x, d);
}
bool avs_setCategoryModeOptions(Ctx& x, id self, SEL, id category, id mode, uint32_t options, GuestPtr) {
    if (SessionData* d = ses(x, self)) { std::lock_guard<std::recursive_mutex> lk(d->mu); avs_keep(x, d->category, category); d->categoryOptions = options; avs_applyMode(x, *d, mode); }
    avs_noteUnapplied(x, category);
    return true;
}
bool avs_setMode(Ctx& x, id self, SEL, id mode, GuestPtr) {
    if (SessionData* d = ses(x, self)) { std::lock_guard<std::recursive_mutex> lk(d->mu); avs_applyMode(x, *d, mode); }
    return true;
}
uint32_t avs_options(Ctx& x, id self, SEL) {
    SessionData* d = ses(x, self);
    if (!d) return 0;
    std::lock_guard<std::recursive_mutex> lk(d->mu);
    return d->options;
}
// Route: the host's real output is not visible to the guest, so one built-in speaker output is reported.
struct PortData : ObjC::HostObject { id type = 0, name = 0, uid = 0; };
struct RouteData : ObjC::HostObject { id inputs = 0, outputs = 0; };
id port_type(Ctx& x, id self, SEL) { PortData* d = rt(x).hostIf<PortData>(self); return d ? d->type : 0; }
id port_name(Ctx& x, id self, SEL) { PortData* d = rt(x).hostIf<PortData>(self); return d ? d->name : 0; }
id port_uid(Ctx& x, id self, SEL) { PortData* d = rt(x).hostIf<PortData>(self); return d ? d->uid : 0; }
id port_channels(Ctx&, id, SEL) { return 0; }
id route_inputs(Ctx& x, id self, SEL) { RouteData* d = rt(x).hostIf<RouteData>(self); return d ? d->inputs : 0; }
id route_outputs(Ctx& x, id self, SEL) { RouteData* d = rt(x).hostIf<RouteData>(self); return d ? d->outputs : 0; }
id avs_currentRoute(Ctx& x, id self) {
    SessionData* d = ses(x, self);
    if (!d) return 0;
    std::lock_guard<std::recursive_mutex> lk(d->mu);   // the first read builds and caches the route: two threads must not each build one
    if (!d->route) {
        const id port = rt(x).createInstance(rt(x).getClass("AVAudioSessionPortDescription"));
        auto pd = std::make_unique<PortData>();
        pd->type = Foundation::constString(x.proc, "Speaker");
        pd->name = Foundation::constString(x.proc, "Speaker");
        pd->uid = Foundation::constString(x.proc, "Speaker");
        rt(x).setHost(port, std::move(pd));
        rt(x).makeImmortal(port);
        const id route = rt(x).createInstance(rt(x).getClass("AVAudioSessionRouteDescription"));
        auto rd = std::make_unique<RouteData>();
        rd->inputs = rt(x).retain(x.cpu, Foundation::makeArray(x, {}));
        rd->outputs = rt(x).retain(x.cpu, Foundation::makeArray(x, {port}));
        rt(x).setHost(route, std::move(rd));
        rt(x).makeImmortal(route);
        d->route = route;
    }
    return d->route;
}
bool avs_yesErr(Ctx&, id, SEL, id, GuestPtr err) { if (err) (void)err; return true; }
bool avs_yesBoolErr(Ctx&, id, SEL, bool, GuestPtr) { return true; }
bool avs_yesErr2(Ctx&, id, SEL, id, uint32_t, GuestPtr) { return true; }
bool avs_otherMusic(Ctx& x, id, SEL) { return MX(x.proc).otherMusic(); }
id avs_category(Ctx& x, id self, SEL) {
    if (SessionData* d = ses(x, self)) {
        std::lock_guard<std::recursive_mutex> lk(d->mu);
        if (d->category) return rt(x).autorelease(x.cpu, rt(x).retain(x.cpu, d->category));
    }
    return makeString(x, "AVAudioSessionCategorySoloAmbient");
}
void avs_setDelegate(Ctx&, id, SEL, id) {}
double avs_rate(Ctx&, id, SEL) { return 44100; }
float avs_volume(Ctx&, id, SEL) { return 1; }
bool avs_yesDoubleErr(Ctx&, id, SEL, double, GuestPtr) { return true; }
id avs_mode(Ctx& x, id self, SEL) {
    if (SessionData* d = ses(x, self)) {
        std::lock_guard<std::recursive_mutex> lk(d->mu);
        if (d->mode) return rt(x).autorelease(x.cpu, rt(x).retain(x.cpu, d->mode));
    }
    return makeString(x, "AVAudioSessionModeDefault");
}
uint32_t avs_zero(Ctx&, id, SEL) { return 0; }
uint32_t avs_two(Ctx&, id, SEL) { return 2; }
uint32_t avs_one(Ctx&, id, SEL) { return 1; }
bool avs_yes(Ctx&, id, SEL) { return true; }
double avs_ioDuration(Ctx&, id, SEL) { return ioBufferSeconds(); }   // one render callback's frames
id avs_emptyArray(Ctx& x, id, SEL) { return Foundation::makeArray(x, {}); }

// ============================================================ AVAudioPlayer ===

struct PlayerData : ObjC::HostObject {
    id url = 0, data = 0, delegate = 0;
    bool playing = false, metering = false;
    float volume = 1.0f, pan = 0.0f, rate = 1.0f;
    int32_t loops = 0, loopsRemaining = 0;
    double time = 0.0, duration = 0.0;
    uint32_t channels = 2;
    std::shared_ptr<Audio::AudioSource> source;
    int sampleRate = 44100;
    Audio::Pcm pcm;
    uint32_t voice = 0;      // mixer voice while playing or paused
    bool paused = false;
    std::shared_ptr<Foundation::RunLoop::Timer> timer;
};
Audio::VoiceParams playerParams(const PlayerData& d) { return {d.volume, d.pan, d.rate, d.loops < 0}; }
PlayerData& PD(Ctx& x, id p) { return rt(x).host<PlayerData>(p); }

void loadPlayerDecoded(Ctx& x, PlayerData& d, const uint8_t* bytes, size_t len) {
    d.source.reset();
    auto decoded = decodeAudioBytes(x, bytes, len);
    if (decoded.stereoPcm.empty() && len) x.proc.reportMissing("AVAudioPlayer: audio format not supported (plays silence)");
    // The player only reads its samples through pcm: move them, a copy doubles a song's memory.
    if (!decoded.stereoPcm.empty())
        d.pcm = std::make_shared<const std::vector<int16_t>>(std::move(decoded.stereoPcm));
    else
        d.pcm = nullptr;
    d.sampleRate = decoded.sampleRate;
    d.duration = decoded.duration;
    d.channels = uint32_t(std::max(1, decoded.channels));
}

void loadPlayerSource(PlayerData& d, std::shared_ptr<Audio::AudioSource> source) {
    d.duration = double(source->frames()) / source->sampleRate();
    d.channels = uint32_t(source->channels());
    d.source = std::move(source);
    d.pcm.reset();
}

uint32_t playPlayer(Audio::Mixer& mixer, const PlayerData& player, double time) {
    return player.source ? mixer.playSource(player.source, playerParams(player), time)
                         : mixer.play(player.pcm, player.sampleRate, playerParams(player), time);
}

id ap_initURL(Ctx& x, id self, SEL, id url, GuestPtr errOut) {
    if (errOut) x.mem.write<uint32_t>(errOut, 0);
    PlayerData& d = PD(x, self);
    d.url = url ? rt(x).retain(x.cpu, url) : 0;
    if (url) {
        const std::string path = Foundation::urlFilePath(x, url);
        if (auto source = Audio::openStream(path)) {
            loadPlayerSource(d, std::move(source));
            return self;
        }
        std::ifstream in(path, std::ios::binary);
        if (in) {
            std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
            loadPlayerDecoded(x, d, bytes.data(), bytes.size());
        }
    }
    return self;
}
id ap_initData(Ctx& x, id self, SEL, id data, GuestPtr errOut) {
    if (errOut) x.mem.write<uint32_t>(errOut, 0);
    PlayerData& d = PD(x, self);
    d.data = data ? rt(x).retain(x.cpu, data) : 0;
    if (data) {
        auto bytes = Foundation::dataBytes(x, data);
        if (auto source = Audio::openStream(bytes)) loadPlayerSource(d, std::move(source));
        else loadPlayerDecoded(x, d, bytes.data(), bytes.size());
    }
    return self;
}
bool ap_play(Ctx& x, id self, SEL) {
    PlayerData& d = PD(x, self);
    audioTrace("AVAudioPlayerPlay", self, d.pcm ? d.pcm->size() : 0);
    if (!d.source && !d.pcm) return false;
    Audio::Mixer& mx = MX(x.proc);
    if (d.voice && d.paused) {
        mx.setPaused(d.voice, false);
    } else {
        if (d.voice) mx.release(d.voice);
        d.loopsRemaining = d.loops;
        d.voice = playPlayer(mx, d, d.time);
    }
    d.playing = true;
    d.paused = false;
    if (d.timer) d.timer->valid = false;
    Process* p = &x.proc;
    // Finite loop counts and the delegate callback are driven from here.
    d.timer = Foundation::mainRunLoop(x.proc).addTimer(0.05, 0.05, true, [p, self](CPU::Cpu& c) {
        Ctx cx{*p, c, p->mem()};
        PlayerData* pd = rt(cx).hostIf<PlayerData>(self);
        if (!pd || !pd->playing || pd->paused) return;
        Audio::Mixer& m = MX(*p);
        if (m.playing(pd->voice)) { pd->time = m.positionSeconds(pd->voice); return; }
        m.release(pd->voice);
        pd->voice = 0;
        pd->time = 0;
        if (pd->loopsRemaining > 0) {
            --pd->loopsRemaining;
            pd->voice = playPlayer(m, *pd, 0);
            return;
        }
        pd->playing = false;
        if (pd->timer) pd->timer->valid = false;
        if (pd->delegate && rt(cx).respondsTo(pd->delegate, rt(cx).sel("audioPlayerDidFinishPlaying:successfully:")))
            rt(cx).send(c, pd->delegate, "audioPlayerDidFinishPlaying:successfully:", {self, 1});
    });
    return true;
}
bool ap_playAt(Ctx& x, id self, SEL s, double) { return ap_play(x, self, s); }
void ap_pause(Ctx& x, id self, SEL) {
    PlayerData& d = PD(x, self);
    if (!d.playing) return;
    if (d.voice) { MX(x.proc).setPaused(d.voice, true); d.time = MX(x.proc).positionSeconds(d.voice); }
    d.playing = false;
    d.paused = true;
}
void ap_stop(Ctx& x, id self, SEL) {
    PlayerData& d = PD(x, self);
    if (d.voice) { d.time = MX(x.proc).positionSeconds(d.voice); MX(x.proc).release(d.voice); d.voice = 0; }
    d.playing = false;
    d.paused = false;
    if (d.timer) d.timer->valid = false;
}
bool ap_prepare(Ctx& x, id self, SEL) {
    const auto& d = PD(x, self);
    // A format this host cannot decode still prepares (it plays silence): games written for a
    // device that could decode it stop loading when told no (Age of Defenders on the bench).
    return d.source || (d.pcm && !d.pcm->empty());
}
bool ap_isPlaying(Ctx& x, id self, SEL) { return PD(x, self).playing; }
float ap_volume(Ctx& x, id self, SEL) { return PD(x, self).volume; }
void ap_setVolume(Ctx& x, id self, SEL, float v) { PlayerData& d = PD(x, self); d.volume = std::clamp(v, 0.0f, 1.0f); if (d.voice) MX(x.proc).setParams(d.voice, playerParams(d)); }
float ap_pan(Ctx& x, id self, SEL) { return PD(x, self).pan; }
void ap_setPan(Ctx& x, id self, SEL, float v) { PlayerData& d = PD(x, self); d.pan = std::clamp(v, -1.0f, 1.0f); if (d.voice) MX(x.proc).setParams(d.voice, playerParams(d)); }
float ap_rate(Ctx& x, id self, SEL) { return PD(x, self).rate; }
void ap_setRate(Ctx& x, id self, SEL, float v) { PlayerData& d = PD(x, self); d.rate = std::clamp(v, 0.25f, 4.0f); if (d.voice) MX(x.proc).setParams(d.voice, playerParams(d)); }
int32_t ap_loops(Ctx& x, id self, SEL) { return PD(x, self).loops; }
void ap_setLoops(Ctx& x, id self, SEL, int32_t n) { PlayerData& d = PD(x, self); d.loops = n; d.loopsRemaining = n; if (d.voice) MX(x.proc).setParams(d.voice, playerParams(d)); }
double ap_time(Ctx& x, id self, SEL) { const PlayerData& d = PD(x, self); return d.voice ? MX(x.proc).positionSeconds(d.voice) : d.time; }
void ap_setTime(Ctx& x, id self, SEL, double t) { PlayerData& d = PD(x, self); d.time = std::max(0.0, t); if (d.voice) MX(x.proc).seekSeconds(d.voice, d.time); }
double ap_duration(Ctx& x, id self, SEL) { return PD(x, self).duration; }
id ap_delegate(Ctx& x, id self, SEL) { return PD(x, self).delegate; }
void ap_setDelegate(Ctx& x, id self, SEL, id d) { PD(x, self).delegate = d; }
id ap_url(Ctx& x, id self, SEL) { return PD(x, self).url; }
id ap_data(Ctx& x, id self, SEL) { return PD(x, self).data; }
void ap_setMetering(Ctx& x, id self, SEL, bool b) { PD(x, self).metering = b; }
bool ap_isMetering(Ctx& x, id self, SEL) { return PD(x, self).metering; }
void ap_ignoreBool(Ctx&, id, SEL, bool) {}
void ap_updateMeters(Ctx&, id, SEL) {}
float ap_power(Ctx& x, id self, SEL, uint32_t) { return PD(x, self).playing ? -6.0f : -160.0f; }
uint32_t ap_channels(Ctx& x, id self, SEL) { return PD(x, self).channels; }
void ap_dealloc(Ctx& x, id self, SEL) {
    if (PlayerData* d = rt(x).hostIf<PlayerData>(self)) {
        if (d->timer) d->timer->valid = false;
        if (d->voice) MX(x.proc).release(d->voice);
        for (id* o : {&d->url, &d->data}) { if (*o) rt(x).release(x.cpu, *o); *o = 0; }
    }
    rt(x).disposeInstance(x.cpu, self);
}

// ================================================================== OpenAL ===

enum : uint32_t {
    AL_NONE = 0,
    AL_FALSE = 0,
    AL_TRUE = 1,
    AL_SOURCE_RELATIVE = 0x0202,
    AL_PITCH = 0x1003,
    AL_POSITION = 0x1004,
    AL_VELOCITY = 0x1006,
    AL_LOOPING = 0x1007,
    AL_BUFFER = 0x1009,
    AL_GAIN = 0x100A,
    AL_MIN_GAIN = 0x100D,
    AL_MAX_GAIN = 0x100E,
    AL_SOURCE_STATE = 0x1010,
    AL_INITIAL = 0x1011,
    AL_PLAYING = 0x1012,
    AL_PAUSED = 0x1013,
    AL_STOPPED = 0x1014,
    AL_BUFFERS_QUEUED = 0x1015,
    AL_BUFFERS_PROCESSED = 0x1016,
    AL_FORMAT_MONO8 = 0x1100,
    AL_FORMAT_MONO16 = 0x1101,
    AL_FORMAT_STEREO8 = 0x1102,
    AL_FORMAT_STEREO16 = 0x1103,
    AL_FREQUENCY = 0x2001,
    AL_BITS = 0x2002,
    AL_CHANNELS = 0x2003,
    AL_SIZE = 0x2004,
};

struct ALBuffer {
    uint32_t id = 0;
    uint32_t format = AL_FORMAT_STEREO16;
    int freq = 44100;
    int byteSize = 0;
    std::vector<int16_t> stereoPcm;
    Audio::Pcm pcm;   // shared with the mixer voices playing it
};

struct ALSource {
    uint32_t id = 0;
    uint32_t buffer = 0;
    uint32_t state = AL_INITIAL;
    float pitch = 1.0f, gain = 1.0f;
    float minGain = 0.0f, maxGain = 1.0f;
    float pos[3] = {0, 0, 0}, vel[3] = {0, 0, 0}, dir[3] = {0, 0, 0};
    bool looping = false, relative = false;
    std::vector<uint32_t> queuedBuffers;
    uint32_t voice = 0;      // mixer voice while playing or paused
    bool streaming = false;  // voice plays the buffer queue
};

struct OpenALState {
    explicit OpenALState(Process&) {}
    uint32_t nextBuf = 1, nextSrc = 1;
    uint32_t currentDevice = 0, currentContext = 0;
    uint32_t lastError = 0, lastAlcError = 0;
    float listenerGain = 1.0f;
    std::unordered_map<uint32_t, ALBuffer> buffers;
    std::unordered_map<uint32_t, ALSource> sources;
};
OpenALState& OAL(Ctx& x) { return x.proc.service<OpenALState>(); }

uint32_t alc_openDevice(Ctx& x, GuestPtr) { OAL(x).currentDevice = 1; return 1; }
bool alc_closeDevice(Ctx& x, uint32_t) { OAL(x).currentDevice = 0; return true; }
uint32_t alc_createContext(Ctx& x, uint32_t, GuestPtr) { OAL(x).currentContext = 1; return 1; }
bool alc_makeCurrent(Ctx& x, uint32_t ctx) { OAL(x).currentContext = ctx; return true; }
void alc_process(Ctx&, uint32_t) {}
void alc_suspend(Ctx&, uint32_t) {}
void alc_destroy(Ctx& x, uint32_t) { OAL(x).currentContext = 0; }
uint32_t alc_getCurrent(Ctx& x) { return OAL(x).currentContext; }
uint32_t alc_getDevice(Ctx& x, uint32_t) { return OAL(x).currentDevice; }
uint32_t alc_getError(Ctx& x, uint32_t) { const uint32_t e = OAL(x).lastAlcError; OAL(x).lastAlcError = 0; return e; }
bool alc_isExt(Ctx&, uint32_t, GuestPtr) { return false; }
GuestPtr alc_getString(Ctx& x, uint32_t, uint32_t) { return x.proc.internCString("HydrogenVM OpenAL"); }
void alc_macMixerRate(Ctx&, double) {}
double alc_macGetMixerRate(Ctx&) { return 44100.0; }
void alc_macIntSetter(Ctx&, int32_t) {}
void alc_getIntegerv(Ctx& x, uint32_t dev, uint32_t param, int32_t size, GuestPtr data) {
    // ALC_MAJOR_VERSION / ALC_MINOR_VERSION may be queried with a NULL device; everything else needs the open one.
    const bool versionQuery = param == 0x1000 /* ALC_MAJOR_VERSION */ || param == 0x1001 /* ALC_MINOR_VERSION */;
    if (!(versionQuery && !dev) && (!dev || dev != OAL(x).currentDevice)) { OAL(x).lastAlcError = 0xA001 /* ALC_INVALID_DEVICE */; return; }
    if (!data || size < 1) { OAL(x).lastAlcError = 0xA004 /* ALC_INVALID_VALUE */; return; }   // size is signed: -1 is invalid
    // The supported OpenAL API is 1.1; no ALC device attribute list is
    // advertised by this software-only implementation.
    if (param == 0x1000 /* ALC_MAJOR_VERSION */ || param == 0x1001 /* ALC_MINOR_VERSION */) x.mem.write<int32_t>(data, 1);
    else if (param == 0x1002 /* ALC_ATTRIBUTES_SIZE */) x.mem.write<int32_t>(data, 0);
    else OAL(x).lastAlcError = 0xA003 /* ALC_INVALID_ENUM */;
}
int32_t alc_macIntGetter(Ctx&) { return 2; }

uint32_t al_getError(Ctx& x) { const uint32_t e = OAL(x).lastError; OAL(x).lastError = 0; return e; }
GuestPtr al_getString(Ctx& x, uint32_t) { return x.proc.internCString("HydrogenVM OpenAL 1.1"); }

void al_genBuffers(Ctx& x, int32_t n, GuestPtr ids) {
    auto& st = OAL(x);
    if (!ids || n <= 0) return;
    for (int32_t i = 0; i < n; ++i) {
        const uint32_t id = st.nextBuf++;
        st.buffers[id].id = id;
        x.mem.write<uint32_t>(ids + uint32_t(i * 4), id);
    }
}
void al_deleteBuffers(Ctx& x, int32_t n, GuestPtr ids) {
    auto& st = OAL(x);
    if (!ids || n <= 0) return;
    for (int32_t i = 0; i < n; ++i) st.buffers.erase(x.mem.read<uint32_t>(ids + uint32_t(i * 4)));
}
bool al_isBuffer(Ctx& x, uint32_t id) { return id != 0 && OAL(x).buffers.count(id) > 0; }
void al_bufferDataImpl(Ctx& x, uint32_t bid, uint32_t format, GuestPtr data, int32_t size, int32_t freq) {
    auto& st = OAL(x);
    if (!st.buffers.count(bid) || size < 0) return;
    ALBuffer& b = st.buffers[bid];
    b.format = format;
    b.freq = std::max(8000, freq);
    b.byteSize = size;
    b.stereoPcm.clear();
    if (!data || size == 0) return;
    const uint8_t* p = x.mem.host(data);
    if (format == AL_FORMAT_STEREO16) {
        const size_t n = size_t(size) / 2;
        b.stereoPcm.resize(n & ~size_t(1));
        std::memcpy(b.stereoPcm.data(), p, b.stereoPcm.size() * 2);
    } else if (format == AL_FORMAT_MONO16) {
        const size_t frames = size_t(size) / 2;
        b.stereoPcm.resize(frames * 2);
        for (size_t i = 0; i < frames; ++i) {
            int16_t s; std::memcpy(&s, p + i * 2, 2);
            b.stereoPcm[i * 2] = b.stereoPcm[i * 2 + 1] = s;
        }
    } else if (format == AL_FORMAT_MONO8) {
        const size_t frames = size_t(size);
        b.stereoPcm.resize(frames * 2);
        for (size_t i = 0; i < frames; ++i) {
            const int16_t s = int16_t((int(p[i]) - 128) * 256);
            b.stereoPcm[i * 2] = b.stereoPcm[i * 2 + 1] = s;
        }
    } else if (format == AL_FORMAT_STEREO8) {
        const size_t frames = size_t(size) / 2;
        b.stereoPcm.resize(frames * 2);
        for (size_t i = 0; i < frames; ++i) {
            b.stereoPcm[i * 2 + 0] = int16_t((int(p[i * 2 + 0]) - 128) * 256);
            b.stereoPcm[i * 2 + 1] = int16_t((int(p[i * 2 + 1]) - 128) * 256);
        }
    }
}
void al_bufferData(Ctx& x, uint32_t bid, uint32_t format, GuestPtr data, int32_t size, int32_t freq) {
    al_bufferDataImpl(x, bid, format, data, size, freq);
    auto& st = OAL(x);
    if (st.buffers.count(bid)) st.buffers[bid].pcm = sharePcm(st.buffers[bid].stereoPcm);
}
void al_getBufferi(Ctx& x, uint32_t bid, uint32_t param, GuestPtr val) {
    if (!val || !OAL(x).buffers.count(bid)) return;
    const ALBuffer& b = OAL(x).buffers[bid];
    int32_t v = 0;
    if (param == AL_FREQUENCY) v = b.freq;
    else if (param == AL_SIZE) v = b.byteSize;
    else if (param == AL_BITS) v = (b.format == AL_FORMAT_MONO8 || b.format == AL_FORMAT_STEREO8) ? 8 : 16;
    else if (param == AL_CHANNELS) v = (b.format == AL_FORMAT_STEREO8 || b.format == AL_FORMAT_STEREO16) ? 2 : 1;
    else defaulted(x, "alGetBufferi(" + code4(param) + ") answered 0");
    x.mem.write<int32_t>(val, v);
}

// Stereo position from the source's direction (the listener is at the origin).
Audio::VoiceParams alParams(const ALSource& s) {
    const float len = std::sqrt(s.pos[0] * s.pos[0] + s.pos[1] * s.pos[1] + s.pos[2] * s.pos[2]);
    return {std::max(0.0f, s.gain), len > 1e-6f ? std::clamp(s.pos[0] / len, -1.0f, 1.0f) * 0.8f : 0.0f, s.pitch, s.looping};
}
void alUpdate(Ctx& x, const ALSource& s) { if (s.voice) MX(x.proc).setParams(s.voice, alParams(s)); }
// A playing source stops when its voice runs out of audio.
void alRefresh(Ctx& x, ALSource& s) {
    if (s.state == AL_PLAYING && (!s.voice || !MX(x.proc).playing(s.voice))) s.state = AL_STOPPED;
}
void alRelease(Ctx& x, ALSource& s) { if (s.voice) MX(x.proc).release(s.voice); s.voice = 0; s.streaming = false; }
size_t alProcessed(Ctx& x, ALSource& s) {
    alRefresh(x, s);
    if (s.state == AL_STOPPED) return s.queuedBuffers.size();
    if (s.state == AL_INITIAL || !s.streaming) return 0;
    return std::min(s.queuedBuffers.size(), MX(x.proc).processedCount(s.voice));
}

void al_genSources(Ctx& x, int32_t n, GuestPtr ids) {
    auto& st = OAL(x);
    if (!ids || n <= 0) return;
    for (int32_t i = 0; i < n; ++i) {
        const uint32_t id = st.nextSrc++;
        st.sources[id].id = id;
        x.mem.write<uint32_t>(ids + uint32_t(i * 4), id);
    }
    if (st.sources.size() > 1) MX(x.proc).likelyMixesAreMusic();   // see al_sourcePlay
}
void al_deleteSources(Ctx& x, int32_t n, GuestPtr ids) {
    auto& st = OAL(x);
    if (!ids || n <= 0) return;
    for (int32_t i = 0; i < n; ++i) {
        const uint32_t sid = x.mem.read<uint32_t>(ids + uint32_t(i * 4));
        if (st.sources.count(sid)) alRelease(x, st.sources[sid]);
        st.sources.erase(sid);
    }
}
bool al_isSource(Ctx& x, uint32_t id) { return id != 0 && OAL(x).sources.count(id) > 0; }
void al_sourcef(Ctx& x, uint32_t sid, uint32_t param, float val) {
    if (!OAL(x).sources.count(sid)) return;
    ALSource& s = OAL(x).sources[sid];
    if (param == AL_PITCH) s.pitch = val;
    else if (param == AL_GAIN) s.gain = val;
    else if (param == AL_MIN_GAIN) s.minGain = val;
    else if (param == AL_MAX_GAIN) s.maxGain = val;
    audioTrace("alSourcef", sid, (uint64_t(param) << 32) | uint32_t(std::lround(val * 1000000.0f)));
    alUpdate(x, s);
}
void al_source3f(Ctx& x, uint32_t sid, uint32_t param, float v1, float v2, float v3) {
    if (!OAL(x).sources.count(sid)) return;
    ALSource& s = OAL(x).sources[sid];
    if (param == AL_POSITION) { s.pos[0] = v1; s.pos[1] = v2; s.pos[2] = v3; }
    else if (param == AL_VELOCITY) { s.vel[0] = v1; s.vel[1] = v2; s.vel[2] = v3; }
    else if (param == 0x1005 /* AL_DIRECTION */) { s.dir[0] = v1; s.dir[1] = v2; s.dir[2] = v3; }
    alUpdate(x, s);
}
void al_sourcefv(Ctx& x, uint32_t sid, uint32_t param, GuestPtr vals) {
    audioTrace("alSourcefv", sid, param);
    if (vals) al_source3f(x, sid, param, x.mem.read<float>(vals), x.mem.read<float>(vals + 4), x.mem.read<float>(vals + 8));
}
void al_sourcei(Ctx& x, uint32_t sid, uint32_t param, int32_t val) {
    if (!OAL(x).sources.count(sid)) return;
    ALSource& s = OAL(x).sources[sid];
    if (param == AL_BUFFER) { s.buffer = uint32_t(val); s.queuedBuffers.clear(); }
    else if (param == AL_LOOPING) s.looping = val != 0;
    else if (param == AL_SOURCE_RELATIVE) s.relative = val != 0;
    audioTrace("alSourcei", sid, (uint64_t(param) << 32) | uint32_t(val));
    alUpdate(x, s);
}
// Playback position of a source in seconds, samples (frames) or bytes of its buffer's format:
// AL_SEC_OFFSET / AL_SAMPLE_OFFSET / AL_BYTE_OFFSET. Rhythm games time their charts to it
// (Groove Coaster Zero reads AL_SAMPLE_OFFSET as a float; at a constant 0 nothing moved).
bool alOffset(Ctx& x, const ALSource& s, uint32_t param, double& out) {
    if (param != 0x1024 && param != 0x1025 && param != 0x1026) return false;
    out = 0;
    if (!s.voice) return true;
    const double secs = MX(x.proc).positionSeconds(s.voice);
    if (param == 0x1024) { out = secs; return true; }
    auto& bufs = OAL(x).buffers;
    const uint32_t bid = s.buffer ? s.buffer : (s.queuedBuffers.empty() ? 0 : s.queuedBuffers.front());
    const auto it = bufs.find(bid);
    const int freq = it != bufs.end() ? it->second.freq : 44100;
    const double frames = std::floor(secs * freq);
    if (param == 0x1025) { out = frames; return true; }
    const uint32_t f = it != bufs.end() ? it->second.format : AL_FORMAT_STEREO16;
    const int bytesPerFrame = f == 0x1100 ? 1 : f == 0x1101 || f == 0x1102 ? 2 : 4;   // mono8, mono16 / stereo8, stereo16
    out = frames * bytesPerFrame;
    return true;
}
void al_getSourcef(Ctx& x, uint32_t sid, uint32_t param, GuestPtr val) {
    if (!val || !OAL(x).sources.count(sid)) return;
    ALSource& s = OAL(x).sources[sid];
    alRefresh(x, s);
    float v = param == AL_PITCH ? s.pitch : param == AL_GAIN ? s.gain :
              param == AL_MIN_GAIN ? s.minGain : param == AL_MAX_GAIN ? s.maxGain : 0.0f;
    double offset = 0;
    if (alOffset(x, s, param, offset)) v = float(offset);
    else if (param != AL_PITCH && param != AL_GAIN && param != AL_MIN_GAIN && param != AL_MAX_GAIN)
        defaulted(x, "alGetSourcef(" + code4(param) + ") answered 0");
    x.mem.write<float>(val, v);
}
void al_getSource3f(Ctx& x, uint32_t sid, uint32_t param, GuestPtr v1, GuestPtr v2, GuestPtr v3) {
    if (!v1 || !v2 || !v3) { OAL(x).lastError = 0xA003 /* AL_INVALID_VALUE */; return; }
    if (!OAL(x).sources.count(sid)) { OAL(x).lastError = 0xA001 /* AL_INVALID_NAME */; return; }
    const ALSource& s = OAL(x).sources[sid];
    const float* v = nullptr;
    if (param == AL_POSITION) v = s.pos;
    else if (param == AL_VELOCITY) v = s.vel;
    else if (param == 0x1005 /* AL_DIRECTION */) v = s.dir;
    else { OAL(x).lastError = 0xA002 /* AL_INVALID_ENUM */; return; }
    if (v) { x.mem.write<float>(v1, v[0]); x.mem.write<float>(v2, v[1]); x.mem.write<float>(v3, v[2]); }
}
void al_getSourcei(Ctx& x, uint32_t sid, uint32_t param, GuestPtr val) {
    if (!val || !OAL(x).sources.count(sid)) return;
    ALSource& s = OAL(x).sources[sid];
    alRefresh(x, s);
    int32_t v = 0;
    if (param == AL_SOURCE_STATE) v = int32_t(s.state);
    else if (param == AL_BUFFER) v = int32_t(s.buffer);
    else if (param == AL_LOOPING) v = s.looping ? 1 : 0;
    else if (param == AL_SOURCE_RELATIVE) v = s.relative ? 1 : 0;
    else if (param == AL_BUFFERS_QUEUED) v = int32_t(s.queuedBuffers.size());
    else if (param == AL_BUFFERS_PROCESSED) v = int32_t(alProcessed(x, s));
    else if (double offset = 0; alOffset(x, s, param, offset)) v = int32_t(offset);
    else defaulted(x, "alGetSourcei(" + code4(param) + ") answered 0");
    x.mem.write<int32_t>(val, v);
}
void al_sourcePlay(Ctx& x, uint32_t sid) {
    auto& st = OAL(x);
    audioTrace("alSourcePlay", sid);
    if (!st.sources.count(sid)) return;
    ALSource& s = st.sources[sid];
    Audio::Mixer& mx = MX(x.proc);
    if (s.state == AL_PAUSED && s.voice) { mx.setPaused(s.voice, false); s.state = AL_PLAYING; return; }
    alRelease(x, s);   // playing again restarts from the beginning
    // A looping source repeats its whole queue and none of its buffers ever finish. The
    // mixer only repeats a single sound, so the queue is joined into one (Pocket Ants queues
    // its rain as one looping buffer; played as a stream it stopped after one pass).
    Audio::Pcm joined;
    int joinedRate = 0;
    if (s.looping && !s.queuedBuffers.empty()) {
        bool sameRate = true;
        size_t total = 0;
        for (uint32_t bid : s.queuedBuffers) {
            if (!st.buffers.count(bid) || !st.buffers[bid].pcm) continue;
            if (!joinedRate) joinedRate = st.buffers[bid].freq;
            sameRate = sameRate && st.buffers[bid].freq == joinedRate;
            total += st.buffers[bid].pcm->size();
        }
        if (sameRate && total != 0) {
            if (s.queuedBuffers.size() == 1) joined = st.buffers[s.queuedBuffers.front()].pcm;
            else {
                std::vector<int16_t> all;
                all.reserve(total);
                for (uint32_t bid : s.queuedBuffers)
                    if (st.buffers.count(bid) && st.buffers[bid].pcm) all.insert(all.end(), st.buffers[bid].pcm->begin(), st.buffers[bid].pcm->end());
                joined = std::make_shared<const std::vector<int16_t>>(std::move(all));
            }
        }
    }
    if (joined) {
        s.voice = mx.play(joined, joinedRate, alParams(s));
    } else if (!s.queuedBuffers.empty()) {
        // With one source for everything (Angry Birds Hatchery Island HD), the game mixes its music and effects itself. If
        // it makes others later, for its effects, this one was its music.
        s.voice = mx.createStream(alParams(s), st.sources.size() == 1, true);
        s.streaming = true;
        for (uint32_t bid : s.queuedBuffers)
            if (st.buffers.count(bid)) mx.enqueue(s.voice, st.buffers[bid].pcm, st.buffers[bid].freq, bid);
    } else if (s.buffer && st.buffers.count(s.buffer)) {
        s.voice = mx.play(st.buffers[s.buffer].pcm, st.buffers[s.buffer].freq, alParams(s));
    }
    s.state = AL_PLAYING;
    audioTrace("alSourcePlayState", sid, (uint64_t(s.state) << 32) | s.voice);
    audioTrace("alSourcePlayQueue", sid, s.queuedBuffers.size());
    audioTrace("alSourcePlayGain", sid, uint64_t(std::lround(s.gain * 1000000.0f)));
}
void al_sourcePause(Ctx& x, uint32_t sid) {
    if (!OAL(x).sources.count(sid)) return;
    ALSource& s = OAL(x).sources[sid];
    alRefresh(x, s);
    if (s.state != AL_PLAYING) return;
    if (s.voice) MX(x.proc).setPaused(s.voice, true);
    s.state = AL_PAUSED;
}
void al_sourceStop(Ctx& x, uint32_t sid) {
    if (!OAL(x).sources.count(sid)) return;
    ALSource& s = OAL(x).sources[sid];
    audioTrace("alSourceStop", sid, s.state);
    if (s.voice) MX(x.proc).stop(s.voice);
    if (s.state != AL_INITIAL) s.state = AL_STOPPED;
}
void al_sourceRewind(Ctx& x, uint32_t sid) { if (OAL(x).sources.count(sid)) { ALSource& s = OAL(x).sources[sid]; alRelease(x, s); s.state = AL_INITIAL; } }
void al_sourceQueueBuffers(Ctx& x, uint32_t sid, int32_t n, GuestPtr bids) {
    auto& st = OAL(x);
    if (!st.sources.count(sid) || !bids || n <= 0) return;
    ALSource& s = st.sources[sid];
    alRefresh(x, s);
    audioTrace("alSourceQueueState", sid, (uint64_t(s.state) << 32) | s.voice);
    s.buffer = 0;
    for (int32_t i = 0; i < n; ++i) {
        const uint32_t bid = x.mem.read<uint32_t>(bids + uint32_t(i * 4));
        s.queuedBuffers.push_back(bid);
        if (s.streaming && s.voice && (s.state == AL_PLAYING || s.state == AL_PAUSED) && st.buffers.count(bid))
            MX(x.proc).enqueue(s.voice, st.buffers[bid].pcm, st.buffers[bid].freq, bid);
        audioTrace("alSourceQueueBuffer", sid, (uint64_t(bid) << 32) | uint32_t(s.queuedBuffers.size()));
    }
}
void al_sourceUnqueueBuffers(Ctx& x, uint32_t sid, int32_t n, GuestPtr bids) {
    auto& st = OAL(x);
    if (!st.sources.count(sid) || !bids || n <= 0) return;
    ALSource& s = st.sources[sid];
    const size_t avail = alProcessed(x, s);
    audioTrace("alSourceUnqueue", sid, (uint64_t(avail) << 32) | uint32_t(n));
    if (size_t(n) > avail) { st.lastError = 0xA004; /* AL_INVALID_VALUE */ return; }
    for (int32_t i = 0; i < n; ++i) {
        x.mem.write<uint32_t>(bids + uint32_t(i * 4), s.queuedBuffers.front());
        s.queuedBuffers.erase(s.queuedBuffers.begin());
    }
    if (s.voice && s.streaming && s.state != AL_STOPPED) MX(x.proc).takeProcessed(s.voice, size_t(n));
}
void al_listenerf(Ctx& x, uint32_t param, float val) { if (param == AL_GAIN) { OAL(x).listenerGain = val; MX(x.proc).setMasterGain(val); audioTrace("alListenerGain", param, uint64_t(std::lround(val * 1000000.0f))); } }
void al_listener3f(Ctx&, uint32_t, float, float, float) {}
void al_listenerfv(Ctx&, uint32_t, GuestPtr) {}
void al_getListenerf(Ctx& x, uint32_t param, GuestPtr val) {
    if (val) x.mem.write<float>(val, param == AL_GAIN ? OAL(x).listenerGain : 0.0f);
    if (param != AL_GAIN) defaulted(x, "alGetListenerf(" + code4(param) + ") answered 0");
}
void al_getListenerfv(Ctx& x, uint32_t param, GuestPtr val) {
    if (!val) return;
    const uint32_t n = param == 0x100F /* AL_ORIENTATION */ ? 6 : 3;
    for (uint32_t i = 0; i < n; ++i) x.mem.write<float>(val + i * 4, param == 0x100F && (i == 2 || i == 4) ? (i == 2 ? -1.0f : 1.0f) : 0.0f);
}
void al_getSourcefv(Ctx& x, uint32_t sid, uint32_t param, GuestPtr val) {
    if (!val || !OAL(x).sources.count(sid)) return;
    const ALSource& s = OAL(x).sources[sid];
    const float* v = param == 0x1004 /* AL_POSITION */ ? s.pos : param == 0x1006 /* AL_VELOCITY */ ? s.vel : nullptr;
    for (int i = 0; i < 3; ++i) x.mem.write<float>(val + uint32_t(i) * 4, v ? v[i] : (i == 0 && param == AL_GAIN ? s.gain : i == 0 && param == AL_PITCH ? s.pitch : 0.0f));
}
// alcGetProcAddress / alGetProcAddress: extensions are looked up as exported functions
// (alBufferDataStatic is plain alBufferData here: the data is copied).
uint32_t al_getProcAddress(Ctx& x, GuestPtr name) {
    const std::string n = x.proc.readCString(name);
    if (auto a = x.proc.lookupSymbol("_" + n)) return *a;
    defaulted(x, "alGetProcAddress(\"" + n + "\") found no such extension (answered NULL)");
    return 0;
}
uint32_t alc_getProcAddress(Ctx& x, uint32_t, GuestPtr name) { return al_getProcAddress(x, name); }
void al_noop1(Ctx&, uint32_t) {}

// --------------------------------------------------------------- StoreKit ---
bool sk_canPay(Ctx& x, id, SEL) { noteOnce(x, "StoreKit (in-app purchases are disabled)"); return false; }
id sk_queue(Ctx& x, id self, SEL) {
    static const char sharedKey = 0; uint32_t& shared = x.proc.processSlot(&sharedKey);
    if (!shared) { shared = rt(x).createInstance(self); rt(x).makeImmortal(shared); }
    return shared;
}
void sk_ignoreObj(Ctx&, id, SEL, id) {}
void sk_noop(Ctx&, id, SEL) {}
id sk_empty(Ctx& x, id, SEL) { return Foundation::makeArray(x, {}); }
id sk_zero_id(Ctx&, id, SEL) { return 0; }
char sk_zero_c(Ctx&, id, SEL) { return 0; }
int32_t sk_zero_i(Ctx&, id, SEL) { return 0; }
// A payment request retains its product ID, independently of App Store access.
struct PaymentData : ObjC::HostObject { id identifier = 0; int32_t quantity = 1; };
id sk_paymentWithId(Ctx& x, id cls, SEL, id identifier) {
    if (!identifier) return 0;
    const id obj = rt(x).createInstance(cls);
    auto data = std::make_unique<PaymentData>();
    data->identifier = rt(x).retain(x.cpu, identifier);
    rt(x).setHost(obj, std::move(data));
    return autoreleased(x, obj);
}
id sk_paymentId(Ctx& x, id self, SEL) {
    auto* d = rt(x).hostIf<PaymentData>(self);
    return d ? d->identifier : 0;
}
int32_t sk_paymentQuantity(Ctx& x, id self, SEL) {
    auto* d = rt(x).hostIf<PaymentData>(self);
    return d ? d->quantity : 1;
}
void sk_setPaymentQuantity(Ctx& x, id self, SEL, int32_t q) {
    if (q < 1 || q > 10) throw ObjC::ObjCError("SKMutablePayment quantity outside 1...10");
    auto* d = rt(x).hostIf<PaymentData>(self);
    if (!d) {
        rt(x).setHost(self, std::make_unique<PaymentData>());
        d = rt(x).hostIf<PaymentData>(self);
    }
    d->quantity = q;
}
void sk_paymentDealloc(Ctx& x, id self, SEL) {
    if (auto* d = rt(x).hostIf<PaymentData>(self))
        if (d->identifier) rt(x).release(x.cpu, d->identifier);
    rt(x).disposeInstance(x.cpu, self);
}


// SKProductsRequest: no App Store, so every product id is "invalid" and the
// delegate gets an empty response (not an error — IAP code expects a response).
struct ProductsRequest : ObjC::HostObject { id delegate = 0, ids = 0; };
id skpr_initWithIds(Ctx& x, id self, SEL, id ids) {
    auto h = std::make_unique<ProductsRequest>();
    h->ids = ids ? rt(x).retain(x.cpu, ids) : 0;
    rt(x).setHost(self, std::move(h));
    return self;
}
id skpr_delegate(Ctx& x, id self, SEL) { auto* h = rt(x).hostIf<ProductsRequest>(self); return h ? h->delegate : 0; }
void skpr_setDelegate(Ctx& x, id self, SEL, id d) { if (auto* h = rt(x).hostIf<ProductsRequest>(self)) h->delegate = d; }
void skpr_start(Ctx& x, id self, SEL) {
    auto* h = rt(x).hostIf<ProductsRequest>(self);
    if (!h || !h->delegate) return;
    rt(x).retain(x.cpu, self);
    Process* p = &x.proc;
    Foundation::mainRunLoop(x.proc).post([p, self](CPU::Cpu& c) {
        Ctx cx{*p, c, p->mem()};
        auto* h = rt(cx).hostIf<ProductsRequest>(self);
        if (h && h->delegate && rt(cx).respondsTo(h->delegate, rt(cx).sel("productsRequest:didReceiveResponse:"))) {
            const id response = rt(cx).createInstance(rt(cx).getClass("SKProductsResponse"));
            rt(cx).makeImmortal(response);
            // stash the requested ids on the response for -invalidProductIdentifiers
            if (h->ids) rt(cx).setAssociated(c, response, 1, h->ids, 1);
            rt(cx).send(c, h->delegate, "productsRequest:didReceiveResponse:", {self, response});
        }
        if (h && h->delegate && rt(cx).respondsTo(h->delegate, rt(cx).sel("requestDidFinish:")))
            rt(cx).send(c, h->delegate, "requestDidFinish:", {self});
        rt(cx).release(c, self);
    });
}
void skpr_cancel(Ctx&, id, SEL) {}
void skpr_dealloc(Ctx& x, id self, SEL) {
    if (auto* h = rt(x).hostIf<ProductsRequest>(self)) if (h->ids) rt(x).release(x.cpu, h->ids);
    rt(x).disposeInstance(x.cpu, self);
}
id skresp_products(Ctx& x, id, SEL) { return Foundation::makeArray(x, {}); }
id skresp_invalid(Ctx& x, id self, SEL) {
    const id ids = rt(x).getAssociated(self, 1);
    if (!ids) return Foundation::makeArray(x, {});
    if (rt(x).respondsTo(ids, rt(x).sel("allObjects"))) return id(rt(x).send(x.cpu, ids, "allObjects"));   // NSSet -> array
    return ids;
}

// ------------------------------------------------------------- MessageUI ---
bool mf_no(Ctx&, id, SEL) { return false; }

} // namespace

void registerPlatformStubs(Process& p, ObjC::Runtime& r) {
    // AudioSession & AudioServices
    p.def<&as_init>("_AudioSessionInitialize");
    p.def<&as_setProperty>("_AudioSessionSetProperty");
    supportDef<&as_getProperty>(p, "_AudioSessionGetProperty", SupportStatus::Approx, "fixed device answers: 44.1 kHz, stereo out, mono in, a 512-frame I/O buffer; other properties read 0");
    p.def<&as_getPropertySize>("_AudioSessionGetPropertySize");
    p.def<&as_setActive>("_AudioSessionSetActive");
    p.def<&as_addListener>("_AudioSessionAddPropertyListener");
    p.def<&as_addListener>("_AudioSessionRemovePropertyListenerWithUserData");
    supportDef<&ss_create>(p, "_AudioServicesCreateSystemSoundID", SupportStatus::Approx,
                           "Decodes the file and returns a sound id; reports success even for a file it cannot decode, where iOS returns an error");
    p.def<&ss_play>("_AudioServicesPlaySystemSound");
    p.def<&ss_playAlert>("_AudioServicesPlayAlertSound");
    p.def<&ss_dispose>("_AudioServicesDisposeSystemSoundID");
    p.def<&ss_addCompletion>("_AudioServicesAddSystemSoundCompletion");
    p.def<&ss_removeCompletion>("_AudioServicesRemoveSystemSoundCompletion");

    // AudioQueue
    supportDef<&aq_newOutput>(p, "_AudioQueueNewOutput", SupportStatus::Approx, "Plays linear PCM and MP3 queues through the mixer; a queue in another compressed format is reported as missing");
    p.def<&aq_newInput>("_AudioQueueNewInput");
    p.def<&aq_allocateBuffer>("_AudioQueueAllocateBuffer");
    p.def<&aq_allocateBufferWithPacketDescriptions>("_AudioQueueAllocateBufferWithPacketDescriptions");
    p.def<&aq_freeBuffer>("_AudioQueueFreeBuffer");
    p.def<&aq_enqueueBuffer>("_AudioQueueEnqueueBuffer");
    p.defineFunction("_AudioQueueEnqueueBufferWithParameters", aq_enqueueWithParams);
    p.def<&aq_setProperty>("_AudioQueueSetProperty");
    supportDef<&aq_getProperty>(p, "_AudioQueueGetProperty", SupportStatus::Approx, "Answers IsRunning, the device sample rate and channel count; other properties read as zero");
    supportDef<&aq_getPropertySize>(p, "_AudioQueueGetPropertySize", SupportStatus::Approx, "8 for the device sample rate (Float64), 4 for every other property");
    supportDef<&aq_addPropertyListener>(p, "_AudioQueueAddPropertyListener", SupportStatus::Approx, "Listeners are kept; only IsRunning changes are reported");
    supportDef<&aq_removePropertyListener>(p, "_AudioQueueRemovePropertyListener", SupportStatus::Real, "Removes a kept listener");
    p.def<&aq_createTimeline>("_AudioQueueCreateTimeline");
    p.def<&aq_disposeTimeline>("_AudioQueueDisposeTimeline");
    supportDef<&aq_getCurrentTime>(p, "_AudioQueueGetCurrentTime", SupportStatus::Approx, "Sample time only (44.1 kHz playback clock since AudioQueueStart, or the recorder's frames); no host time; timelines ignored");
    supportDef<&aq_start>(p, "_AudioQueueStart", SupportStatus::Real, "Starts playback or recording and tells IsRunning listeners");
    p.def<&aq_pause>("_AudioQueuePause");
    supportDef<&aq_stop>(p, "_AudioQueueStop", SupportStatus::Approx,
                         "Stops at once, or after what is queued has played when not immediate; an offline queue drops its queued audio. An immediate stop does not hand buffers back");
    p.def<&aq_flush>("_AudioQueueFlush");
    supportDef<&aq_prime>(p, "_AudioQueuePrime", SupportStatus::Approx, "nothing is decoded ahead; reports zero frames prepared");
    supportDef<&aq_reset>(p, "_AudioQueueReset", SupportStatus::Approx,
                          "Drops queued audio (mixer voice, recorder or offline queue); buffers are not handed back");
    supportDef<&aq_dispose>(p, "_AudioQueueDispose", SupportStatus::Real, "Stops the queue and frees its buffers, their packet descriptions and its voice");
    p.def<&aq_setParam>("_AudioQueueSetParameter");
    p.def<&aq_getParam>("_AudioQueueGetParameter");
    p.def<&aq_offlineRender>("_AudioQueueOfflineRender");
    p.def<&aq_setOfflineFormat>("_AudioQueueSetOfflineRenderFormat");

    // AudioFile & AudioUnit
    p.def<&af_openURL>("_AudioFileOpenURL");
    p.def<&af_getPropertyInfo>("_AudioFileGetPropertyInfo");
    p.def<&afmt_getPropertyInfo>("_AudioFormatGetPropertyInfo");
    p.def<&afmt_getProperty>("_AudioFormatGetProperty");
    supportDef<&af_getProperty>(p, "_AudioFileGetProperty", SupportStatus::Approx,
                                "Answers the format, counts, sizes, packet table and duration of the decoded LPCM view; 'pty?' for other properties");
    p.def<&af_readBytes>("_AudioFileReadBytes");
    p.defineFunction("_AudioFileOpenWithCallbacks", af_openWithCallbacks);
    p.defineFunction("_AudioFileReadPacketData", [](Ctx& x) { af_readPackets(x, true); });
    p.defineFunction("_AudioFileReadPackets", [](Ctx& x) { af_readPackets(x, false); });
    p.def<&af_close>("_AudioFileClose");
    p.def<&af_createWithURL>("_AudioFileCreateWithURL");
    p.defineFunction("_AudioFileWriteBytes", af_writeBytes);
    p.defineFunction("_AudioFileWritePackets", af_writePackets);
    p.def<&af_setProperty>("_AudioFileSetProperty");
    p.def<&eaf_openURL>("_ExtAudioFileOpenURL");
    p.def<&eaf_wrap>("_ExtAudioFileWrapAudioFileID");
    p.def<&eaf_dispose>("_ExtAudioFileDispose");
    p.def<&eaf_createWithURL>("_ExtAudioFileCreateWithURL");
    p.def<&eaf_write>("_ExtAudioFileWrite");
    p.def<&eaf_write>("_ExtAudioFileWriteAsync");
    p.def<&eaf_getPropertyInfo>("_ExtAudioFileGetPropertyInfo");
    p.def<&eaf_getProperty>("_ExtAudioFileGetProperty");
    p.def<&eaf_setProperty>("_ExtAudioFileSetProperty");
    p.def<&eaf_read>("_ExtAudioFileRead");
    p.defineFunction("_ExtAudioFileSeek", [](Ctx& x) { eaf_seek(x); });
    p.def<&eaf_tell>("_ExtAudioFileTell");
    p.def<&au_thread>("__hvm_audio_unit_pump");
    p.def<&ac_findNext>("_AudioComponentFindNext");
    p.def<&ac_instanceNew>("_AudioComponentInstanceNew");
    p.def<&ac_dispose>("_AudioComponentInstanceDispose");
    p.def<&au_init>("_AudioUnitInitialize");
    p.def<&au_uninit>("_AudioUnitUninitialize");
    p.def<&au_start>("_AudioOutputUnitStart");
    p.def<&au_stop>("_AudioOutputUnitStop");
    p.def<&au_setProp>("_AudioUnitSetProperty");
    supportDef<&au_getProp>(p, "_AudioUnitGetProperty", SupportStatus::Approx, "Stream format (per mixer input) and maximum frames per slice; other properties are left untouched");
    p.def<&au_setParam>("_AudioUnitSetParameter");
    supportDef<&au_getParam>(p, "_AudioUnitGetParameter", SupportStatus::Approx, "every parameter reads 1.0 (logged as Defaulted)");
    p.def<&au_render>("_AudioUnitRender");
    p.def<&aug_new>("_NewAUGraph");
    // Tuning of the converter inside an ExtAudioFile (bit rate, quality): accepted, the
    // runtime's own encoders and decoders have no such settings.
    supportDef<&au_converterSetProperty>(p, "_AudioConverterSetProperty", SupportStatus::Approx, "Accepted; converter tuning is not applied");
    supportDef<&au_converterGetProperty>(p, "_AudioConverterGetProperty", SupportStatus::Approx,
                                         "ExtAudioFile converters: input/output formats; other properties are reported unsupported");
    p.def<&aug_dispose>("_DisposeAUGraph");
    p.def<&aug_addNode>("_AUGraphAddNode");
    p.def<&aug_ok2>("_AUGraphRemoveNode");
    p.def<&aug_nodeInfo>("_AUGraphNodeInfo");
    p.def<&aug_ok1>("_AUGraphOpen");
    p.def<&aug_ok1>("_AUGraphClose");
    p.def<&aug_ok1>("_AUGraphInitialize");
    p.def<&aug_ok1>("_AUGraphUninitialize");
    p.def<&aug_start>("_AUGraphStart");
    p.def<&aug_stop>("_AUGraphStop");
    supportDef<&aug_isRunning>(p, "_AUGraphIsRunning", SupportStatus::Real, "Follows AUGraphStart and AUGraphStop");
    supportDef<&aug_isOpen>(p, "_AUGraphIsOpen", SupportStatus::Approx, "Every graph reports open");
    supportDef<&aug_isOpen>(p, "_AUGraphIsInitialized", SupportStatus::Approx, "Every graph reports initialized");
    p.def<&aug_update>("_AUGraphUpdate");
    p.def<&aug_setInputCallback>("_AUGraphSetNodeInputCallback");
    p.def<&aug_connect>("_AUGraphConnectNodeInput");
    supportDef<&aug_disconnect>(p, "_AUGraphDisconnectNodeInput", SupportStatus::Real, "Removes the source feeding the node");
    p.def<&aug_ok1>("_AUGraphClearConnections");
    p.def<&aug_getIndNode>("_AUGraphGetIndNode");
    supportDef<&aug_getNodeCount>(p, "_AUGraphGetNodeCount", SupportStatus::Real, "Counts the nodes added to the graph");
    supportDef<&au_addRenderNotify>(p, "_AudioUnitAddRenderNotify", SupportStatus::Approx,
        "Called before and after each 10 ms render cycle of a running output chain, with a silent buffer");
    supportDef<&au_removeRenderNotify>(p, "_AudioUnitRemoveRenderNotify", SupportStatus::Real, "Removes a registered render notification");

    // OpenAL
    p.def<&alc_openDevice>("_alcOpenDevice");
    p.def<&alc_closeDevice>("_alcCloseDevice");
    p.def<&alc_createContext>("_alcCreateContext");
    p.def<&alc_makeCurrent>("_alcMakeContextCurrent");
    p.def<&alc_process>("_alcProcessContext");
    p.def<&alc_suspend>("_alcSuspendContext");
    p.def<&alc_destroy>("_alcDestroyContext");
    p.def<&alc_getCurrent>("_alcGetCurrentContext");
    p.def<&alc_getDevice>("_alcGetContextsDevice");
    supportDef<&alc_getIntegerv>(p, "_alcGetIntegerv", SupportStatus::Approx,
        "Validates the device and buffer, reports ALC 1.1 and an empty attribute list; other queries set ALC_INVALID_ENUM");
    p.def<&alc_getError>("_alcGetError");
    p.def<&alc_isExt>("_alcIsExtensionPresent");
    p.def<&alc_getString>("_alcGetString");
    p.def<&alc_macMixerRate>("_alcMacOSXMixerOutputRate");
    p.def<&alc_macGetMixerRate>("_alcMacOSXGetMixerOutputRate");
    p.def<&alc_macIntSetter>("_alcMacOSXRenderingQuality");
    p.def<&alc_macIntGetter>("_alcMacOSXGetRenderingQuality");
    p.def<&alc_macIntSetter>("_alcMacOSXMixerMaxiumumBusses");
    p.def<&alc_macIntGetter>("_alcMacOSXGetMixerMaxiumumBusses");
    p.def<&alc_macIntSetter>("_alMacOSXRenderChannelCount");
    p.def<&alc_macIntGetter>("_alMacOSXGetRenderChannelCount");

    p.def<&al_getError>("_alGetError");
    p.def<&al_getString>("_alGetString");
    p.def<&al_genBuffers>("_alGenBuffers");
    p.def<&al_deleteBuffers>("_alDeleteBuffers");
    p.def<&al_isBuffer>("_alIsBuffer");
    p.def<&al_bufferData>("_alBufferData");
    p.def<&al_getBufferi>("_alGetBufferi");
    p.def<&al_genSources>("_alGenSources");
    p.def<&al_deleteSources>("_alDeleteSources");
    p.def<&al_isSource>("_alIsSource");
    p.def<&al_sourcef>("_alSourcef");
    p.def<&al_source3f>("_alSource3f");
    p.def<&al_sourcefv>("_alSourcefv");
    p.def<&al_sourcei>("_alSourcei");
    p.def<&al_getSourcef>("_alGetSourcef");
    p.def<&al_getSource3f>("_alGetSource3f");
    p.def<&al_getSourcei>("_alGetSourcei");
    p.def<&al_sourcePlay>("_alSourcePlay");
    p.def<&al_sourcePause>("_alSourcePause");
    p.def<&al_sourceStop>("_alSourceStop");
    p.def<&al_sourceRewind>("_alSourceRewind");
    p.def<&al_sourceQueueBuffers>("_alSourceQueueBuffers");
    p.def<&al_sourceUnqueueBuffers>("_alSourceUnqueueBuffers");
    p.def<&al_listenerf>("_alListenerf");
    p.def<&al_listener3f>("_alListener3f");
    p.def<&al_listenerfv>("_alListenerfv");
    p.def<&al_getListenerf>("_alGetListenerf");
    p.def<&al_getListenerfv>("_alGetListenerfv");
    p.def<&al_getSourcefv>("_alGetSourcefv");
    p.def<&al_getProcAddress>("_alGetProcAddress");
    p.def<&alc_getProcAddress>("_alcGetProcAddress");
    p.def<&al_bufferData>("_alBufferDataStatic");
    p.def<&al_bufferData>("_alBufferDataStaticProc");
    p.def<&al_noop1>("_alDistanceModel");
    p.def<&al_noop1>("_alDopplerFactor");
    p.def<&al_noop1>("_alSpeedOfSound");

    // AVAudioSession
    ObjC::ClassBuilder avs = r.defineClass("AVAudioSession", "NSObject");
    avs.cm<&avs_shared>("sharedInstance");
    supportMethod(p, avs, "AVAudioSession", "setCategory:error:", [](Ctx& x) { callWrapped<&avs_setCategory>(x); },
                  SupportStatus::Approx, "Stores category and resets options; always reports success without validating or configuring the host", "c@:@^@");
    supportMethod(p, avs, "AVAudioSession", "setCategory:withOptions:error:", [](Ctx& x) { callWrapped<&avs_setCategoryOptions>(x); },
                  SupportStatus::Approx, "Stores category and options; always reports success without validating or configuring the host", "c@:@I^@");
    supportMethod(p, avs, "AVAudioSession", "setCategory:mode:options:error:", [](Ctx& x) { callWrapped<&avs_setCategoryModeOptions>(x); },
                  SupportStatus::Approx, "Stores category, mode and options; always reports success without validating or configuring the host", "c@:@@I^@");
    supportMethod(p, avs, "AVAudioSession", "setMode:error:", [](Ctx& x) { callWrapped<&avs_setMode>(x); },
                  SupportStatus::Approx, "Stores mode and adds video-chat options; always reports success without validation or host configuration", "c@:@^@");
    avs.m<&avs_yesBoolErr>("setActive:error:", "c@:c^@").m<&avs_yesErr2>("setActive:withOptions:error:", "c@:cI^@")
       .m<&avs_category>("category").m<&avs_otherMusic>("isOtherAudioPlaying", "c@:")
       .m<&avs_otherMusic>("secondaryAudioShouldBeSilencedHint", "c@:").m<&avs_setDelegate>("setDelegate:", "v@:@")
       .m<&avs_rate>("sampleRate", "d@:").m<&avs_rate>("currentHardwareSampleRate", "d@:").m<&avs_rate>("preferredSampleRate", "d@:")
       .m<&avs_yesDoubleErr>("setPreferredSampleRate:error:", "c@:d^@").m<&avs_yesDoubleErr>("setPreferredHardwareSampleRate:error:", "c@:d^@")
       .m<&avs_yesDoubleErr>("setPreferredIOBufferDuration:error:", "c@:d^@").m<&avs_volume>("outputVolume", "f@:")
       // Read-only state (Hungry Shark Evolution asks for -mode at startup).
       .m<&avs_mode>("mode").m<&avs_options>("categoryOptions", "I@:").m<&avs_yes>("isInputAvailable", "c@:")
       .m<&avs_yes>("inputIsAvailable", "c@:").m<&avs_two>("outputNumberOfChannels", "i@:").m<&avs_one>("inputNumberOfChannels", "i@:")
       .m<&avs_ioDuration>("IOBufferDuration", "d@:").m<&avs_ioDuration>("preferredIOBufferDuration", "d@:")
       .m<&avs_ioDuration>("outputLatency", "d@:").m<&avs_ioDuration>("inputLatency", "d@:")
       .m<&avs_emptyArray>("availableInputs");
    supportMethod(p, avs, "AVAudioSession", "currentRoute", [](Ctx& x) { x.cpu.r[0] = avs_currentRoute(x, x.cpu.r[0]); },
                  SupportStatus::Approx, "Always reports one built-in speaker output; the host's real route is not visible to the guest",
                  "@@:");
    ObjC::ClassBuilder routeCls = r.defineClass("AVAudioSessionRouteDescription", "NSObject");
    routeCls.m<&route_inputs>("inputs").m<&route_outputs>("outputs");
    ObjC::ClassBuilder portCls = r.defineClass("AVAudioSessionPortDescription", "NSObject");
    portCls.m<&port_type>("portType").m<&port_name>("portName").m<&port_uid>("UID");
    supportMethod(p, portCls, "AVAudioSessionPortDescription", "channels", [](Ctx& x) { callWrapped<&port_channels>(x); },
                  SupportStatus::Stub, "Channel descriptions are not implemented; always returns nil");
    {
        const uint32_t cell = p.defineDataBlock("_AVAudioSessionPortBuiltInSpeaker", 4);   // the constant's value is "Speaker"
        p.mem().write<uint32_t>(cell, Foundation::constString(p, "Speaker"));
    }
    for (const char* n : {"AVAudioSessionCategoryAmbient", "AVAudioSessionCategorySoloAmbient", "AVAudioSessionCategoryPlayback",
                          "AVAudioSessionCategoryRecord", "AVAudioSessionCategoryPlayAndRecord", "AVAudioSessionModeDefault",
                          "AVAudioSessionCategoryMultiRoute", "AVAudioSessionCategoryAudioProcessing", "AVAudioSessionModeVoiceChat",
                          "AVAudioSessionModeVideoChat", "AVAudioSessionModeGameChat", "AVAudioSessionModeVideoRecording",
                          "AVAudioSessionModeMeasurement", "AVAudioSessionModeMoviePlayback", "AVAudioSessionModeSpokenAudio",
                          "AVAudioSessionInterruptionNotification", "AVAudioSessionRouteChangeNotification"}) {
        const uint32_t cell = p.defineDataBlock(std::string("_") + n, 4);
        p.mem().write<uint32_t>(cell, Foundation::constString(p, n));
    }

    // AVAudioPlayer
    ObjC::ClassBuilder ap = r.defineClass("AVAudioPlayer", "NSObject");
    ap.m<&ap_initURL>("initWithContentsOfURL:error:").m<&ap_initData>("initWithData:error:").m<&ap_play>("play", "c@:")
      .m<&ap_playAt>("playAtTime:", "c@:d").m<&ap_pause>("pause", "v@:").m<&ap_stop>("stop", "v@:").m<&ap_prepare>("prepareToPlay", "c@:")
      .m<&ap_isPlaying>("isPlaying", "c@:").m<&ap_volume>("volume", "f@:").m<&ap_setVolume>("setVolume:", "v@:f")
      .m<&ap_pan>("pan", "f@:").m<&ap_setPan>("setPan:", "v@:f").m<&ap_loops>("numberOfLoops", "i@:").m<&ap_setLoops>("setNumberOfLoops:", "v@:i")
      .m<&ap_time>("currentTime", "d@:").m<&ap_setTime>("setCurrentTime:", "v@:d").m<&ap_duration>("duration", "d@:")
      .m<&ap_delegate>("delegate").m<&ap_setDelegate>("setDelegate:", "v@:@").m<&ap_url>("url").m<&ap_data>("data")
      .m<&ap_setMetering>("setMeteringEnabled:", "v@:c").m<&ap_isMetering>("isMeteringEnabled", "c@:")
      .m<&ap_ignoreBool>("setEnableRate:", "v@:c").m<&ap_setRate>("setRate:", "v@:f").m<&ap_rate>("rate", "f@:")
      .m<&ap_updateMeters>("updateMeters", "v@:").m<&ap_power>("averagePowerForChannel:", "f@:I").m<&ap_power>("peakPowerForChannel:", "f@:I")
      .m<&ap_channels>("numberOfChannels", "I@:").m<&ap_dealloc>("dealloc", "v@:");


    // GameController
    ObjC::ClassBuilder gcc = r.defineClass("GCController", "NSObject");
    gcc.cm<&sk_empty>("controllers", "@@:")
       .classMethod("startWirelessControllerDiscoveryWithCompletionHandler:", [](Ctx& x) {
           const id block = x.cpu.r[2];
           if (block) {
               const uint32_t copied = ObjC::blockCopy(x, block);
               Process* proc = &x.proc;
               Foundation::mainRunLoop(x.proc).addTimer(0.01, 0, false, [proc, copied](CPU::Cpu& c) {
                   Ctx cx{*proc, c, proc->mem()};
                   ObjC::callBlock(cx, copied);
                   ObjC::blockRelease(cx, copied);
               });
           }
       }, "v@:@?")
       .cm<&sk_noop>("stopWirelessControllerDiscovery", "v@:")
       .m<&sk_zero_id>("controllerPausedHandler", "@?@:")
       .m<&sk_ignoreObj>("setControllerPausedHandler:", "v@:@?")
       .m<&sk_zero_c>("isAttachedToDevice", "c@:")
       .m<&sk_zero_id>("gamepad", "@@:")
       .m<&sk_zero_id>("extendedGamepad", "@@:");


    // GameKit: see GameKit.cpp

    // StoreKit
    ObjC::ClassBuilder skq = r.defineClass("SKPaymentQueue", "NSObject");
    skq.cm<&sk_canPay>("canMakePayments", "c@:").cm<&sk_queue>("defaultQueue");
    skq.m<&sk_ignoreObj>("addTransactionObserver:", "v@:@").m<&sk_ignoreObj>("removeTransactionObserver:", "v@:@")
       .m<&sk_ignoreObj>("addPayment:", "v@:@").m<&sk_ignoreObj>("finishTransaction:", "v@:@")
       .m<&sk_noop>("restoreCompletedTransactions", "v@:").m<&sk_empty>("transactions");
    ObjC::ClassBuilder skpr = r.defineClass("SKProductsRequest", "NSObject");
    skpr.m<&skpr_initWithIds>("initWithProductIdentifiers:").m<&skpr_delegate>("delegate").m<&skpr_setDelegate>("setDelegate:", "v@:@")
        .m<&skpr_start>("start", "v@:").m<&skpr_cancel>("cancel", "v@:").m<&skpr_dealloc>("dealloc", "v@:");
    ObjC::ClassBuilder skresp = r.defineClass("SKProductsResponse", "NSObject");
    skresp.m<&skresp_products>("products").m<&skresp_invalid>("invalidProductIdentifiers");
    ObjC::ClassBuilder skprod = r.defineClass("SKProduct", "NSObject");
    skprod.m<&sk_ignoreObj>("setLocalizedTitle:", "v@:@").m<&sk_ignoreObj>("setPrice:", "v@:@").m<&sk_ignoreObj>("setPriceLocale:", "v@:@")
          .m<&sk_zero_id>("localizedTitle", "@@:").m<&sk_zero_id>("price", "@@:").m<&sk_zero_id>("priceLocale", "@@:").m<&sk_zero_id>("productIdentifier", "@@:");

    ObjC::ClassBuilder skpay = r.defineClass("SKPayment", "NSObject");
    skpay.cm<&sk_paymentWithId>("paymentWithProductIdentifier:", "@@:@")
         .m<&sk_paymentQuantity>("quantity", "i@:").m<&sk_paymentId>("productIdentifier", "@@:")
         .m<&sk_paymentDealloc>("dealloc", "v@:");

    r.defineClass("SKMutablePayment", "SKPayment").m<&sk_setPaymentQuantity>("setQuantity:", "v@:i");

    ObjC::ClassBuilder sktrans = r.defineClass("SKPaymentTransaction", "NSObject");
    sktrans.m<&sk_zero_id>("transactionIdentifier", "@@:").m<&sk_zero_id>("transactionDate", "@@:")
           .m<&sk_zero_id>("transactionReceipt", "@@:").m<&sk_zero_id>("originalTransaction", "@@:")
           .m<&sk_zero_id>("payment", "@@:").m<&sk_zero_id>("error", "@@:")
           .m<&sk_zero_i>("transactionState", "i@:");


    // MessageUI
    for (const char* n : {"MFMailComposeViewController", "MFMessageComposeViewController"}) {
        ObjC::ClassBuilder mf = r.defineClass(n, "UIViewController");
        mf.cm<&mf_no>(std::string(n) == "MFMailComposeViewController" ? "canSendMail" : "canSendText", "c@:");
    }

    // CoreMedia CMTime & AVFoundation Video Player (AVAsset, AVURLAsset, AVPlayerItem, AVPlayer, AVPlayerLayer)
    auto writeCMTime = [](Ctx& x, GuestPtr out, int64_t val, int32_t scale, uint32_t flags = 1) {
        if (!out) return;
        x.mem.write<int64_t>(out + 0, val);
        x.mem.write<int32_t>(out + 8, scale);
        x.mem.write<uint32_t>(out + 12, flags);
        x.mem.write<int64_t>(out + 16, 0);
    };
    p.defineFunction("_CMTimeGetSeconds", [](Ctx& x) {
        const int64_t val = int64_t(uint64_t(x.cpu.r[0]) | (uint64_t(x.cpu.r[1]) << 32));
        const int32_t scale = int32_t(x.cpu.r[2]);
        const uint32_t flags = x.cpu.r[3];
        const double sec = (scale > 0 && (flags & 1)) ? (double(val) / double(scale)) : 0.0;
        uint64_t bits;
        std::memcpy(&bits, &sec, 8);
        x.cpu.r[0] = uint32_t(bits);
        x.cpu.r[1] = uint32_t(bits >> 32);
    });
    p.defineFunction("_CMTimeMake", [writeCMTime](Ctx& x) {
        const GuestPtr sret = x.cpu.r[0];
        const int64_t val = int64_t(uint64_t(x.cpu.r[1]) | (uint64_t(x.cpu.r[2]) << 32));
        const int32_t scale = int32_t(x.cpu.r[3]);
        writeCMTime(x, sret, val, scale > 0 ? scale : 1, 1);
    });
    p.defineFunction("_CMTimeMakeWithSeconds", [writeCMTime](Ctx& x) {
        const GuestPtr sret = x.cpu.r[0];
        const uint64_t bits = uint64_t(x.cpu.r[1]) | (uint64_t(x.cpu.r[2]) << 32);
        double sec;
        std::memcpy(&sec, &bits, 8);
        const int32_t scale = std::max<int32_t>(1, int32_t(x.cpu.r[3]));
        writeCMTime(x, sret, int64_t(sec * double(scale)), scale, 1);
    });
    p.defineFunction("_CMTimeCompare", [](Ctx& x) { x.cpu.r[0] = 0; });
    auto defCMTimeConst = [&](const char* name, int64_t val, int32_t scale, uint32_t flags) {
        const uint32_t addr = p.defineDataBlock(name, 24);
        p.mem().write<int64_t>(addr + 0, val);
        p.mem().write<int32_t>(addr + 8, scale);
        p.mem().write<uint32_t>(addr + 12, flags);
        p.mem().write<int64_t>(addr + 16, 0);
    };
    defCMTimeConst("_kCMTimeZero", 0, 1, 1);
    defCMTimeConst("_kCMTimeInvalid", 0, 0, 0);
    defCMTimeConst("_kCMTimePositiveInfinity", 0, 0, 5);
    defCMTimeConst("_kCMTimeNegativeInfinity", 0, 0, 9);
    defCMTimeConst("_kCMTimeIndefinite", 0, 0, 17);
    registerCoreMediaTime(p);

    struct AVAssetData : ObjC::HostObject { id url = 0; };
    ObjC::ClassBuilder avAsset = r.defineClass("AVAsset", "NSObject");
    avAsset.classMethod("assetWithURL:", [](Ctx& x) {
        const id inst = rt(x).createInstance(rt(x).getClass("AVURLAsset"));
        rt(x).host<AVAssetData>(inst).url = x.cpu.r[2] ? rt(x).retain(x.cpu, x.cpu.r[2]) : 0;
        x.cpu.r[0] = autoreleased(x, inst);
    }, "@@:@");
    avAsset.method("duration", [writeCMTime](Ctx& x) { writeCMTime(x, x.cpu.r[0], 0, 600, 1); }, "{?=qiIq}@:");
    avAsset.method("tracks", [](Ctx& x) { x.cpu.r[0] = Foundation::makeArray(x, {}); }, "@@:");
    avAsset.method("tracksWithMediaType:", [](Ctx& x) { x.cpu.r[0] = Foundation::makeArray(x, {}); }, "@@:@");
    supportMethod(p, avAsset, "AVAsset", "isPlayable", [](Ctx& x) { x.cpu.r[0] = 1; },
        SupportStatus::Stub, "Always reports playable without checking media or codec support", "c@:");
    avAsset.method("statusOfValueForKey:error:", [](Ctx& x) {
        const GuestPtr errOut = x.cpu.r[3];
        if (errOut) x.mem.write<uint32_t>(errOut, 0);
        x.cpu.r[0] = 2; // AVKeyValueStatusLoaded
    }, "i@:@^@");
    avAsset.method("loadValuesAsynchronouslyForKeys:completionHandler:", [](Ctx& x) {
        const uint32_t handler = x.cpu.r[3];
        if (!handler) return;
        const uint32_t block = ObjC::blockCopy(x, handler);
        Process* proc = &x.proc;
        Foundation::mainRunLoop(x.proc).post([proc, block](CPU::Cpu& c) {
            Ctx cx{*proc, c, proc->mem()};
            ObjC::callBlock(cx, block, {});
            ObjC::blockRelease(cx, block);
        });
    }, "v@:@@?");
    avAsset.method("cancelLoading", [](Ctx&) {}, "v@:");

    ObjC::ClassBuilder avUrlAsset = r.defineClass("AVURLAsset", "AVAsset");
    avUrlAsset.classMethod("URLAssetWithURL:options:", [](Ctx& x) {
        const id inst = rt(x).createInstance(x.cpu.r[0]);
        rt(x).host<AVAssetData>(inst).url = x.cpu.r[2] ? rt(x).retain(x.cpu, x.cpu.r[2]) : 0;
        x.cpu.r[0] = autoreleased(x, inst);
    }, "@@:@@");
    avUrlAsset.method("initWithURL:options:", [](Ctx& x) {
        const id self = x.cpu.r[0];
        rt(x).host<AVAssetData>(self).url = x.cpu.r[2] ? rt(x).retain(x.cpu, x.cpu.r[2]) : 0;
        x.cpu.r[0] = self;
    }, "@@:@@");
    avUrlAsset.method("URL", [](Ctx& x) {
        auto* d = rt(x).hostIf<AVAssetData>(x.cpu.r[0]);
        x.cpu.r[0] = d ? d->url : 0;
    }, "@@:");

    struct ItemStatusObserver {
        id observer = 0;
        uint32_t options = 0, context = 0;
        std::atomic<bool> active{true};
    };
    struct AVPlayerItemData : ObjC::HostObject {
        id asset = 0;
        int32_t status = 0; // AVPlayerItemStatusUnknown until associated/prepared
        bool preparing = false;
        std::mutex mu;
        std::vector<std::shared_ptr<ItemStatusObserver>> observers;
    };
    auto itemStatusNote = [](Ctx& x, id item, const std::shared_ptr<ItemStatusObserver>& o,
                             int32_t old, int32_t value, bool initial, bool prior) {
        if (!o->active) return;
        std::vector<std::pair<id,id>> fields{{makeString(x,"kind"),Foundation::makeNumberInt(x,1)}};
        if (prior) fields.emplace_back(makeString(x,"notificationIsPrior"),Foundation::makeBool(x,true));
        if (!initial && (o->options & 2)) fields.emplace_back(makeString(x,"old"),Foundation::makeNumberInt(x,old));
        if (!prior && (o->options & 1)) fields.emplace_back(makeString(x,"new"),Foundation::makeNumberInt(x,value));
        rt(x).send(x.cpu,o->observer,"observeValueForKeyPath:ofObject:change:context:",
                   {Foundation::constString(x.proc,"status"),item,Foundation::makeDict(x,fields),o->context});
    };
    auto prepareItem = [itemStatusNote](Ctx& x, id item) {
        auto* data = rt(x).hostIf<AVPlayerItemData>(item);
        if (!data) return;
        {
            std::lock_guard<std::mutex> lock(data->mu);
            if (data->preparing || data->status != 0) return;
            data->preparing = true;
        }
        x.proc.reportMissing("AVPlayerItem media decoding (items are marked ReadyToPlay without decoding their media)");
        rt(x).retain(x.cpu,item);
        Process* process = &x.proc;
        // Publish after player construction/current-item assignment returns.
        // An Initial KVO callback must not start a not-yet-created player.
        Foundation::mainRunLoop(x.proc).post([process,item,itemStatusNote](CPU::Cpu& cpu) {
            Ctx cx{*process,cpu,process->mem()};
            try {
                auto& data = rt(cx).host<AVPlayerItemData>(item);
                std::vector<std::shared_ptr<ItemStatusObserver>> observers;
                { std::lock_guard<std::mutex> lock(data.mu); observers = data.observers; }
                for (auto& o : observers) if (o->options & 8) itemStatusNote(cx,item,o,0,1,false,true);
                {
                    std::lock_guard<std::mutex> lock(data.mu);
                    data.status = 1; // AVPlayerItemStatusReadyToPlay
                    observers = data.observers;
                }
                for (auto& o : observers) itemStatusNote(cx,item,o,0,1,false,false);
            } catch (...) { rt(cx).release(cpu,item); throw; }
            rt(cx).release(cpu,item);
        });
    };
    ObjC::ClassBuilder avItem = r.defineClass("AVPlayerItem", "NSObject");
    avItem.classMethod("playerItemWithAsset:", [](Ctx& x) {
        const id inst = rt(x).createInstance(x.cpu.r[0]);
        rt(x).host<AVPlayerItemData>(inst).asset = x.cpu.r[2] ? rt(x).retain(x.cpu, x.cpu.r[2]) : 0;
        x.cpu.r[0] = autoreleased(x, inst);
    }, "@@:@");
    avItem.classMethod("playerItemWithURL:", [](Ctx& x) {
        const id asset = id(rt(x).send(x.cpu, rt(x).getClass("AVURLAsset"), "URLAssetWithURL:options:", {x.cpu.r[2], 0}));
        const id inst = rt(x).createInstance(x.cpu.r[0]);
        rt(x).host<AVPlayerItemData>(inst).asset = asset ? rt(x).retain(x.cpu, asset) : 0;
        x.cpu.r[0] = autoreleased(x, inst);
    }, "@@:@");
    avItem.method("initWithAsset:", [](Ctx& x) {
        const id self = x.cpu.r[0];
        rt(x).host<AVPlayerItemData>(self).asset = x.cpu.r[2] ? rt(x).retain(x.cpu, x.cpu.r[2]) : 0;
        x.cpu.r[0] = self;
    }, "@@:@");
    avItem.method("initWithURL:", [](Ctx& x) {
        const id self = x.cpu.r[0];
        const id asset = id(rt(x).send(x.cpu, rt(x).getClass("AVURLAsset"), "URLAssetWithURL:options:", {x.cpu.r[2], 0}));
        rt(x).host<AVPlayerItemData>(self).asset = asset ? rt(x).retain(x.cpu, asset) : 0;
        x.cpu.r[0] = self;
    }, "@@:@");
    avItem.method("asset", [](Ctx& x) {
        auto* d = rt(x).hostIf<AVPlayerItemData>(x.cpu.r[0]);
        x.cpu.r[0] = d ? d->asset : 0;
    }, "@@:");
    avItem.method("status", [](Ctx& x) {
        auto& d = rt(x).host<AVPlayerItemData>(x.cpu.r[0]);
        std::lock_guard<std::mutex> lock(d.mu);
        x.cpu.r[0] = uint32_t(d.status);
    }, "i@:");
    avItem.method("addObserver:forKeyPath:options:context:", [itemStatusNote](Ctx& x) {
        const id self = x.cpu.r[0]; const SEL selector = x.cpu.r[1];
        ArgReader args(x.cpu,x.mem,2);
        const id observer = args.word(), key = args.word();
        const uint32_t options = args.word(), context = args.word();
        if (utf8(x,key) != "status") {
            rt(x).sendSuper(x.cpu,self,rt(x).nsObject,selector,{observer,key,options,context}); return;
        }
        if (!observer) return;
        auto o = std::make_shared<ItemStatusObserver>();
        o->observer = observer; o->options = options; o->context = context;
        int32_t value;
        auto& d = rt(x).host<AVPlayerItemData>(self);
        { std::lock_guard<std::mutex> lock(d.mu); d.observers.push_back(o); value = d.status; }
        if (options & 4) itemStatusNote(x,self,o,value,value,true,false);
    }, "v@:@@I^v");
    auto removeItemObserver = [](Ctx& x, bool hasContext) {
        const id self = x.cpu.r[0]; const SEL selector = x.cpu.r[1];
        ArgReader args(x.cpu,x.mem,2);
        const id observer = args.word(), key = args.word();
        const uint32_t context = hasContext ? args.word() : 0;
        if (utf8(x,key) != "status") {
            if (hasContext) rt(x).sendSuper(x.cpu,self,rt(x).nsObject,selector,{observer,key,context});
            else rt(x).sendSuper(x.cpu,self,rt(x).nsObject,selector,{observer,key});
            return;
        }
        auto& d = rt(x).host<AVPlayerItemData>(self);
        std::lock_guard<std::mutex> lock(d.mu);
        std::erase_if(d.observers,[&](const auto& o) {
            if (o->observer != observer || (hasContext && o->context != context)) return false;
            o->active = false; return true;
        });
    };
    avItem.method("removeObserver:forKeyPath:",[removeItemObserver](Ctx& x) { removeItemObserver(x,false); },"v@:@@");
    avItem.method("removeObserver:forKeyPath:context:",[removeItemObserver](Ctx& x) { removeItemObserver(x,true); },"v@:@@^v");
    avItem.method("error", [](Ctx& x) { x.cpu.r[0] = 0; }, "@@:");
    avItem.method("duration", [writeCMTime](Ctx& x) { writeCMTime(x, x.cpu.r[0], 0, 600, 1); }, "{?=qiIq}@:");
    avItem.method("currentTime", [writeCMTime](Ctx& x) { writeCMTime(x, x.cpu.r[0], 0, 600, 1); }, "{?=qiIq}@:");
    avItem.method("tracks", [](Ctx& x) { x.cpu.r[0] = Foundation::makeArray(x, {}); }, "@@:");
    avItem.method("presentationSize", [](Ctx& x) {
        const GuestPtr sret = x.cpu.r[0];
        x.mem.write<float>(sret + 0, 0.0f);
        x.mem.write<float>(sret + 4, 0.0f);
    }, "{CGSize=ff}@:");
    avItem.method("seekToTime:", [](Ctx&) {}, "v@:{?=qiIq}");
    avItem.method("seekToTime:completionHandler:", [](Ctx& x) {
        const uint32_t sp = x.cpu.r[13];
        const uint32_t handler = x.mem.read<uint32_t>(sp + 16);
        if (handler) ObjC::callBlock(x, handler, {1});
    }, "v@:{?=qiIq}@?");

    struct AVPlayerData : ObjC::HostObject {
        id currentItem = 0;
        float rate = 0.0f, volume = 1.0f;
        int32_t actionAtItemEnd = 0;
        bool muted = false;
        uint64_t hostMovie = 0;   // the host is playing this player's video file
    };
    auto notifyFinish = [](Ctx& x, id self) {
        auto* d = rt(x).hostIf<AVPlayerData>(self);
        if (!d || !d->currentItem) return;
        const id item = rt(x).retain(x.cpu, d->currentItem);
        Process* proc = &x.proc;
        Foundation::mainRunLoop(x.proc).addTimer(0.05, 0, false, [proc, item](CPU::Cpu& c) {
            Ctx cx{*proc, c, proc->mem()};
            Foundation::postNotification(cx, "AVPlayerItemDidPlayToEndTimeNotification", item);
            rt(cx).release(c, item);
        });
    };
    ObjC::ClassBuilder avPlayer = r.defineClass("AVPlayer", "NSObject");
    avPlayer.classMethod("playerWithPlayerItem:", [prepareItem](Ctx& x) {
        const id inst = rt(x).createInstance(x.cpu.r[0]);
        rt(x).host<AVPlayerData>(inst).currentItem = x.cpu.r[2] ? rt(x).retain(x.cpu, x.cpu.r[2]) : 0;
        prepareItem(x,rt(x).host<AVPlayerData>(inst).currentItem);
        x.cpu.r[0] = autoreleased(x, inst);
    }, "@@:@");
    avPlayer.classMethod("playerWithURL:", [prepareItem](Ctx& x) {
        const id item = id(rt(x).send(x.cpu, rt(x).getClass("AVPlayerItem"), "playerItemWithURL:", {x.cpu.r[2]}));
        const id inst = rt(x).createInstance(x.cpu.r[0]);
        rt(x).host<AVPlayerData>(inst).currentItem = item ? rt(x).retain(x.cpu, item) : 0;
        prepareItem(x,item);
        x.cpu.r[0] = autoreleased(x, inst);
    }, "@@:@");
    avPlayer.method("initWithPlayerItem:", [prepareItem](Ctx& x) {
        const id self = x.cpu.r[0];
        rt(x).host<AVPlayerData>(self).currentItem = x.cpu.r[2] ? rt(x).retain(x.cpu, x.cpu.r[2]) : 0;
        prepareItem(x,rt(x).host<AVPlayerData>(self).currentItem);
        x.cpu.r[0] = self;
    }, "@@:@");
    avPlayer.method("initWithURL:", [prepareItem](Ctx& x) {
        const id self = x.cpu.r[0];
        const id item = id(rt(x).send(x.cpu, rt(x).getClass("AVPlayerItem"), "playerItemWithURL:", {x.cpu.r[2]}));
        rt(x).host<AVPlayerData>(self).currentItem = item ? rt(x).retain(x.cpu, item) : 0;
        prepareItem(x,item);
        x.cpu.r[0] = self;
    }, "@@:@");
    avPlayer.method("currentItem", [](Ctx& x) {
        auto* d = rt(x).hostIf<AVPlayerData>(x.cpu.r[0]);
        x.cpu.r[0] = d ? d->currentItem : 0;
    }, "@@:");
    avPlayer.method("replaceCurrentItemWithPlayerItem:", [prepareItem](Ctx& x) {
        const id player = x.cpu.r[0], nextItem = x.cpu.r[2];
        // The video the host is playing belongs to the item being replaced.
        if (const uint64_t movie = rt(x).host<AVPlayerData>(player).hostMovie) UIKit::stopHostMovie(x, movie);
        auto& d = rt(x).host<AVPlayerData>(player);
        const id next = nextItem ? rt(x).retain(x.cpu, nextItem) : 0;
        if (d.currentItem) rt(x).release(x.cpu, d.currentItem);
        d.currentItem = next;
        prepareItem(x,next);
    }, "v@:@");
    avPlayer.method("play", [notifyFinish](Ctx& x) {
        const id self = x.cpu.r[0];
        auto& d = rt(x).host<AVPlayerData>(self);
        d.rate = 1.0f;
        if (d.hostMovie) return;   // already playing on the host
        // A video file is played by the host, and the item ends when the host says so.
        std::string hostPath;
        const id asset = d.currentItem ? id(rt(x).send(x.cpu, d.currentItem, "asset")) : 0;
        const id url = asset && rt(x).respondsTo(asset, rt(x).sel("URL")) ? id(rt(x).send(x.cpu, asset, "URL")) : 0;
        if (UIKit::hostMovieFile(x, url, hostPath)) {
            const id item = rt(x).retain(x.cpu, d.currentItem);
            rt(x).retain(x.cpu, self);
            const uint64_t movie = UIKit::startHostMovie(x, hostPath, [self, item](Ctx& cx, bool finished) {
                if (auto* pd = rt(cx).hostIf<AVPlayerData>(self)) { pd->hostMovie = 0; if (finished) pd->rate = 0.0f; }
                if (finished) Foundation::postNotification(cx, "AVPlayerItemDidPlayToEndTimeNotification", item);
                rt(cx).release(cx.cpu, item);
                rt(cx).release(cx.cpu, self);
            });
            if (movie) { rt(x).host<AVPlayerData>(self).hostMovie = movie; return; }
            rt(x).release(x.cpu, item);
            rt(x).release(x.cpu, self);
        }
        notifyFinish(x, self);
    }, "v@:");
    avPlayer.method("pause", [](Ctx& x) { rt(x).host<AVPlayerData>(x.cpu.r[0]).rate = 0.0f; }, "v@:");
    avPlayer.method("rate", [](Ctx& x) {
        float v = rt(x).host<AVPlayerData>(x.cpu.r[0]).rate;
        uint32_t bits; std::memcpy(&bits, &v, 4);
        x.cpu.r[0] = bits;
    }, "f@:");
    avPlayer.method("setRate:", [notifyFinish](Ctx& x) {
        const id self = x.cpu.r[0];
        float v; std::memcpy(&v, &x.cpu.r[2], 4);
        rt(x).host<AVPlayerData>(self).rate = v;
        if (v > 0.0f) notifyFinish(x, self);
    }, "v@:f");
    avPlayer.method("status", [](Ctx& x) { x.cpu.r[0] = 1; /* AVPlayerStatusReadyToPlay */ }, "i@:");
    avPlayer.method("error", [](Ctx& x) { x.cpu.r[0] = 0; }, "@@:");
    avPlayer.method("actionAtItemEnd", [](Ctx& x) { x.cpu.r[0] = uint32_t(rt(x).host<AVPlayerData>(x.cpu.r[0]).actionAtItemEnd); }, "i@:");
    avPlayer.method("setActionAtItemEnd:", [](Ctx& x) { rt(x).host<AVPlayerData>(x.cpu.r[0]).actionAtItemEnd = int32_t(x.cpu.r[2]); }, "v@:i");
    avPlayer.method("isMuted", [](Ctx& x) { x.cpu.r[0] = rt(x).host<AVPlayerData>(x.cpu.r[0]).muted ? 1 : 0; }, "c@:");
    avPlayer.method("setMuted:", [](Ctx& x) { rt(x).host<AVPlayerData>(x.cpu.r[0]).muted = (x.cpu.r[2] & 0xFF) != 0; }, "v@:c");
    avPlayer.method("volume", [](Ctx& x) {
        float v = rt(x).host<AVPlayerData>(x.cpu.r[0]).volume;
        uint32_t bits; std::memcpy(&bits, &v, 4);
        x.cpu.r[0] = bits;
    }, "f@:");
    avPlayer.method("setVolume:", [](Ctx& x) {
        float v; std::memcpy(&v, &x.cpu.r[2], 4);
        rt(x).host<AVPlayerData>(x.cpu.r[0]).volume = v;
    }, "v@:f");
    avPlayer.method("allowsExternalPlayback", [](Ctx& x) { x.cpu.r[0] = 0; }, "c@:");
    avPlayer.method("setAllowsExternalPlayback:", [](Ctx&) {}, "v@:c");
    avPlayer.method("allowsAirPlayVideo", [](Ctx& x) { x.cpu.r[0] = 0; }, "c@:");
    avPlayer.method("setAllowsAirPlayVideo:", [](Ctx&) {}, "v@:c");
    avPlayer.method("currentTime", [writeCMTime](Ctx& x) { writeCMTime(x, x.cpu.r[0], 0, 600, 1); }, "{?=qiIq}@:");
    avPlayer.method("seekToTime:", [](Ctx&) {}, "v@:{?=qiIq}");
    avPlayer.method("seekToTime:toleranceBefore:toleranceAfter:", [](Ctx&) {}, "v@:{?=qiIq}{?=qiIq}{?=qiIq}");
    avPlayer.method("addPeriodicTimeObserverForInterval:queue:usingBlock:", [](Ctx& x) { x.cpu.r[0] = rt(x).createInstance(rt(x).nsObject); }, "@@:{?=qiIq}@@?");
    avPlayer.method("removeTimeObserver:", [](Ctx&) {}, "v@:@");

    ObjC::ClassBuilder avLayer = r.defineClass("AVPlayerLayer", "CALayer");
    avLayer.classMethod("playerLayerWithPlayer:", [](Ctx& x) {
        const id inst = id(rt(x).send(x.cpu, id(rt(x).send(x.cpu, x.cpu.r[0], rt(x).selAlloc)), rt(x).selInit));
        if (x.cpu.r[2]) rt(x).setAssociated(x.cpu, inst, 0xA701, x.cpu.r[2], 1);
        x.cpu.r[0] = autoreleased(x, inst);
    }, "@@:@");
    avLayer.method("player", [](Ctx& x) { x.cpu.r[0] = rt(x).getAssociated(x.cpu.r[0], 0xA701); }, "@@:");
    avLayer.method("setPlayer:", [](Ctx& x) { rt(x).setAssociated(x.cpu, x.cpu.r[0], 0xA701, x.cpu.r[2], 1); }, "v@:@");
    avLayer.method("videoGravity", [](Ctx& x) {
        const id g = rt(x).getAssociated(x.cpu.r[0], 0xA702);
        x.cpu.r[0] = g ? g : Foundation::constString(x.proc, "AVLayerVideoGravityResizeAspect");
    }, "@@:");
    avLayer.method("setVideoGravity:", [](Ctx& x) { rt(x).setAssociated(x.cpu, x.cpu.r[0], 0xA702, x.cpu.r[2], 3); }, "v@:@");
    avLayer.method("isReadyForDisplay", [](Ctx& x) { x.cpu.r[0] = 1; }, "c@:");

    for (const char* n : {"AVPlayerItemDidPlayToEndTimeNotification", "AVPlayerItemFailedToPlayToEndTimeNotification",
                          "AVPlayerItemTimeJumpedNotification", "AVPlayerItemPlaybackStalledNotification",
                          "AVLayerVideoGravityResizeAspect", "AVLayerVideoGravityResizeAspectFill", "AVLayerVideoGravityResize",
                          "AVMediaTypeVideo", "AVMediaTypeAudio", "AVMediaTypeText", "AVURLAssetPreferPreciseDurationAndTimingKey"}) {
        const uint32_t cell = p.defineDataBlock(std::string("_") + n, 4);
        p.mem().write<uint32_t>(cell, Foundation::constString(p, n));
    }
}

} // namespace Hydrogen::Runtime::UIKit
