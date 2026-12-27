// HydrogenVM — session recording and replay.
//
// A recording captures what made one play session differ from another: the seed every random source
// in the runtime draws from, the wall-clock time the session started, the player's input
// (touches, tilt, leaving and returning to the app, slow motion and fast forward), plus (HVMREC 2) timer/clock reads, file reads
// (path, offset, length, hash; bytes only for files outside the bundle), non-session RNG seeds,
// network answers when "Allow internet" is on, thread scheduling points at locks/waits, and
// frame/call-ring checkpoints for divergence detection.
//
// Replay starts the game with the same seed and the same apparent date, feeds input and recorded
// nondeterministic events back, enforces thread lock/wait ordering where possible, and reports the
// first frame that diverges from the recording.
//
// File format (text, one record per line, backward-compatible with HVMREC 1):
//   HVMREC 2 seed=<hex64> wall=<ns since epoch> app=<bundle id>
//   <ms> <swaps>/<hooks> touch <phase> <x> <y> <finger>
//   <ms> <swaps>/<hooks> accel <x> <y> <z>
//   <ms> <swaps>/<hooks> background | foreground
//   <ms> <swaps>/<hooks> speed <times>
//   <ms> <swaps>/<hooks> clock <kind> <valueNs>
//   <ms> <swaps>/<hooks> fileread <seq> <offset> <length> <hashHex64> <inBundle> <escapedPath> [hexBytes]
//   <ms> <swaps>/<hooks> rngseed <fn> <seedHex64>
//   <ms> <swaps>/<hooks> net <seq> <length> <hashHex64> [hexBytes]
//   <ms> <swaps>/<hooks> sched <seq> <tid> <op> <addrHex>
//   <ms> <swaps>/<hooks> checkpoint <frame> <frameHashHex64> <callRingTotal> <callRingHashHex64>
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace Hydrogen::Runtime {

struct SessionEvent {
    uint64_t ms = 0;
    uint64_t swaps = 0;   // frames the game had handed over (GL presents)
    uint64_t hooks = 0;   // main run-loop frame ticks (UIKit games that don't use GL)
    enum class Kind {
        Touch,
        Accel,
        Background,
        Foreground,
        Speed,          // slow motion or fast forward, in x
        Number,         // the player changed one of the game's numbers to x, or put it back (phase 1). Not where, or what it was
        ClockRead,
        FileRead,
        RngSeed,
        NetAnswer,
        SchedPoint,
        Checkpoint,
        Other,          // from a newer HydrogenVM: this one doesn't know what it is
    } kind = Kind::Touch;
    int phase = 0;
    uint32_t finger = 0;
    float x = 0, y = 0, z = 0;

    // HVMREC 2 fields
    uint64_t seq = 0;
    uint64_t value = 0;       // clock valueNs, rng seed, or checkpoint frameHash
    uint64_t aux = 0;         // sched addr, checkpoint callRingHash, or file offset
    uint64_t aux2 = 0;        // file/net length, checkpoint frame, or checkpoint callRingTotal
    uint64_t hash = 0;        // file/net FNV-1a 64-bit hash
    uint32_t tid = 0;         // thread id for sched
    bool inBundle = false;    // file read inside app bundle (bytes omitted)
    std::string label;        // clock kind, rng fn, sched op, or escaped file path
    std::vector<uint8_t> bytes; // external file read bytes or network answer bytes

    static SessionEvent input(Kind k, int phase = 0, uint32_t finger = 0, float x = 0, float y = 0, float z = 0) {
        SessionEvent e;
        e.kind = k; e.phase = phase; e.finger = finger; e.x = x; e.y = y; e.z = z;
        return e;
    }

    static bool isInputKind(Kind k) {
        return k == Kind::Touch || k == Kind::Accel || k == Kind::Background || k == Kind::Foreground || k == Kind::Speed || k == Kind::Number;
    }
};

struct DivergenceInfo {
    uint64_t frame = 0;
    uint64_t recordedFrameHash = 0;
    uint64_t replayFrameHash = 0;
    uint64_t recordedCallTotal = 0;
    uint64_t replayCallTotal = 0;
    uint64_t recordedCallHash = 0;
    uint64_t replayCallHash = 0;
};

// The wall-clock time the guest sees, ns since 1970: the host's, shifted while a replay runs so the game sees the
// recorded date, or to the date the player chose, and as far ahead or behind as slow motion and fast forward got it
// (GuestClock.hpp). For code with no Process at hand; one process has its own date at a time.
int64_t guestWallNowNs();
// How far the guest's date is from the host's, and setting it ("Time machine", ProcessConfig::clockShiftSeconds).
int64_t guestWallShiftNs();
void setGuestWallShiftNs(int64_t shift);
// How many seconds `day` is from `now` (since 1970, in this machine's time zone): "2011-12-24", at the time of day that it
// is now, or "2011-12-24T18:00". Nothing if that is no day, or one that the clock above can't show.
std::optional<int64_t> secondsToDay(const std::string& day, int64_t now);

class Session {
public:
    enum class Mode { Off, Record, Replay };

    // Recording: a fresh seed and the current time. Throws std::runtime_error if the file can't
    // be written.
    void startRecording(const std::string& path, const std::string& app, bool detailed = true, const std::string& inputPath = {});
    // Replay: reads the file (HVMREC 1 or 2). Throws std::runtime_error with a readable message on a bad file.
    void startReplay(const std::string& path);

    Mode mode() const { return mode_; }
    bool recordingDetails() const { return mode_ == Mode::Record && version_ >= 2; }
    bool replayingDetails() const { return mode_ == Mode::Replay && version_ >= 2; }
    bool detailsActive() const { return mode_ != Mode::Off && version_ >= 2; }
    int version() const { return version_; }
    // Input events (Touch, Accel, Background, Foreground) delivered by SessionReplayer.
    const std::vector<SessionEvent>& events() const { return events_; }
    const std::string& app() const { return app_; }
    // What a replay can't repeat: changed numbers, and what a newer HydrogenVM wrote down. The game may take another way after that.
    size_t leftOut() const { return leftOut_; }

    // Every random value the runtime hands the guest comes from here: a deterministic stream
    // from the session seed (a random seed when not recording or replaying).
    uint64_t entropy();
    // Wall-clock time the guest sees, in ns since 1970: the host's, shifted on replay so the
    // game sees the recorded session's date.
    int64_t wallNowNs() const;

    void note(const SessionEvent& e);   // while recording; thread-safe

    // HVMREC 2 record/replay helpers (thread-safe).
    void recordClockRead(const char* clockKind, uint64_t valueNs, uint64_t ms = 0, uint64_t swaps = 0, uint64_t hooks = 0);
    std::optional<uint64_t> replayClockRead(const char* clockKind);
    // The game's mach_absolute_time() in a replay, when its own clock here shows `ownNs`: the recording's next one. After the
    // last of them it goes on from there, as the game may hold a time that it has yet to wait for.
    uint64_t replayedTime(int64_t ownNs);
    // A time by that clock, by the game's own here. One that never comes doesn't come here either.
    int64_t ownTime(uint64_t replayedNs) const;

    void recordFileRead(const std::string& path, uint64_t offset, const void* data, size_t len, bool inBundle,
                        uint64_t ms = 0, uint64_t swaps = 0, uint64_t hooks = 0);
    // Returns recorded bytes if an outside-bundle read matches (path, offset) during replay.
    std::optional<std::vector<uint8_t>> replayFileRead(const std::string& path, uint64_t offset, size_t maxLen);

    void recordRngSeed(const char* fn, uint64_t seed, uint64_t ms = 0, uint64_t swaps = 0, uint64_t hooks = 0);
    std::optional<uint64_t> replayRngSeed(const char* fn);

    void recordNetAnswer(const void* data, size_t len, uint64_t ms = 0, uint64_t swaps = 0, uint64_t hooks = 0);
    std::optional<std::vector<uint8_t>> replayNetAnswer(size_t maxLen);

    void recordSchedPoint(uint32_t tid, const char* op, uint64_t addr, uint64_t ms = 0, uint64_t swaps = 0, uint64_t hooks = 0);
    // Enforce recorded lock/wait ordering where possible (bounded wait so diverged replays don't deadlock).
    void waitSchedTurn(uint32_t tid, const char* op, uint64_t addr);

    void recordCheckpoint(uint64_t frame, uint64_t frameHash, uint64_t callRingTotal, uint64_t callRingHash,
                          uint64_t ms = 0, uint64_t swaps = 0, uint64_t hooks = 0);
    // Returns true if matches (or no recorded checkpoint for this frame); false on first divergence.
    bool checkCheckpoint(uint64_t frame, uint64_t frameHash, uint64_t callRingTotal, uint64_t callRingHash);
    std::optional<DivergenceInfo> firstDivergence() const;
    std::string formatDivergence() const;
    size_t recordedCheckpointCount() const { return checkpointEvents_.size(); }
    size_t matchedCheckpointCount() const;

    static uint64_t fnv1a64(const void* data, size_t len);
    static std::string format(const SessionEvent& e);
    static bool parse(const std::string& line, SessionEvent& out);

private:
    Mode mode_ = Mode::Off;
    int version_ = 2;
    uint64_t seed_ = 0;
    bool seeded_ = false;
    std::atomic<uint64_t> draws_{0};
    std::atomic<uint64_t> nextSeq_{1};
    std::string app_;
    std::vector<SessionEvent> events_;
    size_t leftOut_ = 0;

    // Replay cursors
    std::vector<SessionEvent> clockEvents_;
    size_t clockCursor_ = 0;
    std::atomic<int64_t> replayClockAhead_{0};
    std::vector<SessionEvent> fileEvents_;
    size_t fileCursor_ = 0;
    std::vector<SessionEvent> rngEvents_;
    size_t rngCursor_ = 0;
    std::vector<SessionEvent> netEvents_;
    size_t netCursor_ = 0;
    size_t netOffset_ = 0;
    std::vector<SessionEvent> schedEvents_;
    size_t schedCursor_ = 0;
    std::vector<SessionEvent> checkpointEvents_;
    size_t checkpointCursor_ = 0;
    size_t matchedCheckpoints_ = 0;
    std::optional<DivergenceInfo> firstDivergence_;

    mutable std::mutex mu_;
    std::condition_variable schedCv_;
    std::FILE* out_ = nullptr;
    std::FILE* inputsOut_ = nullptr; // Optional input-only companion for public phone reports.
    void seedOnce();
public:
    ~Session();
};

} // namespace Hydrogen::Runtime
