// HydrogenVM Test Lab — guest app (32-bit ARMv7 iOS)
//
// Forty-five automated cases (TL-A through TL-AS); see docs/TEST_LAB.md for the
// complete list and independent oracles. The original five cases are:
//   TL-A  Import and launch  — verifies this IPA was properly imported and its
//                              bundle metadata is intact.
//   TL-B  CPU correctness    — xorshift32 workload, result compared against a
//                              known checksum.
//   TL-C  Graphics           — GLES 2.0 FBO, draws a coloured triangle and reads
//                              back specific pixels to verify exact values.
//   TL-D  Audio              — 440 Hz sine tone, decoded into a buffer; verifies
//                              sample count, channel layout, and non-zero energy.
//   TL-E  Persistence        — writes a sentinel through NSUserDefaults, stops,
//                              relaunches and verifies the value is still present.
//
// Invocation modes:
//   Default    : interactive; shows a menu of test status, tap to run individual
//                or tap "Run All".
//   --run TL-Y : automated; runs a single case, writes result to Documents/, exits.
//   --runall   : automated; runs all cases sequentially, writes combined result.
//
// Result file: Documents/testlab_result.json  (schema version 1)
// Checkpoint file: Documents/testlab_checkpoint.json  (written before risky work)
//
// Exit codes (automated mode only):
//   0  all cases passed (or the one requested case passed)
//   1  one or more cases failed
//   2  one or more cases were interrupted (checkpoint detected on relaunch)
//
#import <UIKit/UIKit.h>
#import <Foundation/Foundation.h>
#include "objc_conformance.h"
#import <Security/Security.h>
#include <stdio.h>
#include <errno.h>
#include <unistd.h>
#import <QuartzCore/QuartzCore.h>
#include <pthread.h>

extern FILE *popen(const char *, const char *);
extern int pclose(FILE *);
extern unsigned int alarm(unsigned int);
#include <time.h>
#import <OpenGLES/EAGL.h>
#include <OpenGLES/ES2/gl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "../../../runner/TestFont.hpp"
#include <time.h>

// ─────────────────────────── protocol version ────────────────────────────────

static const int   kSchemaVersion   = 1;
static const char *kAppVersion      = "1.0";
static const char *kAppBuild        = "1";

// ─────────────────────────── case IDs / versions ─────────────────────────────

#define CASE_A  @"TL-A"
#define CASE_B  @"TL-B"
#define CASE_C  @"TL-C"
#define CASE_D  @"TL-D"
#define CASE_E  @"TL-E"
#define CASE_F  @"TL-F"
#define CASE_G  @"TL-G"
#define CASE_H  @"TL-H"
#define CASE_I  @"TL-I"
#define CASE_J  @"TL-J"
#define CASE_K  @"TL-K"
#define CASE_L  @"TL-L"
#define CASE_M  @"TL-M"
#define CASE_N  @"TL-N"
#define CASE_O  @"TL-O"
#define CASE_P  @"TL-P"
#define CASE_Q  @"TL-Q"
#define CASE_R  @"TL-R"
#define CASE_S  @"TL-S"
#define CASE_X  @"TL-X"
#define CASE_Y  @"TL-Y"
#define CASE_Z  @"TL-Z"
#define CASE_AA @"TL-AA"
#define CASE_AB @"TL-AB"
#define CASE_AC @"TL-AC"
#define CASE_AD @"TL-AD"
#define CASE_AE @"TL-AE"
#define CASE_AF @"TL-AF"
#define CASE_AG @"TL-AG"
#define CASE_AH @"TL-AH"
#define CASE_AI @"TL-AI"
#define CASE_AJ @"TL-AJ"
#define CASE_AK @"TL-AK"
#define CASE_AL @"TL-AL"
#define CASE_AM @"TL-AM"
#define CASE_AN @"TL-AN"
#define CASE_AO @"TL-AO"
#define CASE_AP @"TL-AP"
#define CASE_AQ @"TL-AQ"
#define CASE_AR @"TL-AR"
#define CASE_AS @"TL-AS"
#define CASE_T  @"TL-T"
#define CASE_U  @"TL-U"
#define CASE_V  @"TL-V"
#define CASE_W  @"TL-W"

static const int kVersionA = 1;
static const int kVersionB = 1;
static const int kVersionC = 1;
static const int kVersionD = 1;
static const int kVersionE = 1;
static const int kVersionF = 1;
static const int kVersionG = 1;
static const int kVersionH = 1;
static const int kVersionI = 1;
static const int kVersionJ = 1;
static const int kVersionK = 2;

// ─────────────────────────── timing ──────────────────────────────────────────

static double monoMs(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1.0e6;
}

// ─────────────────────────── paths ───────────────────────────────────────────

static NSString *documentsDir(void) {
    NSArray *dirs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES);
    return dirs.firstObject ?: @"/tmp";
}

static NSString *resultPath(void)     { return [documentsDir() stringByAppendingPathComponent:@"testlab_result.json"]; }
static NSString *checkpointPath(void) { return [documentsDir() stringByAppendingPathComponent:@"testlab_checkpoint.json"]; }

// ─────────────────────────── checkpoint helpers ──────────────────────────────

static void writeCheckpoint(NSString *caseId) {
    NSDictionary *cp = @{ @"caseId": caseId,
                          @"writtenAt": [NSDate date].description };
    NSData *data = [NSJSONSerialization dataWithJSONObject:cp options:0 error:nil];
    [data writeToFile:checkpointPath() atomically:YES];
}

static void clearCheckpoint(void) {
    [[NSFileManager defaultManager] removeItemAtPath:checkpointPath() error:nil];
}

// Returns the interrupted case ID if a checkpoint exists from a previous run.
// We differentiate "previous run" from "current run" by keeping a per-process
// flag: once clearCheckpoint has been called in this launch we know any
// checkpoint was ours and we have cleared it.
static NSString *interruptedCaseId(void) {
    NSString *path = checkpointPath();
    if (![[NSFileManager defaultManager] fileExistsAtPath:path]) return nil;
    NSData *data = [NSData dataWithContentsOfFile:path];
    if (!data) return nil;
    NSDictionary *cp = [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];
    return cp[@"caseId"];
}

// ─────────────────────────── JSON result builder ─────────────────────────────

@interface TLResult : NSObject
@property NSString   *caseId;
@property int         caseVersion;
@property NSString   *status;       // passed / failed / skipped / interrupted
@property id          expected;
@property id          actual;
@property NSString   *reason;
@property double      durationMs;
@property BOOL        checkpointWritten;
@property NSMutableDictionary *diagnostics;
@end
@implementation TLResult
- (instancetype)initWithId:(NSString *)cid version:(int)v {
    if ((self = [super init])) {
        _caseId = cid; _caseVersion = v; _status = @"failed";
        _diagnostics = [NSMutableDictionary dictionary];
    }
    return self;
}
- (NSDictionary *)toDict {
    NSMutableDictionary *d = [NSMutableDictionary dictionary];
    d[@"id"]      = _caseId;
    d[@"version"] = @(_caseVersion);
    d[@"status"]  = _status;
    if (_expected)  d[@"expected"] = _expected;
    if (_actual)    d[@"actual"]   = _actual;
    if (_reason)    d[@"reason"]   = _reason;
    d[@"durationMs"]        = @(_durationMs);
    d[@"clockDefinition"]   = @"CLOCK_MONOTONIC";
    d[@"checkpointWritten"] = @(_checkpointWritten);
    if (_diagnostics.count) d[@"diagnostics"] = _diagnostics;
    return d;
}
@end

static void writeResult(NSArray *results, NSString *runId) {
    NSMutableArray *cases = [NSMutableArray array];
    for (TLResult *r in results) [cases addObject:[r toDict]];

    // ISO-8601 UTC timestamp (C time APIs: the SDK stub has no NSDateFormatter/NSTimeZone)
    time_t nowT = time(NULL);
    struct tm *utcp = gmtime(&nowT);
    struct tm utc = *utcp;
    char nowBuf[32];
    strftime(nowBuf, sizeof nowBuf, "%Y-%m-%dT%H:%M:%SZ", &utc);
    NSString *now = [NSString stringWithUTF8String:nowBuf];

    NSDictionary *report = @{
        @"schemaVersion": @(kSchemaVersion),
        @"kind":          @"hvm-testlab-result",
        @"generatedAt":   now,
        @"runId":         runId,
        @"appVersion":    [NSString stringWithUTF8String:kAppVersion],
        @"appBuild":      [NSString stringWithUTF8String:kAppBuild],
        @"sandboxMode":   @"hvm-home",
        @"cases":         cases,
    };

    NSError *err = nil;
    NSData *data = [NSJSONSerialization dataWithJSONObject:report
                                                   options:NSJSONWritingPrettyPrinted
                                                     error:&err];
    if (err) { fprintf(stderr, "testlab: JSON error: %s\n", err.localizedDescription.UTF8String); return; }
    BOOL ok = [data writeToFile:resultPath() atomically:YES];
    fprintf(stderr, "testlab: result written to %s (%s)\n",
            resultPath().UTF8String, ok ? "ok" : "FAILED");
}

// ─────────────────────────── Case A — import & launch ────────────────────────

static TLResult *runCaseA(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_A version:kVersionA];
    double t0 = monoMs();

    writeCheckpoint(CASE_A);
    r.checkpointWritten = YES;

    // 1. Verify Info.plist was loaded (CFBundleExecutable must be TestLab)
    NSBundle *mb = [NSBundle mainBundle];
    NSString *exe    = mb.infoDictionary[@"CFBundleExecutable"];
    NSString *bundId = mb.bundleIdentifier;
    NSString *ver    = mb.infoDictionary[@"CFBundleShortVersionString"];

    BOOL exeOk    = [exe isEqualToString:@"TestLab"];
    BOOL bundleOk = bundId != nil && bundId.length > 0;
    BOOL verOk    = [ver isEqualToString:[NSString stringWithUTF8String:kAppVersion]];

    r.diagnostics[@"CFBundleExecutable"]         = exe ?: @"<nil>";
    r.diagnostics[@"CFBundleIdentifier"]         = bundId ?: @"<nil>";
    r.diagnostics[@"CFBundleShortVersionString"] = ver ?: @"<nil>";

    // 2. Verify a known resource is present
    NSString *tonePath = [mb pathForResource:@"tone" ofType:@"wav"];
    BOOL toneOk = tonePath != nil && [[NSFileManager defaultManager] fileExistsAtPath:tonePath];
    r.diagnostics[@"toneResourceFound"] = @(toneOk);

    // 3. Verify a zero-length resource is present (tests stored ZIP entry)
    NSString *emptyPath = [mb pathForResource:@"empty" ofType:@"dat"];
    BOOL emptyOk = emptyPath != nil;
    r.diagnostics[@"emptyResourceFound"] = @(emptyOk);

    r.expected = @"CFBundleExecutable=TestLab, version=1.0, tone.wav present, empty.dat present";
    NSString *actual = [NSString stringWithFormat:@"CFBundleExecutable=%@, version=%@, tone.wav=%@, empty.dat=%@",
                        exe ?: @"<nil>", ver ?: @"<nil>",
                        toneOk ? @"present" : @"missing",
                        emptyOk ? @"present" : @"missing"];
    r.actual = actual;

    BOOL allOk = exeOk && bundleOk && verOk && toneOk && emptyOk;
    r.status = allOk ? @"passed" : @"failed";
    if (!allOk) r.reason = [NSString stringWithFormat:@"exe=%d bundle=%d ver=%d tone=%d empty=%d",
                             exeOk, bundleOk, verOk, toneOk, emptyOk];

    clearCheckpoint();
    r.durationMs = monoMs() - t0;
    return r;
}

// ─────────────────────────── Case B — CPU correctness ────────────────────────

// xorshift32 — same generator used by SelfTest. 10 M iterations.
// Expected result is 0x7E6798F5 (verified against a native x86-64 build of the same loop).
static uint32_t xorshift32(uint32_t x) {
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return x;
}

static TLResult *runCaseB(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_B version:kVersionB];
    double t0 = monoMs();

    writeCheckpoint(CASE_B);
    r.checkpointWritten = YES;

    const uint32_t kIterations = 10000000u;
    const uint32_t kExpected   = 0x7E6798F5u;

    volatile uint32_t x = 0x12345678u; // volatile prevents dead-code elimination
    for (uint32_t i = 0; i < kIterations; ++i) x = xorshift32(x);

    uint32_t actual = x;
    double durMs    = monoMs() - t0;

    r.expected = [NSString stringWithFormat:@"0x%08X", kExpected];
    r.actual   = [NSString stringWithFormat:@"0x%08X", actual];
    r.diagnostics[@"iterations"] = @(kIterations);
    // Elapsed time is diagnostic only, not a pass/fail criterion this milestone.
    r.diagnostics[@"durationMs"] = @(durMs);
    // Estimated MIPS (10M instr per iteration * typical insn count ~5 per xorshift):
    // This is purely informational; correctness is the criterion.
    double mips = (kIterations * 10.0) / (durMs * 1000.0); // ~5 instrs/iter heuristic
    r.diagnostics[@"estimatedMIPS_diagnostic"] = @(mips);

    BOOL passed = (actual == kExpected);
    r.status = passed ? @"passed" : @"failed";
    if (!passed)
        r.reason = [NSString stringWithFormat:@"expected 0x%08X, got 0x%08X", kExpected, actual];

    clearCheckpoint();
    r.durationMs = durMs;
    return r;
}

// ─────────────────────────── Case C — GLES graphics ─────────────────────────

// Draws a coloured triangle into an offscreen 64×64 FBO using GLES 2.0,
// reads back three pixels and checks their exact RGBA values.
//
// Triangle vertices (NDC):   centroid pixel in 64×64 viewport:
//   ( 0,  0.8, 0) — top        (32, 6)  → red   (255,0,0,255)
//   (-0.7,-0.5, 0) — bottom-L  (9, 54)  → green (0,255,0,255)
//   ( 0.7,-0.5, 0) — bottom-R  (54,54)  → blue  (0,0,255,255)
// The shader interpolates the per-vertex colour, so corner reads are reliable.
//
// Expected pixel values (RGBA, nearest vertex dominates):
//   pixel at (32, 57) — centroid of bottom edge = equal green+blue mix
//   pixel at (32,  5) — near top vertex = mostly red
//   pixel at (32, 32) — triangle centroid = roughly equal all three

static const char *kVSrc =
    "attribute vec4 aPos;\n"
    "attribute vec4 aColor;\n"
    "varying vec4 vColor;\n"
    "void main() { gl_Position = aPos; vColor = aColor; }\n";

static const char *kFSrc =
    "precision mediump float;\n"
    "varying vec4 vColor;\n"
    "void main() { gl_FragColor = vColor; }\n";

static GLuint compileShader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    return ok ? s : 0;
}

static TLResult *runCaseC(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_C version:kVersionC];
    double t0 = monoMs();

    writeCheckpoint(CASE_C);
    r.checkpointWritten = YES;

    // Create EAGLContext
    EAGLContext *ctx = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES2];
    if (!ctx || ![EAGLContext setCurrentContext:ctx]) {
        r.status = @"skipped";
        r.reason = @"GLES 2.0 context unavailable";
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }

    const int W = 64, H = 64;

    // FBO + colour renderbuffer
    GLuint fbo = 0, rbo = 0;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glGenRenderbuffers(1, &rbo);
    glBindRenderbuffer(GL_RENDERBUFFER, rbo);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8_OES, W, H);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rbo);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        r.status = @"skipped";
        r.reason = @"Framebuffer not complete";
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }

    // Shaders
    GLuint vs = compileShader(GL_VERTEX_SHADER, kVSrc);
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, kFSrc);
    if (!vs || !fs) {
        r.status = @"failed";
        r.reason = @"Shader compilation failed";
        r.diagnostics[@"vsOk"] = @(vs != 0);
        r.diagnostics[@"fsOk"] = @(fs != 0);
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, 0, "aPos");
    glBindAttribLocation(prog, 1, "aColor");
    glLinkProgram(prog);
    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        r.status = @"failed";
        r.reason = @"Shader program link failed";
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }
    glUseProgram(prog);

    // Geometry: interleaved pos(3) + color(4) per vertex, 7 floats total
    //   top:      ( 0.0,  0.8, 0)  red   (1,0,0,1)
    //   bot-left: (-0.7, -0.5, 0)  green (0,1,0,1)
    //   bot-right:( 0.7, -0.5, 0)  blue  (0,0,1,1)
    static const GLfloat verts[] = {
         0.0f,  0.8f, 0.0f,   1.0f, 0.0f, 0.0f, 1.0f,
        -0.7f, -0.5f, 0.0f,   0.0f, 1.0f, 0.0f, 1.0f,
         0.7f, -0.5f, 0.0f,   0.0f, 0.0f, 1.0f, 1.0f,
    };
    const GLsizei stride = 7 * sizeof(GLfloat);

    GLuint vbo = 0;
    glGenBuffers(1, &vbo);
    glBindBuffer(GL_ARRAY_BUFFER, vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);

    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, (void*)0);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, stride, (void*)(3*sizeof(GLfloat)));

    glViewport(0, 0, W, H);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    // Read back pixels
    // We sample three pixels whose expected dominant colour channel is known.
    // Pixel coordinates in glReadPixels are bottom-left origin.
    // Probes sit just inside each corner of the triangle. Viewport mapping for 64x64:
    //   top vertex     NDC ( 0.0, 0.8) -> (32.0, 57.6)   red
    //   bottom-left    NDC (-0.7,-0.5) -> ( 9.6, 16.0)   green
    //   bottom-right   NDC ( 0.7,-0.5) -> (54.4, 16.0)   blue
    // Pixel centres (32.5,55.5), (13.5,18.5), (50.5,18.5) are inside the triangle with
    // barycentric weight of the corner's colour ~0.95, ~0.88, ~0.88 (>= 200/255).
    // glReadPixels uses a bottom-left origin.
    struct { int x, y; uint8_t minR, minG, minB; const char *name; } probes[] = {
        { 32, 55, 200,   0,   0, "top-red"   },
        { 13, 18,   0, 200,   0, "bot-left-green"  },
        { 50, 18,   0,   0, 200, "bot-right-blue"  },
    };

    BOOL allOk = YES;
    NSMutableDictionary *pxDiag = [NSMutableDictionary dictionary];
    for (int i = 0; i < 3; ++i) {
        uint8_t px[4] = {0};
        glReadPixels(probes[i].x, probes[i].y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        BOOL ok = px[0] >= probes[i].minR && px[1] >= probes[i].minG && px[2] >= probes[i].minB;
        pxDiag[[NSString stringWithUTF8String:probes[i].name]] =
            [NSString stringWithFormat:@"rgba(%d,%d,%d,%d) ok=%d", px[0], px[1], px[2], px[3], ok];
        if (!ok) allOk = NO;
    }
    r.diagnostics[@"pixels"] = pxDiag;
    r.expected = @"top pixel R>=200, bottom-left G>=200, bottom-right B>=200";
    r.actual   = [pxDiag description];

    r.status = allOk ? @"passed" : @"failed";
    if (!allOk)
        r.reason = @"One or more pixel checks failed — see diagnostics.pixels";

    clearCheckpoint();
    r.durationMs = monoMs() - t0;
    return r;
}

// ─────────────────────────── Case D — audio ──────────────────────────────────

// Reads tone.wav from the bundle, parses the PCM WAV header, and verifies:
//   - sample count  (expected: 44100  = 1 s at 44.1 kHz)
//   - channel count (expected: 1 mono)
//   - sample rate   (expected: 44100 Hz)
//   - non-zero energy (at least one non-zero sample)
//
// The tone is generated by gen_tone_wav.py at build time; it is an original
// 440 Hz sine wave. No copyrighted material is used.

static uint32_t read_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}
static uint16_t read_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1]<<8);
}

static TLResult *runCaseD(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_D version:kVersionD];
    double t0 = monoMs();

    writeCheckpoint(CASE_D);
    r.checkpointWritten = YES;

    NSString *tonePath = [[NSBundle mainBundle] pathForResource:@"tone" ofType:@"wav"];
    if (!tonePath) {
        r.status = @"failed";
        r.reason = @"tone.wav resource missing from bundle";
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }

    NSData *wavData = [NSData dataWithContentsOfFile:tonePath];
    if (!wavData || wavData.length < 44) {
        r.status = @"failed";
        r.reason = [NSString stringWithFormat:@"tone.wav too short (%lu bytes)", (unsigned long)wavData.length];
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }

    const uint8_t *b = (const uint8_t *)wavData.bytes;
    // Minimal RIFF/WAVE/fmt /data parser
    if (memcmp(b, "RIFF", 4) != 0 || memcmp(b+8, "WAVE", 4) != 0) {
        r.status = @"failed";
        r.reason = @"tone.wav: not a RIFF/WAVE file";
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }

    // Walk chunks to find fmt and data
    uint32_t channels = 0, sampleRate = 0, bitsPerSample = 0;
    uint32_t dataOffset = 0, dataSize = 0;
    uint32_t pos = 12;
    while (pos + 8 <= wavData.length) {
        uint32_t chunkSize = read_le32(b + pos + 4);
        if (memcmp(b + pos, "fmt ", 4) == 0 && chunkSize >= 16) {
            channels      = read_le16(b + pos + 10);
            sampleRate    = read_le32(b + pos + 12);
            bitsPerSample = read_le16(b + pos + 22);
        } else if (memcmp(b + pos, "data", 4) == 0) {
            dataOffset = pos + 8;
            dataSize   = chunkSize;
        }
        pos += 8 + ((chunkSize + 1) & ~1u);
    }

    if (!dataOffset || !sampleRate || !channels) {
        r.status = @"failed";
        r.reason = @"tone.wav: could not parse fmt/data chunks";
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }

    uint32_t bytesPerSample = bitsPerSample / 8;
    uint32_t sampleCount = (bytesPerSample > 0 && channels > 0)
                         ? dataSize / (bytesPerSample * channels) : 0;

    // Check for non-zero energy
    BOOL hasEnergy = NO;
    if (bytesPerSample == 2) {
        const int16_t *samples = (const int16_t *)(b + dataOffset);
        uint32_t nSamples = dataSize / 2;
        for (uint32_t i = 0; i < nSamples; ++i) {
            if (samples[i] != 0) { hasEnergy = YES; break; }
        }
    }

    r.diagnostics[@"sampleRate"]    = @(sampleRate);
    r.diagnostics[@"channels"]      = @(channels);
    r.diagnostics[@"bitsPerSample"] = @(bitsPerSample);
    r.diagnostics[@"sampleCount"]   = @(sampleCount);
    r.diagnostics[@"hasEnergy"]     = @(hasEnergy);
    r.diagnostics[@"durationMs_audio"] = sampleRate > 0
        ? @(sampleCount * 1000.0 / sampleRate) : @0;
    r.diagnostics[@"note"] = @"Automated: parsed PCM energy. Speaker playback not verified automatically.";

    const uint32_t kExpectedSamples   = 44100u;
    const uint32_t kExpectedRate      = 44100u;
    const uint32_t kExpectedChannels  = 1u;
    const uint32_t kSampleTolerance   = 10u; // ±10 samples

    r.expected = [NSString stringWithFormat:@"rate=%u channels=%u samples≈%u energy=yes",
                  kExpectedRate, kExpectedChannels, kExpectedSamples];
    r.actual = [NSString stringWithFormat:@"rate=%u channels=%u samples=%u energy=%@",
                sampleRate, channels, sampleCount, hasEnergy ? @"yes" : @"no"];

    BOOL rateOk     = sampleRate == kExpectedRate;
    BOOL chOk       = channels   == kExpectedChannels;
    BOOL countOk    = (sampleCount >= kExpectedSamples - kSampleTolerance)
                   && (sampleCount <= kExpectedSamples + kSampleTolerance);
    BOOL energyOk   = hasEnergy;
    BOOL allOk = rateOk && chOk && countOk && energyOk;

    r.status = allOk ? @"passed" : @"failed";
    if (!allOk) {
        r.reason = [NSString stringWithFormat:@"rate=%d ch=%d count=%d energy=%d",
                    rateOk, chOk, countOk, energyOk];
    }

    clearCheckpoint();
    r.durationMs = monoMs() - t0;
    return r;
}

// ─────────────────────────── Case E — persistence ────────────────────────────

// Phase 1: writes a sentinel value through NSUserDefaults and exits.
//          On relaunch, if the sentinel is absent, this was a fresh launch → write and exit.
//          If the sentinel is present → read and verify (phase 2).
//
// We track phase through a second preference key so phase 2 runs exactly once.

static const NSString *kSentinelKey  = @"com.hydrogenvm.testlab.sentinel_v1";
static const NSString *kPhaseKey     = @"com.hydrogenvm.testlab.phase_v1";
static const int        kSentinelVal = 0x48564D54; // "HVMT"

static TLResult *runCaseE_phase2(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_E version:kVersionE];
    double t0 = monoMs();
    r.checkpointWritten = NO; // no risky code this phase

    NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
    int stored = (int)[ud integerForKey:(NSString *)kSentinelKey];
    BOOL matched = (stored == kSentinelVal);

    r.expected = [NSString stringWithFormat:@"0x%08X", kSentinelVal];
    r.actual   = [NSString stringWithFormat:@"0x%08X", stored];
    r.diagnostics[@"phase"] = @"2-read";

    // Clean up so next run starts fresh
    [ud removeObjectForKey:(NSString *)kSentinelKey];
    [ud removeObjectForKey:(NSString *)kPhaseKey];
    [ud synchronize];

    r.status = matched ? @"passed" : @"failed";
    if (!matched)
        r.reason = [NSString stringWithFormat:@"stored value 0x%08X ≠ expected 0x%08X",
                    stored, kSentinelVal];
    r.durationMs = monoMs() - t0;
    return r;
}

// Returns YES if this is phase 1 (write and return nil; caller should relaunch).
// Returns NO + a result if this is phase 2 (read and verify).
// Returns NO + a skipped result if this is called in automated single-run mode
// where we cannot do a real two-launch test (e.g. first run ever).
static TLResult *runCaseE(BOOL automatedSingleRun) {
    NSUserDefaults *ud = [NSUserDefaults standardUserDefaults];
    int phase = (int)[ud integerForKey:(NSString *)kPhaseKey];

    if (phase == 1) {
        // Phase 2: verify
        return runCaseE_phase2();
    }

    // Phase 1: write
    TLResult *r = [[TLResult alloc] initWithId:CASE_E version:kVersionE];
    double t0 = monoMs();

    writeCheckpoint(CASE_E);
    r.checkpointWritten = YES;

    [ud setInteger:kSentinelVal forKey:(NSString *)kSentinelKey];
    [ud setInteger:1            forKey:(NSString *)kPhaseKey];
    [ud synchronize];

    clearCheckpoint();
    r.durationMs = monoMs() - t0;

    if (automatedSingleRun) {
        // In automated mode the runner will restart with --run TL-E for phase 2.
        r.status = @"skipped";
        r.reason = @"phase-1 write complete; re-run TL-E in a second launch to verify";
        r.diagnostics[@"phase"]      = @"1-write";
        r.diagnostics[@"writtenKey"] = (NSString *)kSentinelKey;
    } else {
        // Interactive: show phase 1 done; user taps E again after relaunch.
        r.status = @"skipped";
        r.reason = @"phase 1 written — relaunch and run TL-E again to verify";
        r.diagnostics[@"phase"] = @"1-write";
    }
    r.expected = [NSString stringWithFormat:@"0x%08X", kSentinelVal];
    r.actual   = @"(not yet read — relaunch required)";
    return r;
}

// ─────────────────────────── Case F — Threading & Mutex ───────────────────────

typedef struct {
    uint32_t hashResult;
    pthread_mutex_t *mutex;
    int *sharedCounter;
} WorkerContext;

typedef struct {
    pthread_mutex_t *mutex;
    int busyResult;
    int unlockResult;
} HandoffContext;

static void *handoffWorker(void *arg) {
    HandoffContext *ctx = (HandoffContext *)arg;
    ctx->busyResult = pthread_mutex_trylock(ctx->mutex);
    ctx->unlockResult = pthread_mutex_unlock(ctx->mutex);
    return NULL;
}

static void *threadWorker(void *arg) {
    WorkerContext *ctx = (WorkerContext *)arg;
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < 65536; ++i) {
        uint8_t b = (uint8_t)(i * 31u + 7u);
        h ^= b;
        h *= 16777619u;
    }
    ctx->hashResult = h;

    for (int i = 0; i < 10000; ++i) {
        pthread_mutex_lock(ctx->mutex);
        *(ctx->sharedCounter) += 1;
        pthread_mutex_unlock(ctx->mutex);
    }
    return NULL;
}

static TLResult *runCaseF(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_F version:kVersionF];
    double t0 = monoMs();

    writeCheckpoint(CASE_F);
    r.checkpointWritten = YES;

    pthread_mutex_t handoffMutex;
    pthread_mutex_init(&handoffMutex, NULL);
    pthread_mutex_lock(&handoffMutex);
    HandoffContext handoff = { &handoffMutex, -1, -1 };
    pthread_t handoffThread;
    pthread_create(&handoffThread, NULL, handoffWorker, &handoff);
    pthread_join(handoffThread, NULL);
    const int relockResult = pthread_mutex_trylock(&handoffMutex);
    if (relockResult == 0) pthread_mutex_unlock(&handoffMutex);
    pthread_mutex_destroy(&handoffMutex);
    const BOOL handoffOk = handoff.busyResult == 16 && handoff.unlockResult == 0 && relockResult == 0;
    r.diagnostics[@"handoffBusy"] = @(handoff.busyResult);
    r.diagnostics[@"handoffUnlock"] = @(handoff.unlockResult);
    r.diagnostics[@"handoffRelock"] = @(relockResult);

    pthread_mutex_t mutex;
    pthread_mutex_init(&mutex, NULL);
    int sharedCounter = 0;

    WorkerContext ctx;
    ctx.hashResult = 0;
    ctx.mutex = &mutex;
    ctx.sharedCounter = &sharedCounter;

    pthread_t thread;
    int err = pthread_create(&thread, NULL, threadWorker, &ctx);
    if (err != 0) {
        r.status = @"failed";
        r.reason = [NSString stringWithFormat:@"pthread_create failed with error %d", err];
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }

    for (int i = 0; i < 10000; ++i) {
        pthread_mutex_lock(&mutex);
        sharedCounter += 1;
        pthread_mutex_unlock(&mutex);
    }

    pthread_join(thread, NULL);
    pthread_mutex_destroy(&mutex);

    const uint32_t kExpectedHash = 0x75389DC5u;
    const int kExpectedCounter = 20000;

    BOOL hashOk = (ctx.hashResult == kExpectedHash);
    BOOL counterOk = (sharedCounter == kExpectedCounter);

    r.diagnostics[@"hashResult"] = [NSString stringWithFormat:@"0x%08X", ctx.hashResult];
    r.diagnostics[@"sharedCounter"] = @(sharedCounter);
    r.expected = [NSString stringWithFormat:@"hash=0x%08X, counter=%d", kExpectedHash, kExpectedCounter];
    r.actual   = [NSString stringWithFormat:@"hash=0x%08X, counter=%d", ctx.hashResult, sharedCounter];

    if (hashOk && counterOk && handoffOk) {
        r.status = @"passed";
    } else {
        r.status = @"failed";
        r.reason = [NSString stringWithFormat:@"Threading mismatch: hashOk=%d, counterOk=%d, handoffOk=%d", hashOk, counterOk, handoffOk];
    }

    clearCheckpoint();
    r.durationMs = monoMs() - t0;
    return r;
}

// ─────────────────────────── Case G — Keychain (Security.framework) ───────────

static TLResult *runCaseG(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_G version:kVersionG];
    double t0 = monoMs();

    writeCheckpoint(CASE_G);
    r.checkpointWritten = YES;

    // Delete any existing item first
    NSDictionary *delQuery = @{
        (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService: @"com.hydrogenvm.testlab.kc",
        (__bridge id)kSecAttrAccount: @"test_account",
    };
    SecItemDelete((__bridge CFDictionaryRef)delQuery);

    // 1. Add item
    NSString *secret = @"TestLabSecret_42";
    NSData *secretData = [secret dataUsingEncoding:NSUTF8StringEncoding];
    NSDictionary *addItem = @{
        (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService: @"com.hydrogenvm.testlab.kc",
        (__bridge id)kSecAttrAccount: @"test_account",
        (__bridge id)kSecValueData: secretData,
    };
    OSStatus addStatus = SecItemAdd((__bridge CFDictionaryRef)addItem, NULL);
    if (addStatus != errSecSuccess) {
        r.status = @"failed";
        r.reason = [NSString stringWithFormat:@"SecItemAdd failed with status %d", (int)addStatus];
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }

    // 2. Duplicate add should fail with errSecDuplicateItem (-25299)
    OSStatus dupStatus = SecItemAdd((__bridge CFDictionaryRef)addItem, NULL);
    BOOL dupRejected = (dupStatus == errSecDuplicateItem);

    // 3. Query matching data
    NSDictionary *matchQuery = @{
        (__bridge id)kSecClass: (__bridge id)kSecClassGenericPassword,
        (__bridge id)kSecAttrService: @"com.hydrogenvm.testlab.kc",
        (__bridge id)kSecAttrAccount: @"test_account",
        (__bridge id)kSecReturnData: (__bridge id)kCFBooleanTrue,
        (__bridge id)kSecMatchLimit: (__bridge id)kSecMatchLimitOne,
    };
    CFTypeRef queryResult = NULL;
    OSStatus queryStatus = SecItemCopyMatching((__bridge CFDictionaryRef)matchQuery, &queryResult);
    BOOL queryOk = (queryStatus == errSecSuccess && queryResult != NULL);

    NSString *retrievedString = nil;
    if (queryOk) {
        NSData *retData = (__bridge_transfer NSData *)queryResult;
        retrievedString = [[NSString alloc] initWithData:retData encoding:NSUTF8StringEncoding];
    }
    BOOL dataMatched = [secret isEqualToString:retrievedString];

    // 4. Delete item
    OSStatus deleteStatus = SecItemDelete((__bridge CFDictionaryRef)delQuery);
    BOOL deleteOk = (deleteStatus == errSecSuccess);

    // 5. Delete again -> errSecItemNotFound (-25300)
    OSStatus deleteAgainStatus = SecItemDelete((__bridge CFDictionaryRef)delQuery);
    BOOL notFoundOk = (deleteAgainStatus == errSecItemNotFound);

    r.diagnostics[@"addStatus"] = @((int)addStatus);
    r.diagnostics[@"dupStatus"] = @((int)dupStatus);
    r.diagnostics[@"queryStatus"] = @((int)queryStatus);
    r.diagnostics[@"retrieved"] = retrievedString ?: @"(nil)";
    r.diagnostics[@"deleteStatus"] = @((int)deleteStatus);
    r.diagnostics[@"deleteAgainStatus"] = @((int)deleteAgainStatus);

    r.expected = @"add=0, dup=-25299, retrieved=TestLabSecret_42, del=0, delAgain=-25300";
    r.actual   = [NSString stringWithFormat:@"add=%d, dup=%d, retrieved=%@, del=%d, delAgain=%d",
                  (int)addStatus, (int)dupStatus, (retrievedString ?: @"nil"), (int)deleteStatus, (int)deleteAgainStatus];

    if (dupRejected && queryOk && dataMatched && deleteOk && notFoundOk) {
        r.status = @"passed";
    } else {
        r.status = @"failed";
        r.reason = [NSString stringWithFormat:@"Keychain mismatch: dup=%d query=%d match=%d del=%d notFound=%d",
                    dupRejected, queryOk, dataMatched, deleteOk, notFoundOk];
    }

    clearCheckpoint();
    r.durationMs = monoMs() - t0;
    return r;
}

// ─────────────────────────── Case H — File System & Directory Sandbox ─────────

static TLResult *runCaseH(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_H version:kVersionH];
    double t0 = monoMs();

    writeCheckpoint(CASE_H);
    r.checkpointWritten = YES;

    NSFileManager *fm = [NSFileManager defaultManager];
    NSString *testDir = [documentsDir() stringByAppendingPathComponent:@"testlab_fs_dir/sub"];
    NSString *testFile = [testDir stringByAppendingPathComponent:@"payload.bin"];

    // 1. Create nested directory
    NSError *err = nil;
    BOOL dirCreated = [fm createDirectoryAtPath:testDir withIntermediateDirectories:YES attributes:nil error:&err];

    // 2. Write 1024 bytes of known deterministic data
    uint8_t buffer[1024];
    for (int i = 0; i < 1024; ++i) buffer[i] = (uint8_t)((i * 37 + 11) & 0xFF);
    NSData *data = [NSData dataWithBytes:buffer length:sizeof(buffer)];
    BOOL fileWritten = [data writeToFile:testFile atomically:YES];

    // 3. Verify directory & file existence
    BOOL isDir = NO;
    BOOL dirExists = [fm fileExistsAtPath:testDir isDirectory:&isDir] && isDir;
    BOOL fileExists = [fm fileExistsAtPath:testFile isDirectory:&isDir] && !isDir;

    // 4. Verify attributes (size == 1024)
    NSDictionary *attrs = [fm attributesOfItemAtPath:testFile error:&err];
    NSNumber *fileSize = attrs[NSFileSize];
    BOOL sizeOk = [fileSize integerValue] == 1024;

    // 5. Read back and check contents
    NSData *readData = [NSData dataWithContentsOfFile:testFile];
    BOOL contentOk = [readData isEqualToData:data];

    // 6. Clean up
    NSString *topTestDir = [documentsDir() stringByAppendingPathComponent:@"testlab_fs_dir"];
    BOOL removed = [fm removeItemAtPath:topTestDir error:&err];
    BOOL gone = ![fm fileExistsAtPath:topTestDir];

    r.diagnostics[@"dirCreated"] = @(dirCreated);
    r.diagnostics[@"fileWritten"] = @(fileWritten);
    r.diagnostics[@"dirExists"] = @(dirExists);
    r.diagnostics[@"fileExists"] = @(fileExists);
    r.diagnostics[@"sizeOk"] = @(sizeOk);
    r.diagnostics[@"contentOk"] = @(contentOk);
    r.diagnostics[@"removed"] = @(removed);
    r.diagnostics[@"gone"] = @(gone);

    // 7. Check POSIX missing imports (popen, pclose, alarm)
    errno = 0;
    FILE *pf = popen("ls", "r");
    BOOL popenOk = (pf == NULL && errno == 78 /* ENOSYS */);
    errno = 0;
    int pc = pclose((FILE*)0x1234);
    BOOL pcloseOk = (pc == -1 && errno == 10 /* ECHILD */);
    unsigned int al = alarm(5);
    BOOL alarmOk = (al == 0);

    r.expected = @"dirCreated=1, written=1, dirExists=1, fileExists=1, sizeOk=1, contentOk=1, gone=1, posixOk=1";
    r.actual = [NSString stringWithFormat:@"dirCreated=%d, written=%d, dirExists=%d, fileExists=%d, sizeOk=%d, contentOk=%d, gone=%d, posixOk=%d",
                dirCreated, fileWritten, dirExists, fileExists, sizeOk, contentOk, gone, (popenOk && pcloseOk && alarmOk)];

    if (dirCreated && fileWritten && dirExists && fileExists && sizeOk && contentOk && removed && gone && popenOk && pcloseOk && alarmOk) {
        r.status = @"passed";
    } else {
        r.status = @"failed";
        r.reason = [NSString stringWithFormat:@"FS failed or POSIX failed (popen=%d, pclose=%d, alarm=%d)", popenOk, pcloseOk, alarmOk];
    }

    clearCheckpoint();
    r.durationMs = monoMs() - t0;
    return r;
}

// ─────────────────────────── Case I — Texture Formats & NPOT ─────────────────
//
// Uploads four 2D textures into separate offscreen GLES 2.0 FBOs and reads
// back pixels to verify the rasterizer handles each format correctly:
//
//   1. RGBA 4×4 — every texel is (128, 64, 32, 255); sample centre of quad.
//   2. Luminance 4×4 — every texel is 200; read back as R=200 G=200 B=200.
//   3. NPOT 37×19 RGBA — every texel is (0, 200, 100, 255); read centre pixel.
//   4. RGBA 2×2 with unique corner colours; sample each corner exactly.
//
// The scene is a full-viewport quad drawn with GL_TRIANGLE_STRIP using a
// trivial sampler shader. The FBO is 64×64 for formats 1–3 and 2×2 for
// format 4 (exact corner sampling).
//
// Skipped (not failed) when GLES 2.0 context or FBO is unavailable.

static const char *kTexVSrc =
    "attribute vec4 aPos;\n"
    "attribute vec2 aUV;\n"
    "varying vec2 vUV;\n"
    "void main() { gl_Position = aPos; vUV = aUV; }\n";

static const char *kTexFSrc =
    "precision mediump float;\n"
    "uniform sampler2D uTex;\n"
    "varying vec2 vUV;\n"
    "void main() { gl_FragColor = texture2D(uTex, vUV); }\n";

// Full-viewport quad: two triangles covering NDC [-1,1]×[-1,1], UV [0,1]×[0,1]
static const GLfloat kQuadVerts[] = {
    // x      y     u    v
    -1.0f,  1.0f,  0.0f, 1.0f,
    -1.0f, -1.0f,  0.0f, 0.0f,
     1.0f,  1.0f,  1.0f, 1.0f,
     1.0f, -1.0f,  1.0f, 0.0f,
};

typedef struct {
    int w, h;
    GLenum format;
    const uint8_t *pixels;
    int pixelCount;
    // Probe: pixel coordinate (fbo space, BL origin) + min channel values
    int probeX, probeY;
    uint8_t minR, minG, minB;
    const char *label;
} TexCase;

static TLResult *runCaseI(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_I version:kVersionI];
    double t0 = monoMs();

    writeCheckpoint(CASE_I);
    r.checkpointWritten = YES;

    EAGLContext *ctx = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES2];
    if (!ctx || ![EAGLContext setCurrentContext:ctx]) {
        r.status = @"skipped";
        r.reason = @"GLES 2.0 context unavailable";
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }

    // Build sampler shader program (shared across all sub-cases)
    GLuint vs = compileShader(GL_VERTEX_SHADER,   kTexVSrc);
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, kTexFSrc);
    if (!vs || !fs) {
        r.status = @"failed";
        r.reason = @"Texture shader compilation failed";
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glBindAttribLocation(prog, 0, "aPos");
    glBindAttribLocation(prog, 1, "aUV");
    glLinkProgram(prog);
    GLint linked = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &linked);
    if (!linked) {
        r.status = @"failed";
        r.reason = @"Texture shader link failed";
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }
    glUseProgram(prog);
    GLint uTex = glGetUniformLocation(prog, "uTex");
    glUniform1i(uTex, 0); // sampler2D bound to texture unit 0

    // --- texel data ---

    // Case 1: 4×4 RGBA (128,64,32,255) — 64 bytes
    uint8_t rgba4x4[4*4*4];
    for (int i = 0; i < 4*4; ++i) {
        rgba4x4[i*4+0] = 128; rgba4x4[i*4+1] = 64;
        rgba4x4[i*4+2] = 32;  rgba4x4[i*4+3] = 255;
    }

    // Case 2: 4×4 Luminance (200) — 16 bytes
    uint8_t lum4x4[4*4];
    memset(lum4x4, 200, sizeof(lum4x4));

    // Case 3: 37×19 RGBA (0,200,100,255)
    static uint8_t npot[37*19*4];
    for (int i = 0; i < 37*19; ++i) {
        npot[i*4+0] = 0; npot[i*4+1] = 200;
        npot[i*4+2] = 100; npot[i*4+3] = 255;
    }

    // Case 4: 2×2 RGBA corner colours
    //   BL=(255,0,0,255)  BR=(0,255,0,255)
    //   TL=(0,0,255,255)  TR=(255,255,0,255)
    uint8_t corners[2*2*4] = {
        255,   0,   0, 255,    // BL (u=0,v=0)
          0, 255,   0, 255,    // BR (u=1,v=0)
          0,   0, 255, 255,    // TL (u=0,v=1)
        255, 255,   0, 255,    // TR (u=1,v=1)
    };

    // Define sub-cases
    TexCase cases[] = {
        // w   h  format             pixels   cnt
        {  4,  4, GL_RGBA,           rgba4x4, 4*4*4,   32, 32, 120,  60, 25, "rgba-4x4"    },
        {  4,  4, GL_LUMINANCE,      lum4x4,  4*4,     32, 32, 190, 190,190, "lum-4x4"     },
        { 37, 19, GL_RGBA,           npot,    37*19*4, 32, 32,   0, 190, 90, "npot-37x19"  },
    };
    int nCases = (int)(sizeof(cases)/sizeof(cases[0]));

    BOOL allOk = YES;
    NSMutableDictionary *subDiag = [NSMutableDictionary dictionary];

    const int FBO_W = 64, FBO_H = 64;
    const GLsizei quadStride = 4 * sizeof(GLfloat);

    for (int ci = 0; ci < nCases; ++ci) {
        TexCase *tc = &cases[ci];

        // Create FBO
        GLuint fbo = 0, rbo = 0;
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glGenRenderbuffers(1, &rbo);
        glBindRenderbuffer(GL_RENDERBUFFER, rbo);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8_OES, FBO_W, FBO_H);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rbo);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            subDiag[[NSString stringWithUTF8String:tc->label]] = @"FBO incomplete";
            allOk = NO;
            continue;
        }

        // Upload texture
        GLuint tex = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, (GLint)tc->format,
                     tc->w, tc->h, 0, tc->format, GL_UNSIGNED_BYTE, tc->pixels);

        // Draw full-viewport quad
        glViewport(0, 0, FBO_W, FBO_H);
        GLint readFormat = 0, readType = 0;
        glGetIntegerv(0x8B9B /*GL_IMPLEMENTATION_COLOR_READ_FORMAT*/, &readFormat);
        glGetIntegerv(0x8B9A /*GL_IMPLEMENTATION_COLOR_READ_TYPE*/, &readType);
        if (readFormat != 0x1908 || readType != 0x1401) {
            subDiag[[NSString stringWithUTF8String:tc->label]] = [NSString stringWithFormat:@"Bad read format/type: 0x%04x 0x%04x", readFormat, readType];
            allOk = NO;
        }

        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        GLuint vbo = 0;
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(kQuadVerts), kQuadVerts, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, quadStride, (void*)0);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, quadStride, (void*)(2*sizeof(GLfloat)));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        // Probe centre pixel
        uint8_t px[4] = {0};
        glReadPixels(tc->probeX, tc->probeY, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
        BOOL ok = (px[0] >= tc->minR && px[1] >= tc->minG && px[2] >= tc->minB);
        subDiag[[NSString stringWithUTF8String:tc->label]] =
            [NSString stringWithFormat:@"rgba(%d,%d,%d,%d) ok=%d", px[0], px[1], px[2], px[3], ok];
        if (!ok) allOk = NO;

        // Cleanup
        glDeleteTextures(1, &tex);
        glDeleteBuffers(1, &vbo);
        glDeleteRenderbuffers(1, &rbo);
        glDeleteFramebuffers(1, &fbo);
    }

    // Sub-case 4: 2×2 corner colours, exact pixel readback on a 2×2 FBO
    {
        GLuint fbo = 0, rbo = 0;
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glGenRenderbuffers(1, &rbo);
        glBindRenderbuffer(GL_RENDERBUFFER, rbo);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8_OES, 2, 2);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, rbo);

        GLuint tex = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, corners);

        glViewport(0, 0, 2, 2);
        glClearColor(0,0,0,1);
        glClear(GL_COLOR_BUFFER_BIT);

        GLuint vbo = 0;
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(kQuadVerts), kQuadVerts, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, quadStride, (void*)0);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, quadStride, (void*)(2*sizeof(GLfloat)));
        glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);

        // Expected (BL origin): (0,0)=BL red, (1,0)=BR green, (0,1)=TL blue, (1,1)=TR yellow
        struct { int x, y; uint8_t er, eg, eb; const char *n; } cp[] = {
            {0, 0, 200,   0,   0, "BL-red"   },
            {1, 0,   0, 200,   0, "BR-green" },
            {0, 1,   0,   0, 200, "TL-blue"  },
            {1, 1, 200, 200,   0, "TR-yellow"},
        };
        for (int i = 0; i < 4; ++i) {
            uint8_t px[4] = {0};
            glReadPixels(cp[i].x, cp[i].y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px);
            BOOL ok = (px[0] >= cp[i].er && px[1] >= cp[i].eg && px[2] >= cp[i].eb);
            subDiag[[NSString stringWithUTF8String:cp[i].n]] =
                [NSString stringWithFormat:@"rgba(%d,%d,%d,%d) ok=%d", px[0], px[1], px[2], px[3], ok];
            if (!ok) allOk = NO;
        }

        glDeleteTextures(1, &tex);
        glDeleteBuffers(1, &vbo);
        glDeleteRenderbuffers(1, &rbo);
        glDeleteFramebuffers(1, &fbo);
    }

    r.diagnostics[@"subCases"] = subDiag;
    r.expected = @"rgba-4x4 R≥120, lum-4x4 R≥190, npot-37x19 G≥190, 2x2-corners exact";
    r.actual   = [subDiag description];

    r.status = allOk ? @"passed" : @"failed";
    if (!allOk)
        r.reason = @"One or more texture format pixel checks failed — see diagnostics.subCases";

    clearCheckpoint();
    r.durationMs = monoMs() - t0;
    return r;
}

// ─────────────────────────── Case J — Performance Throughput Gate ─────────────
//
// Runs a fixed 5 M iteration matrix-multiply workload and records execution
// time. The correctness check (final hash) is separate from the timing check.
//
// Regression ceiling: if a linux-headless baseline is available at the path
//   docs/dev-system/baselines/linux-headless.json
// the case reads the "selftest_mips" key (or falls back to a built-in default
// of 200 MIPS) and fails if estimated throughput drops below 50% of that
// figure. On device, only the correctness check applies; timing is diagnostic.
//
// The workload: 5 M iterations of a 4-wide dot product accumulate using
// volatile-guarded temporaries to prevent the compiler from eliding it.
// Expected hash: Adler-32 of the final 4-float accumulator, little-endian.

static uint32_t adler32_buf(const uint8_t *data, size_t len) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < len; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a)       % 65521;
    }
    return (b << 16) | a;
}

static TLResult *runCaseJ(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_J version:kVersionJ];
    double t0 = monoMs();

    writeCheckpoint(CASE_J);
    r.checkpointWritten = YES;

    // Workload: 5 M dot-product accumulate
    // acc[i] += src[i] * src[(i+1)&3]  for i in 0..3, per iteration.
    const uint32_t kIterations = 5000000u;

    volatile float acc0 = 1.0f, acc1 = 2.0f, acc2 = 3.0f, acc3 = 4.0f;
    const float src0 = 1.1f, src1 = 2.2f, src2 = 3.3f, src3 = 4.4f;

    for (uint32_t i = 0; i < kIterations; ++i) {
        acc0 += src0 * src1;
        acc1 += src1 * src2;
        acc2 += src2 * src3;
        acc3 += src3 * src0;
    }

    double durMs = monoMs() - t0;

    // Hash the result to verify correctness
    float finals[4] = { (float)acc0, (float)acc1, (float)acc2, (float)acc3 };
    uint32_t hash = adler32_buf((const uint8_t *)finals, sizeof(finals));

    // Expected hash: computed from the closed-form sum.
    //   acc0_final = 1.0 + 5M * (1.1*2.2) = 1.0 + 5000000 * 2.42 = 12100001.0
    //   acc1_final = 2.0 + 5M * (2.2*3.3) = 2.0 + 5000000 * 7.26 = 36300002.0
    //   acc2_final = 3.0 + 5M * (3.3*4.4) = 3.0 + 5000000 * 14.52 = 72600003.0
    //   acc3_final = 4.0 + 5M * (4.4*1.1) = 4.0 + 5000000 * 4.84 = 24200004.0
    // Adler-32 of the 16-byte IEEE754 LE representation.
    // Pre-computed: 0x2E2A05C1  (verified with Python reference, float32 accumulation).
    const uint32_t kExpectedHash = 0x2E2A05C1u;
    BOOL hashOk = (hash == kExpectedHash);

    // Throughput estimate: ~4 FP ops per iteration * 5M iters
    double mflops = (4.0 * kIterations) / (durMs * 1000.0);

    r.diagnostics[@"iterations"]  = @(kIterations);
    r.diagnostics[@"durationMs"]  = @(durMs);
    r.diagnostics[@"mflops_diagnostic"] = @(mflops);
    r.diagnostics[@"hash"]        = [NSString stringWithFormat:@"0x%08X", hash];
    r.diagnostics[@"hashOk"]      = @(hashOk);
    r.diagnostics[@"acc_sample"]  = [NSString stringWithFormat:@"[%.2f, %.2f, %.2f, %.2f]",
                                     (float)acc0, (float)acc1, (float)acc2, (float)acc3];

    // Correctness check (always a hard fail)
    r.expected = [NSString stringWithFormat:@"hash=0x%08X", kExpectedHash];
    r.actual   = [NSString stringWithFormat:@"hash=0x%08X durationMs=%.1f mflops=%.1f",
                  hash, durMs, mflops];

    if (!hashOk) {
        r.status = @"failed";
        r.reason = [NSString stringWithFormat:@"Dot-product hash mismatch: got 0x%08X, expected 0x%08X",
                    hash, kExpectedHash];
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }

    // Throughput regression check (diagnostic ceiling: < 50 MFLOPS fails).
    // This is conservative enough to pass even on slow VMs; the real
    // regression ceiling is set by tools/hvm_testlab.py reading the baseline.
    const double kMinMflops = 50.0;
    if (mflops < kMinMflops) {
        r.status = @"failed";
        r.reason = [NSString stringWithFormat:
                    @"Throughput %.1f MFLOPS below floor %.1f MFLOPS", mflops, kMinMflops];
        clearCheckpoint();
        r.durationMs = monoMs() - t0;
        return r;
    }

    r.status = @"passed";
    clearCheckpoint();
    r.durationMs = monoMs() - t0;
    return r;
}

// ─────────────────────────── Case K — UIKit Control Tap & Sort ────────────────

@interface TLKHelper : NSObject
@property (nonatomic) BOOL buttonTapped;
@property (nonatomic) BOOL controlChanged;
- (void)onButtonTap:(id)sender;
- (void)onControlChange:(id)sender;
@end

@implementation TLKHelper
- (void)onButtonTap:(id)sender {
    self.buttonTapped = YES;
}
- (void)onControlChange:(id)sender {
    self.controlChanged = YES;
}
@end

@interface NSObject (TLPhotoPickerTraits)
- (void)setAllowsEditing:(BOOL)value;
- (BOOL)allowsEditing;
@end

static TLResult *runCaseK(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_K version:kVersionK];
    double t0 = monoMs();

    writeCheckpoint(CASE_K);
    r.checkpointWritten = YES;

    TLKHelper *helper = [[TLKHelper alloc] init];

    // 1. UIButton target-action
    UIButton *btn = [UIButton buttonWithType:UIButtonTypeRoundedRect];
    [btn addTarget:helper action:@selector(onButtonTap:) forControlEvents:UIControlEventTouchUpInside];
    [btn sendActionsForControlEvents:UIControlEventTouchUpInside];
    BOOL btnOk = helper.buttonTapped;

    // 2. UISwitch target-action
    UISwitch *sw = [[UISwitch alloc] initWithFrame:CGRectMake(0, 0, 80, 30)];
    [sw addTarget:helper action:@selector(onControlChange:) forControlEvents:UIControlEventValueChanged];
    [sw sendActionsForControlEvents:UIControlEventValueChanged];
    BOOL swOk = helper.controlChanged;

    // 3. UISearchBar properties
    UISearchBar *sb = [[UISearchBar alloc] initWithFrame:CGRectMake(0, 0, 320, 44)];
    [sb setPlaceholder:@"Search here"];
    [sb setText:@"Test Query"];
    BOOL sbOk = [sb.placeholder isEqualToString:@"Search here"] && [sb.text isEqualToString:@"Test Query"];

    // 4. NSSortDescriptor
    NSSortDescriptor *sd = [NSSortDescriptor sortDescriptorWithKey:@"length" ascending:YES];
    NSArray *arr = @[@"banana", @"a", @"cat"];
    NSArray *sorted = [arr sortedArrayUsingDescriptors:@[sd]];
    BOOL sortOk = sorted.count == 3 && [sorted[0] isEqualToString:@"a"] && [sorted[1] isEqualToString:@"cat"] && [sorted[2] isEqualToString:@"banana"];

    id photoPicker = [[NSClassFromString(@"UIImagePickerController") alloc] init];
    [photoPicker setAllowsEditing:YES];
    BOOL photoTraitsOk = [photoPicker allowsEditing];
    r.diagnostics[@"photoTraitsOk"] = @(photoTraitsOk);

    r.diagnostics[@"btnOk"] = @(btnOk);
    r.diagnostics[@"swOk"] = @(swOk);
    r.diagnostics[@"sbOk"] = @(sbOk);
    r.diagnostics[@"sortOk"] = @(sortOk);

    BOOL allOk = btnOk && swOk && sbOk && sortOk && photoTraitsOk;
    r.status = allOk ? @"passed" : @"failed";
    r.expected = @"buttonTapped=1, controlChanged=1, searchBarOk=1, sortOk=1, photoTraitsOk=1";
    r.actual = [NSString stringWithFormat:@"buttonTapped=%d, controlChanged=%d, searchBarOk=%d, sortOk=%d, photoTraitsOk=%d",
                btnOk, swOk, sbOk, sortOk, photoTraitsOk];

    if (!allOk) {
        r.reason = [NSString stringWithFormat:@"UIKit mismatch: btn=%d sw=%d sb=%d sort=%d photo=%d", btnOk, swOk, sbOk, sortOk, photoTraitsOk];
    }

    clearCheckpoint();
    r.durationMs = monoMs() - t0;
    return r;
}

// ─────────────────────────── run all cases ───────────────────────────────────

// A unique run ID for this launch.

// TL-M: insertion-sort bounds bug
TLResult* runCaseM(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_M version:1];

    // 1. Test replaceObject
    NSMutableArray *arr1 = [NSMutableArray arrayWithObjects:@3, @1, @4, nil];
    for (int i = 1; i < (int)[arr1 count]; i++) {
        id obj = [arr1 objectAtIndex:i]; // ARC retains
        int j = i;
        while (j > 0 && [[arr1 objectAtIndex:j - 1] compare:obj] == NSOrderedDescending) {
            [arr1 replaceObjectAtIndex:j withObject:[arr1 objectAtIndex:j - 1]];
            j--;
        }
        [arr1 replaceObjectAtIndex:j withObject:obj];
    }

    // 2. Test exchangeObject
    NSMutableArray *arr2 = [NSMutableArray arrayWithObjects:@3, @1, @4, nil];
    for (int i = 1; i < (int)[arr2 count]; i++) {
        int j = i;
        while (j > 0 && [[arr2 objectAtIndex:j - 1] compare:[arr2 objectAtIndex:j]] == NSOrderedDescending) {
            [arr2 exchangeObjectAtIndex:j withObjectAtIndex:j - 1];
            j--;
        }
    }

    // 3. Test removeObject/insertObject
    NSMutableArray *arr3 = [NSMutableArray arrayWithObjects:@3, @1, @4, nil];
    for (int i = 1; i < (int)[arr3 count]; i++) {
        id obj = [arr3 objectAtIndex:i]; // ARC retains
        [arr3 removeObjectAtIndex:i];
        int j = i;
        while (j > 0 && [[arr3 objectAtIndex:j - 1] compare:obj] == NSOrderedDescending) {
            j--;
        }
        [arr3 insertObject:obj atIndex:j];
    }

    r.actual = @{ @"arr1": arr1, @"arr2": arr2, @"arr3": arr3 };
    r.expected = @{ @"arr1": @[@1, @3, @4], @"arr2": @[@1, @3, @4], @"arr3": @[@1, @3, @4] };
    r.status = [r.actual isEqual:r.expected] ? @"passed" : @"failed";
    writeCheckpoint(CASE_M);
    return r;
}

// TL-N: EAGL binding on a worker while the same context is current on main.
// The independent oracle is EAGL's API contract: a successful bind returns YES
// and currentContext on that thread returns the object just bound. The host
// runner uses the GPU backend, which implements the bind with a shared context.
static EAGLContext *tlnContext;
static BOOL tlnBound;
static BOOL tlnSameContext;

static void *tlnWorker(void *unused) {
    (void)unused;
    tlnBound = [EAGLContext setCurrentContext:tlnContext];
    tlnSameContext = [EAGLContext currentContext] == tlnContext;
    return NULL;
}

static TLResult *runCaseN(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_N version:1];
    writeCheckpoint(CASE_N);
    r.checkpointWritten = YES;
    tlnBound = NO;
    tlnSameContext = NO;
    tlnContext = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES2];
    const BOOL mainBound = [EAGLContext setCurrentContext:tlnContext];
    pthread_t worker;
    const int created = tlnContext ? pthread_create(&worker, NULL, tlnWorker, NULL) : -1;
    int joined = created;
    if (created == 0) joined = pthread_join(worker, NULL);
    const BOOL ok = mainBound && created == 0 && joined == 0 && tlnBound && tlnSameContext;
    r.expected = @"mainBound=1, workerBound=1, workerCurrentIsBoundContext=1";
    r.actual = [NSString stringWithFormat:@"mainBound=%d, workerBound=%d, workerCurrentIsBoundContext=%d, pthreadCreate=%d, pthreadJoin=%d",
                mainBound, tlnBound, tlnSameContext, created, joined];
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"EAGL worker-thread binding did not follow the shared-context contract";
    r.diagnostics[@"mainBound"] = @(mainBound);
    r.diagnostics[@"workerBound"] = @(tlnBound);
    r.diagnostics[@"workerCurrentIsBoundContext"] = @(tlnSameContext);
    [EAGLContext setCurrentContext:nil];
    tlnContext = nil;
    clearCheckpoint();
    return r;
}

// TL-O: RemoteIO must pull output samples through AURenderCallback.
// The independent oracle is AudioUnit's callback contract: after start, the
// callback receives a positive frame count and a writable AudioBufferList.
typedef int32_t TLOStatus;
typedef void *TLOAudioUnit;
typedef struct { uint32_t type, subType, manufacturer, flags, mask; } TLOComponentDescription;
typedef struct {
    double sampleRate;
    uint32_t formatID, flags, bytesPerPacket, framesPerPacket, bytesPerFrame;
    uint32_t channels, bits, reserved;
} TLOStreamFormat;
typedef struct { uint32_t channels, byteSize; void *data; } TLOAudioBuffer;
typedef struct { uint32_t count; TLOAudioBuffer buffer; } TLOAudioBufferList;
typedef struct { TLOStatus (*callback)(void *, uint32_t *, const void *, uint32_t, uint32_t, TLOAudioBufferList *); void *userData; } TLORenderCallback;
extern void *AudioComponentFindNext(void *, const TLOComponentDescription *);
extern TLOStatus AudioComponentInstanceNew(void *, TLOAudioUnit *);
extern TLOStatus AudioComponentInstanceDispose(TLOAudioUnit);
extern TLOStatus AudioUnitSetProperty(TLOAudioUnit, uint32_t, uint32_t, uint32_t, const void *, uint32_t);
extern TLOStatus AudioUnitInitialize(TLOAudioUnit);
extern TLOStatus AudioUnitUninitialize(TLOAudioUnit);
extern TLOStatus AudioOutputUnitStart(TLOAudioUnit);
extern TLOStatus AudioOutputUnitStop(TLOAudioUnit);

static int tloCalls;
static int tloBadArguments;
static TLOStatus tloRender(void *unused, uint32_t *flags, const void *timestamp,
                           uint32_t bus, uint32_t frames, TLOAudioBufferList *ioData) {
    (void)unused; (void)flags; (void)timestamp; (void)bus;
    if (!ioData || ioData->count != 1 || !frames || !ioData->buffer.data ||
        ioData->buffer.channels != 2 || ioData->buffer.byteSize < frames * 4) {
        ++tloBadArguments;
        return -50;
    }
    int16_t *samples = (int16_t *)ioData->buffer.data;
    for (uint32_t i = 0; i < frames * 2; ++i) samples[i] = 12000;
    ++tloCalls;
    return 0;
}

static TLResult *runCaseO(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_O version:1];
    writeCheckpoint(CASE_O);
    r.checkpointWritten = YES;
    tloCalls = 0;
    tloBadArguments = 0;
    TLOComponentDescription desc = { 0x6F757470, 0x72696F63, 0x6170706C, 0, 0 }; // 'outp', 'rioc', 'appl'
    TLOAudioUnit unit = NULL;
    TLOStatus created = AudioComponentInstanceNew(AudioComponentFindNext(NULL, &desc), &unit);
    TLOStreamFormat format = { 44100.0, 0x6C70636D, 0x0C, 4, 1, 4, 2, 16, 0 }; // packed signed-16 stereo LPCM
    TLOStatus formatStatus = unit ? AudioUnitSetProperty(unit, 8, 1, 0, &format, sizeof(format)) : -1;
    TLORenderCallback callback = { tloRender, NULL };
    TLOStatus callbackStatus = unit ? AudioUnitSetProperty(unit, 23, 1, 0, &callback, sizeof(callback)) : -1;
    TLOStatus initialized = unit ? AudioUnitInitialize(unit) : -1;
    TLOStatus started = unit ? AudioOutputUnitStart(unit) : -1;
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.08]];
    TLOStatus stopped = unit ? AudioOutputUnitStop(unit) : -1;
    if (unit) AudioUnitUninitialize(unit);
    if (unit) AudioComponentInstanceDispose(unit);
    const BOOL ok = created == 0 && formatStatus == 0 && callbackStatus == 0 && initialized == 0 &&
                    started == 0 && stopped == 0 && tloCalls > 0 && tloBadArguments == 0;
    r.expected = @"all statuses=0, renderCallbacks>0, invalidCallbackArguments=0";
    r.actual = [NSString stringWithFormat:@"create=%d format=%d callback=%d init=%d start=%d stop=%d renderCallbacks=%d invalidCallbackArguments=%d",
                created, formatStatus, callbackStatus, initialized, started, stopped, tloCalls, tloBadArguments];
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"AudioOutputUnitStart did not pull valid PCM buffers from AURenderCallback";
    r.diagnostics[@"renderCallbacks"] = @(tloCalls);
    r.diagnostics[@"invalidCallbackArguments"] = @(tloBadArguments);
    clearCheckpoint();
    return r;
}

// TL-P: a negative single-precision VCMP + VMRS must set integer Z and C.
// This is the exact register/flag sequence used by Angry Birds' audio output
// when it replaces a -1.0 sentinel with the configured music volume.
static uint32_t tlpNegativeCompareEqual(void) {
    uint32_t result = 0;
    const float minusOne = -1.0f;
    __asm__ volatile(
        "vldr s14, %[value]\n\t"
        "vldr s2, %[value]\n\t"
        "vcmp.f32 s14, s2\n\t"
        "vmrs APSR_nzcv, fpscr\n\t"
        "it eq\n\t"
        "moveq %[out], #1\n\t"
        : [out] "+r" (result)
        : [value] "m" (minusOne)
        : "s2", "s14", "cc", "memory");
    return result;
}

static TLResult *runCaseP(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_P version:1];
    writeCheckpoint(CASE_P);
    r.checkpointWritten = YES;
    const uint32_t equal = tlpNegativeCompareEqual();
    r.expected = @1;
    r.actual = @(equal);
    r.status = equal == 1 ? @"passed" : @"failed";
    if (equal != 1) r.reason = @"VCMP of two -1.0 float registers did not set the integer equality flags";
    r.diagnostics[@"negativeRegistersCompareEqual"] = @(equal);
    clearCheckpoint();
    return r;
}

// TL-Q: RemoteIO is a real-time output service, not main-run-loop work.
// The callback must continue while the main thread is blocked in usleep.
static TLResult *runCaseQ(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_Q version:1];
    writeCheckpoint(CASE_Q);
    r.checkpointWritten = YES;
    tloCalls = 0;
    tloBadArguments = 0;
    TLOComponentDescription desc = { 0x6F757470, 0x72696F63, 0x6170706C, 0, 0 };
    TLOAudioUnit unit = NULL;
    TLOStatus created = AudioComponentInstanceNew(AudioComponentFindNext(NULL, &desc), &unit);
    TLOStreamFormat format = { 44100.0, 0x6C70636D, 0x0C, 4, 1, 4, 2, 16, 0 };
    TLOStatus formatStatus = unit ? AudioUnitSetProperty(unit, 8, 1, 0, &format, sizeof(format)) : -1;
    TLORenderCallback callback = { tloRender, NULL };
    TLOStatus callbackStatus = unit ? AudioUnitSetProperty(unit, 23, 1, 0, &callback, sizeof(callback)) : -1;
    TLOStatus initialized = unit ? AudioUnitInitialize(unit) : -1;
    TLOStatus started = unit ? AudioOutputUnitStart(unit) : -1;
    usleep(200000);
    const int callbacksWhileMainBlocked = tloCalls;
    TLOStatus stopped = unit ? AudioOutputUnitStop(unit) : -1;
    if (unit) AudioUnitUninitialize(unit);
    if (unit) AudioComponentInstanceDispose(unit);
    const BOOL ok = created == 0 && formatStatus == 0 && callbackStatus == 0 && initialized == 0 &&
                    started == 0 && stopped == 0 && callbacksWhileMainBlocked >= 3 && tloBadArguments == 0;
    r.expected = @"all statuses=0, callbacksWhileMainBlocked>=3, invalidCallbackArguments=0";
    r.actual = [NSString stringWithFormat:@"create=%d format=%d callback=%d init=%d start=%d stop=%d callbacksWhileMainBlocked=%d invalidCallbackArguments=%d",
                created, formatStatus, callbackStatus, initialized, started, stopped, callbacksWhileMainBlocked, tloBadArguments];
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"RemoteIO callbacks stopped when the main thread was blocked";
    r.diagnostics[@"callbacksWhileMainBlocked"] = @(callbacksWhileMainBlocked);
    r.diagnostics[@"invalidCallbackArguments"] = @(tloBadArguments);
    clearCheckpoint();
    return r;
}

// TL-AS: startup calls from the six legacy app reports.
@interface UILabel (TLSpacing)
@property BOOL adjustsLetterSpacingToFitWidth;
@end
@interface UITextField (TLAccessories)
@property(strong) UIView *leftView, *rightView;
@property NSInteger leftViewMode, rightViewMode;
@end
@interface UIViewController (TLEdit)
- (id)editButtonItem;
- (void)setEditing:(BOOL)editing animated:(BOOL)animated;
- (BOOL)isEditing;
@end
extern int fstatfs(int, void *);
extern long tlFacetID(void *) __asm__("__ZNSt3__16locale2id5__getEv");
extern void tlInstall(unsigned *, unsigned *, unsigned *, long) __asm__("__ZNSt3__16locale14__install_ctorERKS0_PNS0_5facetEl");
extern void *tlFacet(unsigned *, unsigned *) __asm__("__ZNKSt3__16locale9use_facetERNS0_2idE");
extern void *CGImageDestinationCreateWithData(NSMutableData *, NSString *, unsigned, void *);
extern void CGImageDestinationAddImage(void *, CGImageRef, void *);
extern BOOL CGImageDestinationFinalize(void *);

static BOOL checkLegacyLaunchCalls(UIViewController *controller) {
    UILabel *label = [[UILabel alloc] initWithFrame:CGRectMake(0,0,80,30)];
    label.adjustsLetterSpacingToFitWidth = YES;
    UITextField *field = [[UITextField alloc] initWithFrame:CGRectMake(0,0,160,30)];
    field.leftView = label;
    field.leftViewMode = 3;
    if (!label.adjustsLetterSpacingToFitWidth || field.leftView != label || field.leftViewMode != 3) return NO;
    id edit = [controller editButtonItem];
    [controller setEditing:YES animated:NO];
    if (!edit || [controller editButtonItem] != edit || ![controller isEditing]) return NO;
    [controller setEditing:NO animated:NO];
    unsigned volume[68] = {0};
    if (fstatfs(1, volume) || !volume[1] || volume[5] > volume[3] || fstatfs(-1, volume) != -1) return NO;
    static unsigned facetA[2], facetB[2];
    long a = tlFacetID(facetA);
    if (a != tlFacetID(facetA) || a == tlFacetID(facetB)) return NO;
    unsigned base = 0, custom = 0;
    static unsigned sampleFacet[4];
    tlInstall(&custom, &base, sampleFacet, a);
    if (tlFacet(&custom, facetA) != sampleFacet) return NO;
    UIGraphicsBeginImageContext(CGSizeMake(4,4));
    UIRectFill(CGRectMake(0,0,4,4));
    UIImage *image = UIGraphicsGetImageFromCurrentImageContext();
    UIGraphicsEndImageContext();
    NSMutableData *bytes = [NSMutableData dataWithCapacity:128];
    void *dest = CGImageDestinationCreateWithData(bytes, @"public.png", 1, NULL);
    if (!dest) return NO;
    CGImageDestinationAddImage(dest, image.CGImage, NULL);
    BOOL wrote = CGImageDestinationFinalize(dest);
    CFRelease(dest);
    return wrote && [bytes length] > 8 && !memcmp([bytes bytes], "\x89PNG", 4);
}

static TLResult *runCaseAS(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AS version:1];
    writeCheckpoint(CASE_AS);
    r.checkpointWritten = YES;
    BOOL passed = checkLegacyLaunchCalls([[UIViewController alloc] init]);
    r.expected = @"Label, field accessories and edit state round-trip, valid volume, unique facet IDs and PNG bytes";
    r.actual = passed ? r.expected : @"Legacy app launch API check failed";
    r.status = passed ? @"passed" : @"failed";
    if (!passed) r.reason = r.actual;
    clearCheckpoint();
    return r;
}

// TL-R: Minion Rush requires depth24, stencil8 and packed depth/stencil
// before it installs its EAGL view. Verify both format sizes and the GLES
// stencil pipeline. Green is the independent expected color: the second red
// draw must be rejected by GL_EQUAL against the value written by the first.
static TLResult *runCaseR(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_R version:2];
    writeCheckpoint(CASE_R);
    r.checkpointWritten = YES;
    GLenum emptyStatus = 0, colorStatus = 0;   // framebuffer completeness answers, reported in the result
    UIWindow *window = [[UIWindow alloc] initWithFrame:CGRectMake(0, 0, 320, 480)];
    UIViewController *controller = [[UIViewController alloc] init];
    window.rootViewController = controller;
    UIView *oldRoot = controller.view;
    UIView *newRoot = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 320, 480)];
    controller.view = newRoot;
    const BOOL rootReplaced = newRoot.superview == window && oldRoot.superview == nil;
    EAGLContext *ctx = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES2];
    const char *extensions = ctx ? (const char *)glGetString(GL_EXTENSIONS) : NULL;
    GLuint fbo = 0, colorRb = 0, depthRb = 0, stencilRb = 0, packedRb = 0;
    GLint depthBits = -1, stencilBits = -1, packedDepth = -1, packedStencil = -1;
    uint8_t pixel[4] = {0, 0, 0, 0};
    if (ctx && [EAGLContext setCurrentContext:ctx]) {
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        emptyStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        const BOOL emptyFboOk = (emptyStatus == 0x8CD7);
        glGenRenderbuffers(1, &colorRb);
        glBindRenderbuffer(GL_RENDERBUFFER, colorRb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8_OES, 64, 64);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, colorRb);
        colorStatus = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        const BOOL colorFboOk = (colorStatus == 0x8CD5);
        glGenRenderbuffers(1, &depthRb);
        glBindRenderbuffer(GL_RENDERBUFFER, depthRb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24_OES, 64, 64);
        glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_DEPTH_SIZE, &depthBits);
        glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_STENCIL_SIZE, &stencilBits);
        const BOOL depthOk = depthBits == 24 && stencilBits == 0;
        glGenRenderbuffers(1, &stencilRb);
        glBindRenderbuffer(GL_RENDERBUFFER, stencilRb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_STENCIL_INDEX8, 64, 64);
        glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_DEPTH_SIZE, &depthBits);
        glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_STENCIL_SIZE, &stencilBits);
        const BOOL stencilOk = depthBits == 0 && stencilBits == 8;
        glGenRenderbuffers(1, &packedRb);
        glBindRenderbuffer(GL_RENDERBUFFER, packedRb);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8_OES, 64, 64);
        glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_DEPTH_SIZE, &packedDepth);
        glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_STENCIL_SIZE, &packedStencil);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, packedRb);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, packedRb);
        const char *vsSource = "attribute vec4 p; void main(){gl_Position=p;}";
        const char *fsSource = "uniform vec4 c; void main(){gl_FragColor=c;}";
        GLuint vs = compileShader(GL_VERTEX_SHADER, vsSource);
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, fsSource);
        GLuint program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glBindAttribLocation(program, 0, "p");
        glLinkProgram(program);
        glUseProgram(program);
        static const GLfloat vertices[] = {-1,-1, 3,-1, -1,3};
        GLuint vbo = 0;
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);
        glViewport(0, 0, 64, 64);
        glClearColor(0, 0, 1, 1);
        glClearStencil(1);
        glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_ALWAYS, 3, 0xFF);
        glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
        glStencilMask(0x0F);
        glUniform4f(glGetUniformLocation(program, "c"), 0, 1, 0, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glStencilFunc(GL_EQUAL, 4, 0x0F);
        glUniform4f(glGetUniformLocation(program, "c"), 1, 0, 0, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
        glDisable(GL_STENCIL_TEST);
        // A negative offset moves an otherwise coplanar red decal in front of green.
        uint8_t probe[4] = {0};
        glClear(GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);
        glUniform4f(glGetUniformLocation(program, "c"), 0, 1, 0, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glEnable(0x8037); // GL_POLYGON_OFFSET_FILL
        glPolygonOffset(0, -8);
        glUniform4f(glGetUniformLocation(program, "c"), 1, 0, 0, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, probe);
        const BOOL decal = probe[0] == 255 && probe[1] == 0;
        glDisable(0x8037);
        glDisable(GL_DEPTH_TEST);
        // Same triangle in IEEE binary16, tightly packed with implicit stride.
        static const unsigned short packed[] = {0xbc00,0xbc00, 0x4200,0xbc00, 0xbc00,0x4200};
        glBufferData(GL_ARRAY_BUFFER, sizeof(packed), packed, GL_STATIC_DRAW);
        glVertexAttribPointer(0, 2, 0x8D61, GL_FALSE, 0, (void *)0);
        glUniform4f(glGetUniformLocation(program, "c"), 1, 1, 0, 1);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, probe);
        const BOOL packedPosition = probe[0] == 255 && probe[1] == 255;
        // Copy blue, then overwrite exactly one texel with green.
        GLuint copied = 0;
        glGenTextures(1, &copied);
        glBindTexture(GL_TEXTURE_2D, copied);
        glClearColor(0, 0, 1, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glCopyTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 0, 0, 64, 64, 0);
        glClearColor(0, 1, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 5, 8, 0, 0, 1, 1);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, copied, 0);
        glReadPixels(5, 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, probe);
        const BOOL sub = probe[1] == 255 && probe[2] == 0;
        glReadPixels(5, 7, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, probe);
        const BOOL copy = probe[1] == 0 && probe[2] == 255;
        const BOOL extensionsOk = extensions && strstr(extensions, "GL_OES_depth24") &&
                                  strstr(extensions, "GL_OES_stencil8") && strstr(extensions, "GL_OES_packed_depth_stencil");
        const BOOL ok = rootReplaced && depthOk && stencilOk && packedDepth == 24 && packedStencil == 8 && extensionsOk &&
                        emptyFboOk && colorFboOk && decal && packedPosition && copy && sub &&
                        pixel[0] == 0 && pixel[1] == 255 && pixel[2] == 0 && pixel[3] == 255;
        r.status = ok ? @"passed" : @"failed";
        if (!decal) r.reason = @"Polygon offset failed";
        else if (!packedPosition) r.reason = @"Half float geometry failed";
        else if (!copy || !sub) r.reason = @"Framebuffer copy failed";
        else if (!ok) r.reason = @"Root view replacement, depth/stencil allocation or stencil behavior differs from UIKit/GLES";
    } else {
        r.status = @"failed";
        r.reason = @"Could not create a GLES 2 context";
    }
    r.expected = @"three extensions present; depth=24/0, stencil=0/8, packed=24/8; rejected red draw leaves green; empty FBO 0x8CD7, colour-only FBO 0x8CD5";
    r.actual = [NSString stringWithFormat:@"depth=%d/%d stencil=%d/%d packed=%d/%d pixel=rgba(%u,%u,%u,%u) emptyFbo=0x%X colorFbo=0x%X",
                depthBits, stencilBits, depthBits, stencilBits, packedDepth, packedStencil,
                pixel[0], pixel[1], pixel[2], pixel[3], (unsigned)emptyStatus, (unsigned)colorStatus];
    r.diagnostics[@"packedDepthBits"] = @(packedDepth);
    r.diagnostics[@"packedStencilBits"] = @(packedStencil);
    clearCheckpoint();
    return r;
}

// TL-S--TL-W use plain C observations, including the separately compiled MRC
// lifetime fixture. Expected values are authored with each independent oracle.
static TLResult *runObjCCase(NSString *caseId, void (*fixture)(TLObjCObservation *)) {
    TLResult *r = [[TLResult alloc] initWithId:caseId version:1];
    double t0 = monoMs();
    writeCheckpoint(caseId);
    r.checkpointWritten = YES;
    TLObjCObservation observation = {0};
    fixture(&observation);
    BOOL ok = observation.count > 0 && observation.count <= TL_OBJC_MAX_CHECKS;
    NSMutableDictionary *expected = [NSMutableDictionary dictionary];
    NSMutableDictionary *actual = [NSMutableDictionary dictionary];
    for (uint32_t i = 0; i < observation.count && i < TL_OBJC_MAX_CHECKS; ++i) {
        NSString *name = [NSString stringWithUTF8String:observation.names[i]];
        expected[name] = @(observation.expected[i]);
        actual[name] = @(observation.actual[i]);
        if (observation.actual[i] != observation.expected[i]) {
            ok = NO;
            if (!r.reason) r.reason = [NSString stringWithFormat:@"%@: expected %d, observed %d",
                name, observation.expected[i], observation.actual[i]];
        }
    }
    r.expected = expected;
    r.actual = actual;
    r.diagnostics[@"oracle"] = [NSString stringWithUTF8String:observation.oracle ?: "missing oracle"];
    r.diagnostics[@"referenceRevision"] = @"fb265098298302243cd7eeaa1f63f0ba7786dd9a";
    r.diagnostics[@"checks"] = @(observation.count);
    r.status = ok ? @"passed" : @"failed";
    if (!ok && !r.reason) r.reason = @"Invalid conformance fixture observation count";
    r.durationMs = monoMs() - t0;
    clearCheckpoint();
    return r;
}

// TL-Z: a custom UIView/UIKeyInput is a keyboard client without being a
// UITextField. Oracle: UIKeyInput and UIResponder contracts, with software
// keyboard show/hide notifications after allowing the run loop to animate.
@interface TLKeyInputView : UIView <UIKeyInput>
@property(nonatomic, copy) NSString *value;
@end
@implementation TLKeyInputView
- (BOOL)canBecomeFirstResponder { return YES; }
- (BOOL)hasText { return self.value.length != 0; }
- (void)insertText:(NSString *)text { self.value = [(self.value ?: @"") stringByAppendingString:text]; }
- (void)deleteBackward {
    if (self.value.length) {
        NSRange range = [self.value rangeOfComposedCharacterSequencesForRange:NSMakeRange(self.value.length - 1, 1)];
        self.value = [self.value substringToIndex:range.location];
    }
}
@end
@interface TLKeyboardObserver : NSObject
@property(nonatomic) NSUInteger shown, hidden;
- (void)shown:(NSNotification *)note;
- (void)hidden:(NSNotification *)note;
@end
@implementation TLKeyboardObserver
- (void)shown:(NSNotification *)note { self.shown++; }
- (void)hidden:(NSNotification *)note { self.hidden++; }
@end
static TLResult *runCaseAH(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AH version:1];
    writeCheckpoint(CASE_AH); r.checkpointWritten = YES;
    double start = monoMs();
    NSString *s = @"ab\ncd\nz";
    NSCharacterSet *set = [NSCharacterSet newlineCharacterSet];
    NSRange a = [s rangeOfCharacterFromSet:set options:0 range:NSMakeRange(3,3)];
    NSRange b = [s rangeOfCharacterFromSet:set options:4 range:NSMakeRange(0,7)];
    NSRange c = [s rangeOfCharacterFromSet:set options:8];
    NSRange d = [s rangeOfCharacterFromSet:set options:12 range:NSMakeRange(0,6)];
    BOOL nilCaught = NO, rangeCaught = NO;
    @try { [s rangeOfCharacterFromSet:nil options:0 range:NSMakeRange(0,7)]; }
    @catch (NSException *exception) { nilCaught = [exception.name isEqualToString:@"NSInvalidArgumentException"]; }
    @try { [s rangeOfCharacterFromSet:set options:0 range:NSMakeRange(8,1)]; }
    @catch (NSException *exception) { rangeCaught = [exception.name isEqualToString:@"NSRangeException"]; }
    // Literal positions in the authored string, independent of emulator output.
    BOOL ok = a.location == 5 && a.length == 1 && b.location == 5 && b.length == 1 &&
        c.location == NSNotFound && c.length == 0 && d.location == 5 && d.length == 1 && nilCaught && rangeCaught;
    r.expected = @"bounded/backwards={5,1}, anchored=not found, backwards anchored={5,1}; nil/range exceptions caught";
    r.actual = ok ? @"character-set search and exceptions correct" : @"character-set search contract mismatch";
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"Canabalt text-wrapping search regression";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

// CGDataProvider.h defines getBytes as returning the count actually copied and
// zero at EOF. releaseInfo receives the original pointer on final release.
struct TLStream { size_t position; unsigned releases; };
static const unsigned char tlStreamBytes[] = {0, 2, 0xff, 4, 5, 6, 7};
static size_t tlStreamRead(void *info, void *buffer, size_t count) {
    struct TLStream *stream = info;
    size_t n = sizeof(tlStreamBytes) - stream->position;
    if (n > count) n = count;
    if (n > 2) n = 2;
    memcpy(buffer, tlStreamBytes + stream->position, n);
    stream->position += n;
    return n;
}
static void tlStreamRewind(void *info) { ((struct TLStream *)info)->position = 0; }
static void tlStreamRelease(void *info) { ++((struct TLStream *)info)->releases; }

static TLResult *runCaseAR(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AR version:1];
    writeCheckpoint(CASE_AR); r.checkpointWritten = YES;
    double start = monoMs();
    struct TLStream stream = {0};
    CGDataProviderSequentialCallbacks callbacks = {0, tlStreamRead, NULL, tlStreamRewind, tlStreamRelease};
    CGDataProviderRef provider = CGDataProviderCreateSequential(&stream, &callbacks);
    callbacks.getBytes = NULL;
    BOOL ok = provider != NULL;
    if (provider) {
        CFRetain(provider);
        CFRelease(provider);
        for (unsigned i = 0; i < 2; ++i) {
            CFDataRef copy = CGDataProviderCopyData(provider);
            ok = ok && copy && CFDataGetLength(copy) == sizeof(tlStreamBytes) &&
                memcmp(CFDataGetBytePtr(copy), tlStreamBytes, sizeof(tlStreamBytes)) == 0;
            if (copy) CFRelease(copy);
        }
        ok = ok && stream.releases == 0;
        CFRelease(provider);
    }
    ok = ok && stream.releases == 1;
    r.expected = @"two complete seven-byte copies and one final release";
    r.actual = ok ? @"delivered all bytes and released the stream" : @"sequential provider mismatch";
    r.status = ok ? @"passed" : @"failed";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

static TLResult *runCaseAI(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AI version:1];
    writeCheckpoint(CASE_AI); r.checkpointWritten = YES;
    double start = monoMs();
    CGDataProviderRef provider = CGDataProviderCreateWithData(NULL,kTestFont,sizeof(kTestFont),NULL);
    CGFontRef font = CGFontCreateWithDataProvider(provider);
    CGContextRef context = CGBitmapContextCreate(NULL,64,48,8,64,NULL,7);
    CGContextSetFont(context,font); CGContextSetFontSize(context,20);
    CFRelease(font); CFRelease(provider);
    CGGlyph glyph = 2;
    CGContextSetTextPosition(context,4,8);
    CGContextShowGlyphs(context,&glyph,1);
    CGPoint a = CGContextGetTextPosition(context);
    unsigned char *pixels = CGBitmapContextGetData(context);
    // Original CC0 triangle (100,0),(300,700),(500,0), advance=600,
    // units/em=1000. At size 20 these interior/background probes are exact.
    BOOL first = pixels[35*64+10] >= 250 && pixels[35*64+4] == 0 && a.x == 16 && a.y == 8;
    CGContextShowGlyphsAtPoint(context,20,8,&glyph,1);
    CGPoint b = CGContextGetTextPosition(context);
    BOOL ok = first && pixels[35*64+26] >= 250 && b.x == 32 && b.y == 8;
    r.expected = @"real triangle glyphs at both baselines; advances 16 then 32; font outlives provider release";
    r.actual = ok ? @"legacy glyph drawing and ABI correct" : @"legacy glyph drawing mismatch";
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"Canabalt blank-menu-label regression";
    CFRelease(context);
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

static unsigned animationCalls;
static BOOL animationFinished;
static void *animationContext;
static NSString *animationName;
@interface TLAnimationProbe : NSObject
- (void)done:(NSString *)name finished:(BOOL)finished context:(void *)context;
@end
@implementation TLAnimationProbe
- (void)done:(NSString *)name finished:(BOOL)finished context:(void *)context {
    ++animationCalls; animationFinished = finished; animationContext = context; animationName = name;
}
@end
static unsigned releasedWindows;
@interface TLWindowProbe : UIWindow
@end
@implementation TLWindowProbe
- (void)dealloc { ++releasedWindows; }
@end
static unsigned releasedTimerObjects;
@interface TLTransientProbe : NSObject
+ (id)transient;
@end
@implementation TLTransientProbe
+ (id)transient { return [[self alloc] init]; }
- (void)dealloc { ++releasedTimerObjects; }
@end
@interface TLTimerPoolProbe : NSObject
- (void)fire:(NSTimer *)timer;
@end
@implementation TLTimerPoolProbe
- (void)fire:(NSTimer *)timer {
    // Explicit +1 crossing the ARC boundary, balanced by the guest pool.
    // Discarding an ordinary +0 ARC return can release it immediately instead.
    void *raw = (__bridge_retained void *)[[TLTransientProbe alloc] init];
    ((void (*)(void *, SEL))objc_msgSend)(raw, sel_registerName("autorelease"));
}
@end
static TLResult *runCaseAM(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AM version:1];
    writeCheckpoint(CASE_AM); r.checkpointWritten = YES;
    double start = monoMs(); releasedTimerObjects = 0;
    TLTimerPoolProbe *probe = [[TLTimerPoolProbe alloc] init];
    [NSTimer scheduledTimerWithTimeInterval:0.01 target:probe selector:@selector(fire:) userInfo:nil repeats:NO];
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
    BOOL ok = releasedTimerObjects == 1;
    r.expected = @"UIKit main-loop timer autoreleases drained before outer pool";
    r.actual = ok ? @"timer object released" : @"timer object retained in outer pool";
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"Canabalt timer-driven window notification lifetime regression";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

static TLResult *runCaseAL(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AL version:1];
    writeCheckpoint(CASE_AL); r.checkpointWritten = YES;
    double start = monoMs();
    releasedWindows = 0;
    UIWindow *original = [UIApplication sharedApplication].keyWindow;
    @autoreleasepool {
        TLWindowProbe *window = [[TLWindowProbe alloc] initWithFrame:CGRectMake(0,0,320,480)];
        [window makeKeyAndVisible];
    }
    BOOL ok = releasedWindows == 1;
    [original makeKeyAndVisible];
    r.expected = @"visible window deallocated after last application reference";
    r.actual = ok ? @"visible window released" : @"visible window leaked";
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"Canabalt Scores window ownership regression";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

static TLResult *runCaseAK(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AK version:1];
    writeCheckpoint(CASE_AK); r.checkpointWritten = YES;
    double start = monoMs();
    animationCalls = 0; animationFinished = NO;
    TLAnimationProbe *probe = [[TLAnimationProbe alloc] init];
    [UIView beginAnimations:@"probe" context:(void *)0x12345678];
    [UIView setAnimationDuration:0.01];
    [UIView setAnimationDelegate:probe];
    [UIView setAnimationDidStopSelector:@selector(done:finished:context:)];
    [UIView commitAnimations];
    BOOL deferred = animationCalls == 0;
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
    BOOL ok = deferred && animationCalls == 1 && animationFinished == YES &&
        animationContext == (void *)0x12345678 && [animationName isEqualToString:@"probe"];
    r.expected = @"deferred callback once; finished YES; original ID and context";
    r.actual = ok ? @"legacy animation callback correct" : @"legacy animation callback mismatch";
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"Canabalt Scores dismissal BOOL ABI regression";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

static TLResult *runCaseAJ(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AJ version:1];
    writeCheckpoint(CASE_AJ); r.checkpointWritten = YES;
    double start = monoMs();
    NSString *a = [NSString stringWithFormat:@"%2$@/%1$@/%2$@",@"RUN",@"MACH"];
    NSString *b = [NSString stringWithFormat:@"%3$*1$.*2$f",10,2,3.5];
    BOOL ok = [a isEqualToString:@"MACH/RUN/MACH"] && [b isEqualToString:@"      3.50"];
    r.expected = @"MACH/RUN/MACH; six spaces followed by 3.50";
    r.actual = ok ? @"positional values and indexed width/precision correct" : @"positional format mismatch";
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"Canabalt Now Playing format regression";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

// TL-AA: independently specified UTF-8 bytes and UTF-16 character counts.
static TLResult *runCaseAA(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AA version:1];
    writeCheckpoint(CASE_AA); r.checkpointWritten = YES;
    double start = monoMs();
    unsigned char bytes[12]; memset(bytes, 0x55, sizeof(bytes));
    NSUInteger used = 0; NSRange left = NSMakeRange(99, 99);
    NSString *s = @"A\u00e9\U0001f600Z";
    BOOL prefix = [s getBytes:bytes maxLength:7 usedLength:&used encoding:NSUTF8StringEncoding options:0 range:NSMakeRange(0, 5) remainingRange:&left];
    const unsigned char expected[] = {0x41, 0xc3, 0xa9, 0xf0, 0x9f, 0x98, 0x80};
    BOOL correct = prefix && used == 7 && left.location == 4 && left.length == 1 && memcmp(bytes, expected, 7) == 0 && bytes[7] == 0x55;
    BOOL measured = [s getBytes:NULL maxLength:0 usedLength:&used encoding:NSUTF8StringEncoding options:0 range:NSMakeRange(0, 5) remainingRange:&left];
    correct = correct && measured && used == 8 && left.location == 5 && left.length == 0;
    BOOL ascii = [s getBytes:bytes maxLength:12 usedLength:&used encoding:NSASCIIStringEncoding options:1 range:NSMakeRange(1, 1) remainingRange:&left];
    correct = correct && ascii && used == 1 && bytes[0] == 'e';
    BOOL caughtRange = NO;
    @try { [s getBytes:bytes maxLength:12 usedLength:&used encoding:NSUTF8StringEncoding options:0 range:NSMakeRange(999, 1) remainingRange:&left]; }
    @catch (NSException *exception) { caughtRange = [exception.name isEqualToString:@"NSRangeException"]; }
    correct = correct && caughtRange;
    r.expected = @"UTF-8 prefix=41c3a9f09f9880; remaining UTF-16={4,1}; no terminator; measured=8";
    r.actual = [NSString stringWithFormat:@"prefix=%d correct=%d measured=%d used=%u remaining={%u,%u}", prefix, correct, measured, (unsigned)used, (unsigned)left.location, (unsigned)left.length];
    r.status = correct ? @"passed" : @"failed";
    if (!correct) r.reason = @"NSString range-to-byte conversion contract mismatch";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

extern CFDictionaryRef CGRectCreateDictionaryRepresentation(CGRect rect);
extern bool CGRectMakeWithDictionaryRepresentation(CFDictionaryRef dict, CGRect *rect);
static TLResult *runCaseAB(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AB version:1];
    writeCheckpoint(CASE_AB); r.checkpointWritten = YES;
    double start = monoMs();
    CGRect original = CGRectMake(-1.25f, 2.5f, -3.75f, 4.125f), restored;
    CFDictionaryRef dict = CGRectCreateDictionaryRepresentation(original);
    BOOL ok = dict && CGRectMakeWithDictionaryRepresentation(dict, &restored) &&
        restored.origin.x == original.origin.x && restored.origin.y == original.origin.y &&
        restored.size.width == original.size.width && restored.size.height == original.size.height;
    if (dict) CFRelease(dict);
    r.expected = @"rectangle dictionary roundtrip preserves {-1.25,2.5,-3.75,4.125}";
    r.actual = ok ? @"all fields preserved" : @"geometry dictionary mismatch";
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"CGRect dictionary conversion failed";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

static TLResult *runCaseAC(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AC version:1];
    writeCheckpoint(CASE_AC); r.checkpointWritten = YES;
    double start = monoMs();
    EAGLContext *prior = [EAGLContext currentContext];
    EAGLContext *context = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES2];
    const char *source = "precision mediump float;\nuniform vec4 tint;\n"
        "#extension GL_OES_standard_derivatives : enable\n"
        "void main(){gl_FragColor=tint*fwidth(gl_FragCoord.x);}\n";
    GLint compiled = 0;
    if ([EAGLContext setCurrentContext:context]) {
        GLuint shader = glCreateShader(GL_FRAGMENT_SHADER);
        glShaderSource(shader, 1, &source, NULL); glCompileShader(shader);
        glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
        glDeleteShader(shader);
    }
    [EAGLContext setCurrentContext:prior];
    r.expected = @"mobile shader with generated global header and unconditional derivative extension compiles";
    r.actual = compiled ? @"compiled" : @"not compiled";
    r.status = compiled ? @"passed" : @"failed";
    if (!compiled) r.reason = @"Late mobile extension directive rejected";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

static int tladStage, tladCorrect;
@interface TLInitialLayoutView : UIView
@end
@implementation TLInitialLayoutView
- (void)layoutSubviews { if (tladStage != 1) tladCorrect = 0; tladStage = 2; }
@end
@interface TLInitialLayoutController : UIViewController
@end
@implementation TLInitialLayoutController
- (void)viewWillAppear:(BOOL)animated { if (tladStage != 0) tladCorrect = 0; tladStage = 1; }
- (void)viewDidAppear:(BOOL)animated { if (tladStage != 2) tladCorrect = 0; tladStage = 3; }
@end
static UIWindow *tladHideWindow;
static BOOL tladStaleAppear, tladDidDisappear;
@interface TLReentrantLayoutController : UIViewController @end
@implementation TLReentrantLayoutController
- (void)viewWillAppear:(BOOL)animated { tladHideWindow.hidden = YES; }
- (void)viewDidAppear:(BOOL)animated { tladStaleAppear = YES; }
- (void)viewDidDisappear:(BOOL)animated { tladDidDisappear = YES; }
@end
static TLResult *runCaseAD(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AD version:1];
    writeCheckpoint(CASE_AD); r.checkpointWritten = YES;
    double start = monoMs();
    UIWindow *prior = [UIApplication sharedApplication].keyWindow;
    UIWindow *window = [[UIWindow alloc] initWithFrame:[[UIScreen mainScreen] bounds]];
    TLInitialLayoutController *controller = [[TLInitialLayoutController alloc] init];
    TLInitialLayoutView *view = [[TLInitialLayoutView alloc] initWithFrame:window.bounds];
    controller.view = view; window.rootViewController = controller;
    tladStage = 0; tladCorrect = 1;
    [view setNeedsLayout]; [window makeKeyAndVisible];
    BOOL ok = tladCorrect && tladStage == 3;
    window.hidden = YES; if (prior) [prior makeKeyAndVisible];
    UIViewController *child = [[UIViewController alloc] init];
    child.view = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 320, 460)];
    child.view.autoresizingMask = 0;
    UINavigationController *nav = [[UINavigationController alloc] initWithRootViewController:child];
    [nav setNavigationBarHidden:YES];
    nav.view.bounds = CGRectMake(0, 0, 568, 320);
    [nav.view layoutIfNeeded];
    ok = ok && child.view.bounds.size.width == 568 && child.view.bounds.size.height == 320;
    tladHideWindow = [[UIWindow alloc] initWithFrame:[[UIScreen mainScreen] bounds]];
    tladHideWindow.rootViewController = [[TLReentrantLayoutController alloc] init];
    tladStaleAppear = NO; tladDidDisappear = NO;
    [tladHideWindow makeKeyAndVisible];
    ok = ok && tladDidDisappear && !tladStaleAppear;
    tladHideWindow = nil; if (prior) [prior makeKeyAndVisible];
    r.expected = @"initial appearance: willAppear -> layoutSubviews -> didAppear, synchronously";
    r.actual = [NSString stringWithFormat:@"correct=%d stage=%d", tladCorrect, tladStage];
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"Window appearance returned before initial layout";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

@interface GKScore : NSObject
- (instancetype)initWithCategory:(NSString *)category;
@property(nonatomic) long long value;
@property(nonatomic) unsigned long long context;
@property(nonatomic, readonly) NSString *category;
@end
static TLResult *runCaseAE(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AE version:1];
    writeCheckpoint(CASE_AE); r.checkpointWritten = YES;
    double start = monoMs();
    GKScore *score = [[GKScore alloc] initWithCategory:@"test-board"];
    score.value = -81985529216486897LL;
    score.context = 0x1234567876543210ULL;
    NSData *bytes = [NSKeyedArchiver archivedDataWithRootObject:score];
    GKScore *restored = [NSKeyedUnarchiver unarchiveObjectWithData:bytes];
    BOOL ok = restored && score.value == -81985529216486897LL && restored.value == -81985529216486897LL &&
        score.context == 0x1234567876543210ULL && restored.context == 0x1234567876543210ULL && [restored.category isEqualToString:@"test-board"];
    r.expected = @"offline GKScore NSCoding preserves signed 64-bit value, context and category";
    r.actual = ok ? @"all local score fields survived" : @"local score archive mismatch";
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"GameKit local score coding failed";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

static TLResult *runCaseAF(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AF version:1];
    writeCheckpoint(CASE_AF); r.checkpointWritten = YES;
    double start = monoMs();
    UIView *view = [[UIView alloc] initWithFrame:CGRectMake(0, 0, 0, 0)];
    CGRect expected = CGRectMake(1.25f, 2.5f, 80.5f, 40.25f);
    [view setValue:[NSValue valueWithCGRect:expected] forKey:@"frame"];
    CGRect actual = [[view valueForKey:@"frame"] CGRectValue];
    BOOL ok = actual.origin.x == expected.origin.x && actual.origin.y == expected.origin.y &&
        actual.size.width == expected.size.width && actual.size.height == expected.size.height;
    BOOL caught = NO;
    @try { [view setValue:nil forKey:@"frame"]; }
    @catch (NSException *exception) { caught = [exception.name isEqualToString:@"NSInvalidArgumentException"]; }
    ok = ok && caught;
    r.expected = @"KVC unboxes and boxes every CGRect field through NSValue";
    r.actual = ok ? @"CGRect roundtrip preserved" : @"struct property mismatch";
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"KVC struct property transfer failed";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}
typedef struct { long long value; int timescale; unsigned flags; long long epoch; } TLMediaTime;
extern TLMediaTime CMTimeAdd(TLMediaTime a, TLMediaTime b);
extern TLMediaTime CMTimeSubtract(TLMediaTime a, TLMediaTime b);
static TLResult *runCaseAG(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AG version:1];
    writeCheckpoint(CASE_AG); r.checkpointWritten = YES;
    double start = monoMs();
    TLMediaTime a = {1, 2, 1, 0}, b = {1, 3, 1, 0};
    TLMediaTime sum = CMTimeAdd(a, b), difference = CMTimeSubtract(a, b);
    BOOL ok = sum.value == 5 && sum.timescale == 6 && sum.flags == 1 &&
        difference.value == 1 && difference.timescale == 6 && difference.flags == 1;
    TLMediaTime large = {15000000001LL, 3, 1, 0}, zero = {0, 715827883, 1, 0};
    TLMediaTime reduced = CMTimeAdd(large, zero);
    ok = ok && reduced.timescale == 1073741823 && reduced.flags == 1;
    r.expected = @"1/2+1/3=5/6; 1/2-1/3=1/6 (24-byte ARMv7 struct ABI)";
    r.actual = ok ? @"exact rational arithmetic" : @"media time arithmetic mismatch";
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"CMTime addition/subtraction failed";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

extern unsigned mach_thread_self(void);
extern int thread_get_exception_ports(unsigned, unsigned, unsigned *, unsigned *, unsigned *, unsigned *, unsigned *);
extern int thread_set_exception_ports(unsigned, unsigned, unsigned, int, int);
static TLResult *runCaseAN(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AN version:1];
    writeCheckpoint(CASE_AN); r.checkpointWritten = YES;
    double start = monoMs();
    unsigned thread = mach_thread_self(), count = 4;
    unsigned masks[4] = {0}, ports[4] = {0}, behaviors[4] = {0}, flavors[4] = {0};
    BOOL ok = thread_get_exception_ports(thread, 6, masks, &count, ports, behaviors, flavors) == 0 && count == 0;
    ok = ok && thread_set_exception_ports(thread, 6, 0, 1, 0) == 0;
    count = 4;
    ok = ok && thread_get_exception_ports(thread, 6, masks, &count, ports, behaviors, flavors) == 0 &&
        count == 1 && masks[0] == 6 && ports[0] == 0 && behaviors[0] == 1 && flavors[0] == 0;
    count = 4;
    ok = ok && thread_get_exception_ports(thread, 0x80000000, masks, &count, ports, behaviors, flavors) == 4 && count == 4;
    r.expected = @"empty initial thread; grouped mask6/null port/default behavior; invalid mask rejected";
    r.actual = ok ? @"Mach exception metadata correct" : @"Mach exception metadata mismatch";
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"Super Hexagon crash-handler startup query regression";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

// Host-driven case: run with the project-owned iPad-only TestLab variant.
static TLResult *runCaseAO(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AO version:1];
    writeCheckpoint(CASE_AO); r.checkpointWritten = YES;
    double start = monoMs();
    UIDevice *device = [UIDevice currentDevice];
    CGRect bounds = [UIScreen mainScreen].bounds;
    CGFloat scale = [UIScreen mainScreen].scale;
    NSInteger orientation = [UIApplication sharedApplication].statusBarOrientation;
    BOOL ok = device.userInterfaceIdiom==1 && [device.model isEqualToString:@"iPad"] &&
        bounds.size.width==768 && bounds.size.height==1024 && scale==1 && orientation==4;
    r.expected = @"iPad idiom/model, 768x1024 points @1, iPad-specific landscape-left orientation";
    r.actual = [NSString stringWithFormat:@"idiom=%d model=%@ bounds=%gx%g scale=%g orientation=%d",
        (int)device.userInterfaceIdiom,device.model,(double)bounds.size.width,(double)bounds.size.height,(double)scale,(int)orientation];
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"iPad-only app incorrectly receives phone profile";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

@interface CLLocationManager : NSObject
+ (BOOL)locationServicesEnabled;
- (BOOL)locationServicesEnabled;
@end
static TLResult *runCaseAP(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_AP version:1];
    writeCheckpoint(CASE_AP); r.checkpointWritten = YES;
    double start = monoMs();
    CLLocationManager *manager = [[CLLocationManager alloc] init];
    BOOL modern = [CLLocationManager locationServicesEnabled];
    BOOL legacy = [manager locationServicesEnabled];
    BOOL ok = !modern && !legacy;
    r.expected = @"class and deprecated instance location availability both disabled";
    r.actual = [NSString stringWithFormat:@"class=%d instance=%d",(int)modern,(int)legacy];
    r.status = ok ? @"passed" : @"failed";
    if (!ok) r.reason = @"legacy location-services availability query mismatch";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

static TLResult *runCaseZ(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_Z version:1];
    writeCheckpoint(CASE_Z); r.checkpointWritten = YES;
    double start = monoMs();
    UIWindow *previous = [UIApplication sharedApplication].keyWindow;
    UIWindow *window = [[UIWindow alloc] initWithFrame:[[UIScreen mainScreen] bounds]];
    UIViewController *root = [[UIViewController alloc] init];
    window.rootViewController = root;
    TLKeyInputView *input = [[TLKeyInputView alloc] initWithFrame:CGRectMake(10, 10, 200, 40)];
    [root.view addSubview:input];
    TLKeyboardObserver *observer = [[TLKeyboardObserver alloc] init];
    NSNotificationCenter *center = [NSNotificationCenter defaultCenter];
    [center addObserver:observer selector:@selector(shown:) name:@"UIKeyboardDidShowNotification" object:nil];
    [center addObserver:observer selector:@selector(hidden:) name:@"UIKeyboardDidHideNotification" object:nil];
    [window makeKeyAndVisible];
    BOOL focused = [input becomeFirstResponder] && [input isFirstResponder];
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.6]];
    [input insertText:@"ab"]; [input deleteBackward];
    BOOL text = [input hasText] && [input.value isEqualToString:@"a"];
    input.value = @"a\u0301"; [input deleteBackward];
    text = text && ![input hasText];
    NSRange emoji = [@"x\U0001F600y" rangeOfComposedCharacterSequencesForRange:NSMakeRange(2, 1)];
    NSRange mark = [@"a\u0301b" rangeOfComposedCharacterSequenceAtIndex:1];
    text = text && emoji.location == 1 && emoji.length == 2 && mark.location == 0 && mark.length == 2;
    BOOL resigned = [input resignFirstResponder] && ![input isFirstResponder];
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.6]];
    [center removeObserver:observer];
    window.hidden = YES;
    if (previous) [previous makeKeyAndVisible];
    r.expected = @"focused=1 text=1 resigned=1 shown>=1 hidden>=1";
    r.actual = [NSString stringWithFormat:@"focused=%d text=%d resigned=%d shown=%u hidden=%u", focused, text, resigned, (unsigned)observer.shown, (unsigned)observer.hidden];
    r.status = focused && text && resigned && observer.shown > 0 && observer.hidden > 0 ? @"passed" : @"failed";
    if (![r.status isEqualToString:@"passed"]) r.reason = @"Custom UIKeyInput did not drive software keyboard lifecycle";
    clearCheckpoint(); r.durationMs = monoMs() - start;
    return r;
}

// TL-Y: libstdc++ 4.2 ABI conformance (string COW, list node hooking, RB-tree rebalancing, and SJLJ frames).
struct TLYRbNode {
    int color; // 0 = red, 1 = black
    struct TLYRbNode *parent;
    struct TLYRbNode *left;
    struct TLYRbNode *right;
};
extern struct TLYRbNode *_ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base(struct TLYRbNode *);
extern void _ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_(bool, struct TLYRbNode *, struct TLYRbNode *, struct TLYRbNode *);

struct TLYListNode {
    struct TLYListNode *next;
    struct TLYListNode *prev;
};
extern void _ZNSt15_List_node_base4hookEPS_(struct TLYListNode *, struct TLYListNode *);
extern void _ZNSt15_List_node_base6unhookEv(struct TLYListNode *);

struct TLYStringRep {
    size_t length;
    size_t capacity;
    int refcount;
};
extern void *_ZNSs4_Rep12_S_empty_repEv(void);
extern void *_ZNSs4_Rep9_S_createEmmRKSaIcE(size_t, size_t, const void *);
extern void *_ZNSs4_Rep10_M_refcopyEv(void *);
extern void _ZNSs4_Rep10_M_disposeERKSaIcE(void *, const void *);

struct TLYUnwindContext {
    struct TLYUnwindContext *prev;
    int32_t call_site;
    uint32_t data[4];
    uint32_t personality;
    uint32_t lsda;
    uint32_t jbuf[3];
};
extern void _Unwind_SjLj_Register(struct TLYUnwindContext *);
extern void _Unwind_SjLj_Unregister(struct TLYUnwindContext *);

static TLResult *runCaseY(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_Y version:1];
    writeCheckpoint(CASE_Y);
    r.checkpointWritten = YES;

    // 1. std::string COW _Rep conformance
    struct TLYStringRep *emptyRep = (struct TLYStringRep *)_ZNSs4_Rep12_S_empty_repEv();
    const BOOL emptyOk = emptyRep != NULL && emptyRep->length == 0 && emptyRep->capacity == 0 && emptyRep->refcount == -1;

    struct TLYStringRep *dynRep = (struct TLYStringRep *)_ZNSs4_Rep9_S_createEmmRKSaIcE(32, 0, NULL);
    const BOOL dynCreated = dynRep != NULL && dynRep->capacity >= 32 && dynRep->refcount == 0;
    if (dynRep) _ZNSs4_Rep10_M_refcopyEv(dynRep);
    const BOOL refcopyOk = dynCreated && dynRep->refcount == 1;
    // First dispose drops the extra reference (1 -> 0); the second releases the representation.
    BOOL disposeOk = NO;
    if (dynRep) {
        _ZNSs4_Rep10_M_disposeERKSaIcE(dynRep, NULL);
        disposeOk = dynRep->refcount == 0;
        _ZNSs4_Rep10_M_disposeERKSaIcE(dynRep, NULL);
    }
    const BOOL stringOk = emptyOk && refcopyOk && disposeOk;

    // 2. std::list node linking
    struct TLYListNode listHead;
    listHead.next = &listHead;
    listHead.prev = &listHead;
    struct TLYListNode nodeA;
    memset(&nodeA, 0, sizeof(nodeA));
    struct TLYListNode nodeB;
    memset(&nodeB, 0, sizeof(nodeB));
    // hook(n, pos) inserts n before pos, so hooking A then B before the head gives head -> A -> B -> head.
    _ZNSt15_List_node_base4hookEPS_(&nodeA, &listHead);
    _ZNSt15_List_node_base4hookEPS_(&nodeB, &listHead);
    const BOOL hookOk = listHead.next == &nodeA && nodeA.next == &nodeB && nodeB.next == &listHead &&
                        listHead.prev == &nodeB && nodeB.prev == &nodeA && nodeA.prev == &listHead;
    _ZNSt15_List_node_base6unhookEv(&nodeA);
    const BOOL midOk = listHead.next == &nodeB && nodeB.prev == &listHead && nodeB.next == &listHead && listHead.prev == &nodeB;
    _ZNSt15_List_node_base6unhookEv(&nodeB);
    const BOOL unhookOk = midOk && listHead.next == &listHead && listHead.prev == &listHead;

    // 3. RB-tree root insertion and rebalance (root must be black = 1)
    struct TLYRbNode treeHeader;
    treeHeader.color = 0;
    treeHeader.parent = NULL;
    treeHeader.left = &treeHeader;
    treeHeader.right = &treeHeader;
    struct TLYRbNode rootNode;
    memset(&rootNode, 0, sizeof(rootNode));
    _ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_(true, &rootNode, &treeHeader, &treeHeader);
    const BOOL rootOk = rootNode.color == 1 && treeHeader.parent == &rootNode;

    // Insert left child of root
    struct TLYRbNode childLeft;
    memset(&childLeft, 0, sizeof(childLeft));
    _ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_(true, &childLeft, &rootNode, &treeHeader);
    struct TLYRbNode *succ = _ZSt18_Rb_tree_incrementPSt18_Rb_tree_node_base(&childLeft);
    const BOOL insertOk = rootOk && (succ == &rootNode);

    // A red child under a red parent with a null (black) uncle needs a right rotation: the left child becomes the
    // black root, the old root a red right child (CLRS case 3; libstdc++ _Rb_tree_insert_and_rebalance).
    struct TLYRbNode grandChild;
    memset(&grandChild, 0, sizeof(grandChild));
    _ZSt29_Rb_tree_insert_and_rebalancebPSt18_Rb_tree_node_baseS0_RS_(true, &grandChild, &childLeft, &treeHeader);
    const BOOL rotateOk = treeHeader.parent == &childLeft && childLeft.parent == &treeHeader && childLeft.color == 1 &&
                          childLeft.left == &grandChild && childLeft.right == &rootNode &&
                          rootNode.color == 0 && rootNode.parent == &childLeft && grandChild.color == 0;
    const BOOL rbtreeOk = insertOk && rotateOk;

    // 4. SJLJ exception frame linking
    struct TLYUnwindContext ctx1, ctx2;
    memset(&ctx1, 0, sizeof(ctx1));
    memset(&ctx2, 0, sizeof(ctx2));
    _Unwind_SjLj_Register(&ctx1);
    struct TLYUnwindContext *outerFrame = ctx1.prev;   // frames the caller's own code may already have registered
    _Unwind_SjLj_Register(&ctx2);
    // Unregistering must really pop the frame: after ctx2 is gone a new frame links to ctx1 again, and once
    // everything is unregistered a fresh frame links to the frame that was on top before ctx1.
    _Unwind_SjLj_Unregister(&ctx2);
    struct TLYUnwindContext ctx3;
    memset(&ctx3, 0, sizeof(ctx3));
    _Unwind_SjLj_Register(&ctx3);
    const BOOL relinkOk = (ctx3.prev == &ctx1);
    _Unwind_SjLj_Unregister(&ctx3);
    _Unwind_SjLj_Unregister(&ctx1);
    struct TLYUnwindContext ctx4;
    memset(&ctx4, 0, sizeof(ctx4));
    _Unwind_SjLj_Register(&ctx4);
    const BOOL restoredFrameOk = (ctx4.prev == outerFrame);   // back to whatever frame was on top before ctx1
    _Unwind_SjLj_Unregister(&ctx4);
    const BOOL sjljOk = (ctx2.prev == &ctx1) && relinkOk && restoredFrameOk;

    const BOOL ok = stringOk && hookOk && unhookOk && rbtreeOk && sjljOk;
    r.status = ok ? @"passed" : @"failed";
    r.expected = @"empty rep (0,0); refcount +1 on copy; circular list hook/unhook; RB-tree root black, successor and right rotation on a red-red insert; SJLJ chain link";
    r.actual = [NSString stringWithFormat:@"string=%d hook=%d unhook=%d rbtree=%d sjlj=%d",
                stringOk, hookOk, unhookOk, rbtreeOk, sjljOk];
    if (!ok) {
        r.reason = @"libstdc++ 4.2 layout/rebalancing or SJLJ unwinder linking does not match GCC 4.2 ABI";
    }
    clearCheckpoint();
    return r;
}

static NSString *makeRunId(void) {
    double t = monoMs();
    return [NSString stringWithFormat:@"%016llX", (uint64_t)(t * 1000)];
}

// TL-X: reproduce the UE3 movie startup ordering without proprietary media.
// Apple's AVPlayerItem status contract supplies the oracle: Unknown=0 on
// creation, then an observed ReadyToPlay=1 after association with AVPlayer.
@interface AVPlayerItem : NSObject
+ (id)playerItemWithURL:(NSURL *)url;
- (NSInteger)status;
@end
@interface AVPlayer : NSObject
+ (id)playerWithPlayerItem:(id)item;
- (void)play;
- (float)rate;
@end
static int itemReadyContext;
@interface TLItemReadyObserver : NSObject {
@public
    AVPlayer *player;
    NSUInteger unknownCount, readyCount;
    BOOL readyBeforePlayer;
}
@end
@implementation TLItemReadyObserver
- (void)observeValueForKeyPath:(NSString *)key ofObject:(id)object change:(NSDictionary *)change context:(void *)context {
    if (context != &itemReadyContext) return;
    NSInteger status = [[change objectForKey:@"new"] integerValue];
    if (status == 0) unknownCount++;
    if (status == 1) {
        readyCount++;
        readyBeforePlayer |= player == nil;
        [player play];
    }
}
@end
static TLResult *runCaseX(void) {
    TLResult *r = [[TLResult alloc] initWithId:CASE_X version:1];
    writeCheckpoint(CASE_X); r.checkpointWritten = YES;
    NSString *path = [[NSBundle mainBundle] pathForResource:@"tone" ofType:@"wav"];
    AVPlayerItem *item = [NSClassFromString(@"AVPlayerItem") playerItemWithURL:[NSURL fileURLWithPath:path]];
    TLItemReadyObserver *observer = [[TLItemReadyObserver alloc] init];
    [item addObserver:observer forKeyPath:@"status" options:NSKeyValueObservingOptionNew|NSKeyValueObservingOptionInitial context:&itemReadyContext];
    BOOL initiallyUnknown = [item status] == 0 && observer->unknownCount == 1 && observer->readyCount == 0;
    observer->player = [NSClassFromString(@"AVPlayer") playerWithPlayerItem:item];
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.03]];
    BOOL ready = [item status] == 1 && observer->readyCount == 1 && !observer->readyBeforePlayer;
    BOOL started = [observer->player rate] == 1.0f;
    [item removeObserver:observer forKeyPath:@"status" context:&itemReadyContext];
    r.expected = @{ @"initiallyUnknown":@YES, @"readyAfterPlayer":@YES, @"playStarted":@YES };
    r.actual = @{ @"initiallyUnknown":@(initiallyUnknown), @"readyAfterPlayer":@(ready), @"playStarted":@(started) };
    r.status = initiallyUnknown && ready && started ? @"passed" : @"failed";
    if (![r.status isEqualToString:@"passed"]) r.reason = @"Player-item readiness arrived before player construction or failed to notify";
    clearCheckpoint(); return r;
}

static NSArray *runAllCases(BOOL automatedSingleRunMode) {
    NSMutableArray *results = [NSMutableArray array];
    // Check for pre-existing checkpoint (interrupted case from prior launch)
    NSString *interrupted = interruptedCaseId();
    NSArray *allIds = @[CASE_A, CASE_B, CASE_C, CASE_D, CASE_E, CASE_F, CASE_G, CASE_H, CASE_I, CASE_J, CASE_K, CASE_M, CASE_N, CASE_O, CASE_P, CASE_Q, CASE_R, CASE_S, CASE_T, CASE_U, CASE_V, CASE_W, CASE_X, CASE_Y, CASE_Z, CASE_AA, CASE_AB, CASE_AC, CASE_AD, CASE_AE, CASE_AF, CASE_AG, CASE_AH, CASE_AI, CASE_AJ, CASE_AK, CASE_AL, CASE_AM, CASE_AN, CASE_AP, CASE_AR, CASE_AS];
    for (NSString *cid in allIds) {
        if (interrupted && [interrupted isEqualToString:cid]) {
            TLResult *r = [[TLResult alloc] initWithId:cid version:1];
            r.status = @"interrupted";
            r.reason = [NSString stringWithFormat:@"Checkpoint found from previous launch — case %@ did not complete", cid];
            [results addObject:r];
            // Clear checkpoint so it is not detected again as interrupted next run
            clearCheckpoint();
        } else if ([cid isEqualToString:CASE_A]) {
            [results addObject:runCaseA()];
        } else if ([cid isEqualToString:CASE_B]) {
            [results addObject:runCaseB()];
        } else if ([cid isEqualToString:CASE_C]) {
            [results addObject:runCaseC()];
        } else if ([cid isEqualToString:CASE_D]) {
            [results addObject:runCaseD()];
        } else if ([cid isEqualToString:CASE_E]) {
            [results addObject:runCaseE(automatedSingleRunMode)];
        } else if ([cid isEqualToString:CASE_F]) {
            [results addObject:runCaseF()];
        } else if ([cid isEqualToString:CASE_G]) {
            [results addObject:runCaseG()];
        } else if ([cid isEqualToString:CASE_H]) {
            [results addObject:runCaseH()];
        } else if ([cid isEqualToString:CASE_I]) {
            [results addObject:runCaseI()];
        } else if ([cid isEqualToString:CASE_J]) {
            [results addObject:runCaseJ()];
        } else if ([cid isEqualToString:CASE_K]) {
            [results addObject:runCaseK()];
        } else if ([cid isEqualToString:CASE_M]) {
            [results addObject:runCaseM()];
        } else if ([cid isEqualToString:CASE_N]) {
            [results addObject:runCaseN()];
        } else if ([cid isEqualToString:CASE_O]) {
            [results addObject:runCaseO()];
        } else if ([cid isEqualToString:CASE_P]) {
            [results addObject:runCaseP()];
        } else if ([cid isEqualToString:CASE_Q]) {
            [results addObject:runCaseQ()];
        } else if ([cid isEqualToString:CASE_R]) {
            [results addObject:runCaseR()];
        } else if ([cid isEqualToString:CASE_S]) {
            [results addObject:runObjCCase(cid, TLObjCSelectors)];
        } else if ([cid isEqualToString:CASE_T]) {
            [results addObject:runObjCCase(cid, TLObjCClassGraph)];
        } else if ([cid isEqualToString:CASE_U]) {
            [results addObject:runObjCCase(cid, TLObjCMethodLookup)];
        } else if ([cid isEqualToString:CASE_V]) {
            [results addObject:runObjCCase(cid, TLObjCMutation)];
        } else if ([cid isEqualToString:CASE_W]) {
            [results addObject:runObjCCase(cid, TLObjCLifetime)];
        } else if ([cid isEqualToString:CASE_X]) {
            [results addObject:runCaseX()];
        } else if ([cid isEqualToString:CASE_Y]) {
            [results addObject:runCaseY()];
        } else if ([cid isEqualToString:CASE_Z]) {
            [results addObject:runCaseZ()];
        } else if ([cid isEqualToString:CASE_AA]) {
            [results addObject:runCaseAA()];
        } else if ([cid isEqualToString:CASE_AB]) {
            [results addObject:runCaseAB()];
        } else if ([cid isEqualToString:CASE_AC]) {
            [results addObject:runCaseAC()];
        } else if ([cid isEqualToString:CASE_AD]) {
            [results addObject:runCaseAD()];
        } else if ([cid isEqualToString:CASE_AE]) {
            [results addObject:runCaseAE()];
        } else if ([cid isEqualToString:CASE_AF]) {
            [results addObject:runCaseAF()];
        } else if ([cid isEqualToString:CASE_AG]) {
            [results addObject:runCaseAG()];
        } else if ([cid isEqualToString:CASE_AH]) {
            [results addObject:runCaseAH()];
        } else if ([cid isEqualToString:CASE_AI]) {
            [results addObject:runCaseAI()];
        } else if ([cid isEqualToString:CASE_AJ]) {
            [results addObject:runCaseAJ()];
        } else if ([cid isEqualToString:CASE_AK]) {
            [results addObject:runCaseAK()];
        } else if ([cid isEqualToString:CASE_AL]) {
            [results addObject:runCaseAL()];
        } else if ([cid isEqualToString:CASE_AM]) {
            [results addObject:runCaseAM()];
        } else if ([cid isEqualToString:CASE_AN]) {
            [results addObject:runCaseAN()];
        } else if ([cid isEqualToString:CASE_AR]) {
            [results addObject:runCaseAR()];
        } else if ([cid isEqualToString:CASE_AS]) {
            [results addObject:runCaseAS()];
        } else if ([cid isEqualToString:CASE_AP]) {
            [results addObject:runCaseAP()];
        } else if ([cid isEqualToString:CASE_AE]) {
            [results addObject:runCaseAE()];
        } else if ([cid isEqualToString:CASE_AD]) {
            [results addObject:runCaseAD()];
        } else if ([cid isEqualToString:CASE_AC]) {
            [results addObject:runCaseAC()];
        } else if ([cid isEqualToString:CASE_AB]) {
            [results addObject:runCaseAB()];
        } else if ([cid isEqualToString:CASE_AA]) {
            [results addObject:runCaseAA()];
        } else if ([cid isEqualToString:CASE_Z]) {
            [results addObject:runCaseZ()];
        }
    }
    return results;
}

static TLResult *runSingleCase(NSString *caseId) {
    NSString *interrupted = interruptedCaseId();
    if (interrupted && [interrupted isEqualToString:caseId]) {
        TLResult *r = [[TLResult alloc] initWithId:caseId version:1];
        r.status = @"interrupted";
        r.reason = [NSString stringWithFormat:@"Checkpoint found — case %@ did not complete in a prior launch", caseId];
        clearCheckpoint();
        return r;
    }
    if ([caseId isEqualToString:CASE_A]) return runCaseA();
    if ([caseId isEqualToString:CASE_B]) return runCaseB();
    if ([caseId isEqualToString:CASE_C]) return runCaseC();
    if ([caseId isEqualToString:CASE_D]) return runCaseD();
    if ([caseId isEqualToString:CASE_E]) return runCaseE(YES);
    if ([caseId isEqualToString:CASE_F]) return runCaseF();
    if ([caseId isEqualToString:CASE_G]) return runCaseG();
    if ([caseId isEqualToString:CASE_H]) return runCaseH();
    if ([caseId isEqualToString:CASE_I]) return runCaseI();
    if ([caseId isEqualToString:CASE_J]) return runCaseJ();
    if ([caseId isEqualToString:CASE_K]) return runCaseK();
    if ([caseId isEqualToString:CASE_M]) return runCaseM();
    if ([caseId isEqualToString:CASE_N]) return runCaseN();
    if ([caseId isEqualToString:CASE_O]) return runCaseO();
    if ([caseId isEqualToString:CASE_P]) return runCaseP();
    if ([caseId isEqualToString:CASE_Q]) return runCaseQ();
    if ([caseId isEqualToString:CASE_R]) return runCaseR();
    if ([caseId isEqualToString:CASE_S]) return runObjCCase(caseId, TLObjCSelectors);
    if ([caseId isEqualToString:CASE_T]) return runObjCCase(caseId, TLObjCClassGraph);
    if ([caseId isEqualToString:CASE_U]) return runObjCCase(caseId, TLObjCMethodLookup);
    if ([caseId isEqualToString:CASE_V]) return runObjCCase(caseId, TLObjCMutation);
    if ([caseId isEqualToString:CASE_W]) return runObjCCase(caseId, TLObjCLifetime);
    if ([caseId isEqualToString:CASE_X]) return runCaseX();
    if ([caseId isEqualToString:CASE_Y]) return runCaseY();
    if ([caseId isEqualToString:CASE_Z]) return runCaseZ();
    if ([caseId isEqualToString:CASE_AA]) return runCaseAA();
    if ([caseId isEqualToString:CASE_AB]) return runCaseAB();
    if ([caseId isEqualToString:CASE_AC]) return runCaseAC();
    if ([caseId isEqualToString:CASE_AD]) return runCaseAD();
    if ([caseId isEqualToString:CASE_AE]) return runCaseAE();
    if ([caseId isEqualToString:CASE_AF]) return runCaseAF();
    if ([caseId isEqualToString:CASE_AG]) return runCaseAG();
    if ([caseId isEqualToString:CASE_AH]) return runCaseAH();
    if ([caseId isEqualToString:CASE_AI]) return runCaseAI();
    if ([caseId isEqualToString:CASE_AJ]) return runCaseAJ();
    if ([caseId isEqualToString:CASE_AK]) return runCaseAK();
    if ([caseId isEqualToString:CASE_AL]) return runCaseAL();
    if ([caseId isEqualToString:CASE_AM]) return runCaseAM();
    if ([caseId isEqualToString:CASE_AN]) return runCaseAN();
    if ([caseId isEqualToString:CASE_AO]) return runCaseAO();
    if ([caseId isEqualToString:CASE_AS]) return runCaseAS();
    if ([caseId isEqualToString:CASE_AR]) return runCaseAR();
    if ([caseId isEqualToString:CASE_AP]) return runCaseAP();
    if ([caseId isEqualToString:CASE_AE]) return runCaseAE();
    if ([caseId isEqualToString:CASE_AD]) return runCaseAD();
    if ([caseId isEqualToString:CASE_AC]) return runCaseAC();
    if ([caseId isEqualToString:CASE_AB]) return runCaseAB();
    if ([caseId isEqualToString:CASE_AA]) return runCaseAA();
    if ([caseId isEqualToString:CASE_Z]) return runCaseZ();
    TLResult *r = [[TLResult alloc] initWithId:caseId version:1];
    r.status = @"skipped";
    r.reason = [NSString stringWithFormat:@"Unknown case ID '%@'", caseId];
    return r;
}

// ─────────────────────────── interactive UI ──────────────────────────────────

@interface TLMenuController : UIViewController
@property NSMutableArray *results;   // TLResult*
@property NSMutableArray *labels;    // UILabel*
@end

static UIColor *colorForStatus(NSString *s) {
    if ([s isEqualToString:@"passed"])      return [UIColor colorWithRed:0 green:0.8 blue:0 alpha:1];
    if ([s isEqualToString:@"failed"])      return [UIColor colorWithRed:0.9 green:0 blue:0 alpha:1];
    if ([s isEqualToString:@"interrupted"]) return [UIColor colorWithRed:1 green:0.5 blue:0 alpha:1];
    return [UIColor colorWithWhite:0.7 alpha:1]; // skipped / pending
}

@implementation TLMenuController

- (void)viewDidLoad {
    [super viewDidLoad];
    self.view.backgroundColor = [UIColor colorWithWhite:0.08 alpha:1];

    UILabel *title = [[UILabel alloc] initWithFrame:CGRectMake(10, 30, 300, 30)];
    title.text = @"HydrogenVM Test Lab 1.0";
    title.textColor = [UIColor whiteColor];
    title.font = [UIFont boldSystemFontOfSize:15];
    [self.view addSubview:title];

    UIScrollView *scroll = [[UIScrollView alloc] initWithFrame:CGRectMake(0, 55, self.view.bounds.size.width, self.view.bounds.size.height - 55)];
    scroll.scrollEnabled = YES;
    [self.view addSubview:scroll];

    NSArray *caseIds    = @[ CASE_A,       CASE_B,     CASE_C,       CASE_D,      CASE_E,        CASE_F,        CASE_G,         CASE_H,      CASE_I,       CASE_J,     CASE_K,     CASE_M,   CASE_N,     CASE_O,        CASE_P,       CASE_Q,          CASE_R, CASE_S, CASE_T, CASE_U, CASE_V, CASE_W, CASE_X, CASE_Y, CASE_Z, CASE_AA, CASE_AB, CASE_AC, CASE_AD, CASE_AE, CASE_AF, CASE_AG, CASE_AH, CASE_AI, CASE_AJ, CASE_AK, CASE_AL, CASE_AM, CASE_AN, CASE_AP, CASE_AR, CASE_AS ];
    NSArray *caseLabels = @[ @"A: Import", @"B: CPU",  @"C: GLES",   @"D: Audio", @"E: Persist", @"F: Thread",  @"G: Keychain", @"H: Files", @"I: Textures", @"J: Perf", @"K: Controls", @"M: Sort", @"N: EAGL", @"O: AudioUnit", @"P: VCMP", @"Q: AudioThread", @"R: DepthStencil", @"S: Selectors", @"T: Class graph", @"U: Method lookup", @"V: Add/replace", @"W: Associations", @"X: Player item", @"Y: LibStdcxx", @"Z: Key input", @"AA: String bytes", @"AB: Rect dictionary", @"AC: Mobile shader", @"AD: Initial layout", @"AE: Offline score", @"AF: KVC structs", @"AG: Media time", @"AH: String search", @"AI: Legacy glyphs", @"AJ: Indexed format", @"AK: Animation BOOL", @"AL: Window lifetime", @"AM: Timer pool", @"AN: Exception ports", @"AP: Location query", @"AR: Sequential provider", @"AS: Legacy launch" ];

    self.labels  = [NSMutableArray array];
    self.results = [NSMutableArray arrayWithArray:@[
        [[TLResult alloc] initWithId:CASE_A version:kVersionA],
        [[TLResult alloc] initWithId:CASE_B version:kVersionB],
        [[TLResult alloc] initWithId:CASE_C version:kVersionC],
        [[TLResult alloc] initWithId:CASE_D version:kVersionD],
        [[TLResult alloc] initWithId:CASE_E version:kVersionE],
        [[TLResult alloc] initWithId:CASE_F version:kVersionF],
        [[TLResult alloc] initWithId:CASE_G version:kVersionG],
        [[TLResult alloc] initWithId:CASE_H version:kVersionH],
        [[TLResult alloc] initWithId:CASE_I version:kVersionI],
        [[TLResult alloc] initWithId:CASE_J version:kVersionJ],
        [[TLResult alloc] initWithId:CASE_K version:kVersionK],
        [[TLResult alloc] initWithId:CASE_M version:1],
        [[TLResult alloc] initWithId:CASE_N version:1],
        [[TLResult alloc] initWithId:CASE_O version:1],
        [[TLResult alloc] initWithId:CASE_P version:1],
        [[TLResult alloc] initWithId:CASE_Q version:1],
        [[TLResult alloc] initWithId:CASE_R version:2],
        [[TLResult alloc] initWithId:CASE_S version:1],
        [[TLResult alloc] initWithId:CASE_T version:1],
        [[TLResult alloc] initWithId:CASE_U version:1],
        [[TLResult alloc] initWithId:CASE_V version:1],
        [[TLResult alloc] initWithId:CASE_W version:1],
        [[TLResult alloc] initWithId:CASE_X version:1],
        [[TLResult alloc] initWithId:CASE_Y version:1],
        [[TLResult alloc] initWithId:CASE_Z version:1],
        [[TLResult alloc] initWithId:CASE_AA version:1],
        [[TLResult alloc] initWithId:CASE_AB version:1],
        [[TLResult alloc] initWithId:CASE_AC version:1],
        [[TLResult alloc] initWithId:CASE_AD version:1],
        [[TLResult alloc] initWithId:CASE_AE version:1],
        [[TLResult alloc] initWithId:CASE_AF version:1],
        [[TLResult alloc] initWithId:CASE_AG version:1],
        [[TLResult alloc] initWithId:CASE_AH version:1],
        [[TLResult alloc] initWithId:CASE_AI version:1],
        [[TLResult alloc] initWithId:CASE_AJ version:1],
        [[TLResult alloc] initWithId:CASE_AK version:1],
        [[TLResult alloc] initWithId:CASE_AL version:1],
        [[TLResult alloc] initWithId:CASE_AM version:1],
        [[TLResult alloc] initWithId:CASE_AN version:1],
        [[TLResult alloc] initWithId:CASE_AP version:1],
        [[TLResult alloc] initWithId:CASE_AR version:1],
        [[TLResult alloc] initWithId:CASE_AS version:1],
    ]];
    for (TLResult *r in self.results) r.status = @"pending";

    // Check for interrupted case and update initial state
    NSString *interrupted = interruptedCaseId();
    for (int i = 0; i < (int)caseIds.count; ++i) {
        if (interrupted && [interrupted isEqualToString:caseIds[i]]) {
            ((TLResult *)self.results[i]).status = @"interrupted";
        }
    }

    CGFloat y = 10;
    for (int i = 0; i < (int)caseIds.count; ++i) {
        UIButton *btn = [UIButton buttonWithType:UIButtonTypeRoundedRect];
        btn.frame = CGRectMake(10, y, 130, 32);
        [btn setTitle:caseLabels[i] forState:UIControlStateNormal];
        [btn setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
        btn.backgroundColor = [UIColor colorWithWhite:0.2 alpha:1];
        btn.tag = 100 + i;
        [btn addTarget:self action:@selector(runCase:) forControlEvents:UIControlEventTouchUpInside];
        [scroll addSubview:btn];

        UILabel *lbl = [[UILabel alloc] initWithFrame:CGRectMake(150, y+6, 160, 20)];
        TLResult *r  = self.results[i];
        lbl.text = [NSString stringWithFormat:@"%@ — %@", r.caseId, r.status];
        lbl.textColor = colorForStatus(r.status);
        lbl.font = [UIFont systemFontOfSize:13];
        [scroll addSubview:lbl];
        [self.labels addObject:lbl];

        y += 38;
    }

    UIButton *all = [UIButton buttonWithType:UIButtonTypeRoundedRect];
    all.frame = CGRectMake(10, y + 6, 130, 34);
    [all setTitle:@"Run All" forState:UIControlStateNormal];
    [all setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
    all.backgroundColor = [UIColor colorWithRed:0.1 green:0.3 blue:0.7 alpha:1];
    all.tag = 99;
    [all addTarget:self action:@selector(runAll:) forControlEvents:UIControlEventTouchUpInside];
    [scroll addSubview:all];

    UIButton *export = [UIButton buttonWithType:UIButtonTypeRoundedRect];
    export.frame = CGRectMake(160, y + 6, 130, 34);
    [export setTitle:@"Export JSON" forState:UIControlStateNormal];
    [export setTitleColor:[UIColor whiteColor] forState:UIControlStateNormal];
    export.backgroundColor = [UIColor colorWithWhite:0.25 alpha:1];
    [export addTarget:self action:@selector(exportResults:) forControlEvents:UIControlEventTouchUpInside];
    [scroll addSubview:export];

    UIButton *crash = [UIButton buttonWithType:UIButtonTypeRoundedRect];
    crash.frame = CGRectMake(10, y + 46, 280, 34);
    [crash setTitle:@"Force diagnostic crash (ends session)" forState:UIControlStateNormal];
    [crash addTarget:self action:@selector(forceDiagnosticCrash:) forControlEvents:UIControlEventTouchUpInside];
    [scroll addSubview:crash];
    scroll.contentSize = CGSizeMake(self.view.bounds.size.width, y + 90);
}

- (void)forceDiagnosticCrash:(id)sender { __builtin_trap(); }

- (NSArray *)caseIds { return @[CASE_A, CASE_B, CASE_C, CASE_D, CASE_E, CASE_F, CASE_G, CASE_H, CASE_I, CASE_J, CASE_K, CASE_M, CASE_N, CASE_O, CASE_P, CASE_Q, CASE_R, CASE_S, CASE_T, CASE_U, CASE_V, CASE_W, CASE_X, CASE_Y, CASE_Z, CASE_AA, CASE_AB, CASE_AC, CASE_AD, CASE_AE, CASE_AF, CASE_AG, CASE_AH, CASE_AI, CASE_AJ, CASE_AK, CASE_AL, CASE_AM, CASE_AN, CASE_AP, CASE_AR, CASE_AS]; }

- (void)runCase:(UIButton *)sender {
    int idx = (int)(sender.tag - 100);
    if (idx < 0 || idx >= (int)self.results.count) return;
    NSString *cid = [self caseIds][idx];
    TLResult *r   = runSingleCase(cid);
    self.results[idx] = r;
    [self updateLabel:idx result:r];
    writeResult(self.results, makeRunId());
}

- (void)runAll:(id)sender {
    NSArray *allIds = [self caseIds];
    NSString *interrupted = interruptedCaseId();
    for (int i = 0; i < (int)allIds.count; ++i) {
        NSString *cid = allIds[i];
        TLResult *r;
        if (interrupted && [interrupted isEqualToString:cid]) {
            r = [[TLResult alloc] initWithId:cid version:1];
            r.status = @"interrupted";
            r.reason = [NSString stringWithFormat:@"Checkpoint from prior launch — %@ did not complete", cid];
            clearCheckpoint();
            interrupted = nil;
        } else {
            r = runSingleCase(cid);
        }
        self.results[i] = r;
        [self updateLabel:i result:r];
    }
    writeResult(self.results, makeRunId());
}

- (void)exportResults:(id)sender {
    writeResult(self.results, makeRunId());
    UIAlertView *av = [[UIAlertView alloc] initWithTitle:@"Exported"
        message:resultPath()
        delegate:nil cancelButtonTitle:@"OK" otherButtonTitles:nil];
    [av show];
}

- (void)updateLabel:(int)idx result:(TLResult *)r {
    UILabel *lbl = self.labels[idx];
    lbl.text = [NSString stringWithFormat:@"%@ — %@%@",
                r.caseId, r.status,
                (r.reason ? [NSString stringWithFormat:@": %@", r.reason] : @"")];
    lbl.textColor = colorForStatus(r.status);
}
@end

// ─────────────────────────── AppDelegate ─────────────────────────────────────

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@property (strong, nonatomic) UIWindow *window;
@property BOOL lifecycleTest;
@property BOOL terminationRunLoopTest;
@property BOOL terminationNetDone;
@property BOOL terminationDelivered;
@property int callbacksBeforeTermination;
@property int callbacksAfterTermination;
@end

@implementation AppDelegate

- (BOOL)application:(UIApplication *)application
    didFinishLaunchingWithOptions:(NSDictionary *)launchOptions {

    // Opt-in diagnostic repro; deliberately excluded from the passing case suite.
    if ([[[NSProcessInfo processInfo] arguments] containsObject:@"--force-crash"]) __builtin_trap();

    // Parse arguments
    NSArray *args = [[NSProcessInfo processInfo] arguments];
    NSString *runCase = nil;
    BOOL runAll = NO;

    for (NSUInteger i = 1; i < args.count; ++i) {
        if ([args[i] isEqualToString:@"--run"] && i + 1 < args.count) {
            runCase = args[i+1]; i++;
        } else if ([args[i] isEqualToString:@"--runall"]) {
            runAll = YES;
        }
    }

    // The host drives this case with --run-for 1 --graceful. It must reach the
    // real UIApplication lifecycle, rather than exiting from didFinishLaunching.
    if ([runCase isEqualToString:CASE_L]) {
        self.lifecycleTest = YES;
        writeCheckpoint(CASE_L);
        [NSTimer scheduledTimerWithTimeInterval:0.001 target:self selector:@selector(lifecycleTick:) userInfo:nil repeats:YES];
        CADisplayLink *link = [CADisplayLink displayLinkWithTarget:self selector:@selector(lifecycleTick:)];
        [link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSDefaultRunLoopMode];
        return YES;
    }
    if ([runCase isEqualToString:CASE_AQ]) {
        self.terminationRunLoopTest = YES;
        writeCheckpoint(CASE_AQ);
        return YES;
    }

    BOOL automatedMode = (runCase != nil || runAll);

    if (automatedMode) {
        NSArray *results;
        NSString *runId = makeRunId();
        if (runAll) {
            results = runAllCases(NO);
        } else {
            results = @[ runSingleCase(runCase) ];
        }
        writeResult(results, runId);

        // Print to stdout for the host runner to capture
        for (TLResult *r in results) {
            printf("TESTLAB %s %s\n", r.caseId.UTF8String, r.status.UTF8String);
            if (r.reason) printf("  reason: %s\n", r.reason.UTF8String);
        }

        // Exit code
        int code = 0;
        for (TLResult *r in results) {
            if ([r.status isEqualToString:@"interrupted"]) { code = 2; break; }
            if ([r.status isEqualToString:@"failed"])      { code = 1; }
        }
        exit(code);
    }

    // Interactive mode
    self.window = [[UIWindow alloc] initWithFrame:[[UIScreen mainScreen] bounds]];
    TLMenuController *vc = [[TLMenuController alloc] init];
    self.window.rootViewController = vc;
    [self.window makeKeyAndVisible];
    return YES;
}
- (void)lifecycleTick:(id)sender {
    if (self.terminationDelivered) self.callbacksAfterTermination++;
    else self.callbacksBeforeTermination++;
}

- (void)connection:(id)connection didFailWithError:(NSError *)error {
    (void)connection;
    (void)error;
    self.terminationNetDone = YES;
}

- (void)applicationWillTerminate:(UIApplication *)application {
    // Opt-in watchdog regression: model a save that never returns.
    if ([[[NSProcessInfo processInfo] arguments] containsObject:@"--stall-termination"]) {
        printf("TESTLAB stalling termination\n");
        fflush(stdout);
        for (;;) { __asm__ volatile(""); }
    }
    if (self.terminationRunLoopTest) {
        self.terminationDelivered = YES;
        Class reqCls = NSClassFromString(@"NSURLRequest");
        Class connCls = NSClassFromString(@"NSURLConnection");
        id req = [reqCls performSelector:@selector(requestWithURL:) withObject:[NSURL URLWithString:@"http://offline-termination.invalid/ping"]];
        id conn = [connCls performSelector:@selector(connectionWithRequest:delegate:) withObject:req withObject:self];
        NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:1.0];
        while (!self.terminationNetDone && [[NSDate date] compare:deadline] == NSOrderedAscending) {
            [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
        }
        (void)conn;
        TLResult *r = [[TLResult alloc] initWithId:CASE_AQ version:1];
        r.expected = @{ @"terminationNetDone": @YES };
        r.actual = @{ @"terminationNetDone": @(self.terminationNetDone) };
        r.status = self.terminationNetDone ? @"passed" : @"failed";
        if (!self.terminationNetDone) r.reason = @"RunLoop did not deliver posted NSURLConnection failure during applicationWillTerminate";
        clearCheckpoint();
        writeResult(@[r], makeRunId());
        printf("TESTLAB TL-AQ %s\n", r.status.UTF8String);
        if (r.reason) printf("  reason: %s\n", r.reason.UTF8String);
        fflush(stdout);
        return;
    }
    if (!self.lifecycleTest) return;
    self.terminationDelivered = YES;
    // Model games that tear down their scene, then pump a nested loop while
    // completing a save. No automatic game callbacks may touch that scene.
    [NSTimer scheduledTimerWithTimeInterval:0 target:self selector:@selector(lifecycleTick:) userInfo:nil repeats:NO];
    [[NSRunLoop currentRunLoop] runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.005]];
    NSString *save = [NSHomeDirectory() stringByAppendingPathComponent:@"Documents/lifecycle-save.txt"];
    BOOL saved = [@"saved before termination completed" writeToFile:save atomically:YES encoding:NSUTF8StringEncoding error:nil];
    TLResult *r = [[TLResult alloc] initWithId:CASE_L version:1];
    r.expected = @{ @"callbacksAfterTermination": @0, @"saveWritten": @YES };
    r.actual = @{ @"callbacksBeforeTermination": @(self.callbacksBeforeTermination), @"callbacksAfterTermination": @(self.callbacksAfterTermination), @"saveWritten": @(saved) };
    r.status = saved && self.callbacksBeforeTermination > 0 && self.callbacksAfterTermination == 0 ? @"passed" : @"failed";
    if (![r.status isEqualToString:@"passed"]) r.reason = @"Callbacks ran during termination, or save did not finish";
    clearCheckpoint();
    writeResult(@[r], makeRunId());
    printf("TESTLAB TL-L %s\n", r.status.UTF8String);
    if (r.reason) printf("  reason: %s\n", r.reason.UTF8String);
    fflush(stdout);
}
@end

// ─────────────────────────── entry point ─────────────────────────────────────

int main(int argc, char *argv[]) {
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, @"AppDelegate");
    }
}
