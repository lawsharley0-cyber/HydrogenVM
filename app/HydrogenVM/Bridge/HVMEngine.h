// Objective-C face of the C++ engine, for Swift.
#import <Foundation/Foundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <QuartzCore/QuartzCore.h>

NS_ASSUME_NONNULL_BEGIN

@interface HVMSelfTestResult : NSObject
@property (nonatomic, readonly) BOOL passed;
@property (nonatomic, readonly) double mips;            // guest million instructions / second
@property (nonatomic, readonly) uint64_t instructions;
@property (nonatomic, readonly, copy) NSString *detail;
@end

/// What the loader found in an app bundle.
@interface HVMAppInfo : NSObject
@property (nonatomic, readonly, copy) NSString *bundlePath;
@property (nonatomic, readonly, copy) NSString *bundleIdentifier;
@property (nonatomic, readonly, copy) NSString *name;
@property (nonatomic, readonly, copy) NSString *displayName;
@property (nonatomic, readonly, copy) NSString *version;
@property (nonatomic, readonly, copy) NSString *minimumOSVersion;
@property (nonatomic, readonly, copy, nullable) NSString *iconPath;
@property (nonatomic, readonly) BOOL runnable;
@property (nonatomic, readonly) BOOL encrypted;
/// An Android game imported from an .apk (its native library runs; Java is played by HydrogenVM).
@property (nonatomic, readonly) BOOL isAndroid;
/// Android: the game's engine ("Unity (Mono)", "EA Blast", "Cocos2d-x"…), empty if unknown.
@property (nonatomic, readonly, copy) NSString *engine;
/// Android: YES when HydrogenVM has a driver for that engine.
@property (nonatomic, readonly) BOOL engineSupported;
/// Why the app can't run (encrypted, 64-bit only, missing executable…), empty when runnable.
@property (nonatomic, readonly, copy) NSString *problem;
/// Android: the names of the .obb files that were imported with the game (importAPK).
@property (nonatomic, readonly, copy) NSArray<NSString *> *expansionFiles;
/// Made for iPhone and iPad: it can start as on either (HVMSession.tabletVersion).
@property (nonatomic, readonly) BOOL hasTabletVersion;
/// Made for the iPad alone.
@property (nonatomic, readonly) BOOL onlyTablet;
@end

/// The achievements and scores that a game has handed over, from the file of one save (HVMSession.trophyFile).
@interface HVMAchievement : NSObject
@property (nonatomic, readonly, copy) NSString *identifier;
/// The game's short name for it in words: "Level 10 done".
@property (nonatomic, readonly, copy) NSString *name;
@property (nonatomic, readonly) double percent;
/// When it was complete for the first time; nil: not yet.
@property (nonatomic, readonly, nullable) NSDate *earned;
@end
@interface HVMHighScore : NSObject
@property (nonatomic, readonly, copy) NSString *identifier;
@property (nonatomic, readonly, copy) NSString *name;
/// Whether the most or the least is best only the game knows (points, or seconds for a lap).
@property (nonatomic, readonly) int64_t highest;
@property (nonatomic, readonly) int64_t lowest;
@property (nonatomic, readonly) int64_t latest;
@property (nonatomic, readonly) NSDate *latestDate;
@property (nonatomic, readonly) int64_t count;
@end
@interface HVMTrophies : NSObject
/// Reads the file; empty lists when there is none yet.
- (instancetype)initWithFile:(NSString *)path bundleIdentifier:(NSString *)bundleIdentifier;
- (instancetype)init NS_UNAVAILABLE;
@property (nonatomic, readonly, copy) NSArray<HVMAchievement *> *achievements;
/// The one that was played last comes first.
@property (nonatomic, readonly, copy) NSArray<HVMHighScore *> *scores;
@end

/// A figure's place on a sheet (see Figure in SpriteSheet.swift). A width of 0 means the whole picture.
typedef struct {
    NSInteger x, y, width, height, turn;
} HVMArtPlace;

/// A figure that a game's own file names on one of its pictures.
@interface HVMFigure : NSObject
@property (nonatomic, readonly, copy) NSString *name;
@property (nonatomic, readonly) HVMArtPlace place;
@end

typedef NS_ENUM(NSInteger, HVMFindKind) { HVMFindKindPicture = 0, HVMFindKindSound = 1, HVMFindKindList = 2 };

/// Something that lies inside one of a game's larger files (runtime/museum/Museum.hpp).
@interface HVMFind : NSObject
@property (nonatomic, readonly) HVMFindKind kind;
/// Below the game's folder.
@property (nonatomic, readonly, copy) NSString *file;
/// Where in the file, for the methods below. Empty: it is the file itself.
@property (nonatomic, readonly, copy) NSString *piece;
/// Its makers' name for it, or empty.
@property (nonatomic, readonly, copy) NSString *name;
/// "png", "mp3"...; "texture" for bare pixels.
@property (nonatomic, readonly, copy) NSString *type;
@property (nonatomic, readonly) NSInteger bytes;
@property (nonatomic, readonly) NSInteger width;
@property (nonatomic, readonly) NSInteger height;
@property (nonatomic, readonly) double seconds;
/// It can be looked at, but not changed.
@property (nonatomic, readonly) BOOL isFixed;
@property (nonatomic, readonly, copy) NSArray<HVMFigure *> *figures;
@end

/// Bytes to write over a copy of a game's file.
@interface HVMPatch : NSObject
@property (nonatomic, readonly) uint64_t at;
@property (nonatomic, readonly, copy) NSData *bytes;
@end

/// What lies inside a game's files. Use it off the main thread.
@interface HVMFinder : NSObject
- (instancetype)init NS_UNAVAILABLE;
/// `files`: paths below the folder, of files that are no pictures or sounds by their own names. `unread` gets how many sounds
/// are there in a packing that can't be read.
+ (NSArray<HVMFind *> *)findsInFolder:(NSString *)folder files:(NSArray<NSString *> *)files unread:(NSInteger *)unread NS_SWIFT_NAME(finds(in:files:unread:));
/// A piece as a file of its own. nil also for one that is longer than `most`.
+ (nullable NSData *)fileOfPiece:(NSString *)piece inFileAtPath:(NSString *)path most:(NSInteger)most NS_SWIFT_NAME(file(of:in:most:));
/// What to write so that `sound` is heard in the place of a piece. nil: it is of the wrong kind, or there is no room for it.
+ (nullable NSArray<HVMPatch *> *)patchesForSound:(NSData *)sound ofPiece:(NSString *)piece inFileAtPath:(NSString *)path NS_SWIFT_NAME(patches(for:of:in:));
/// What to write so that a piece is again what it is in this file, the game's own. nil: it can't be read.
+ (nullable NSArray<HVMPatch *> *)patchesToRestorePiece:(NSString *)piece fromFileAtPath:(NSString *)path NS_SWIFT_NAME(patches(toRestore:from:));
/// Lets go of what was unpacked last. The next look unpacks it again.
+ (void)forget;
@end

/// One of a game's picture files, or a picture inside another file, for the museum, the workshop and "Remix" (runtime/graphics/ArtFile.hpp). Use it off the
/// main thread, and on one thread at a time.
@interface HVMArt : NSObject
/// nil: it can't be read, or is larger than a game's picture can be.
- (nullable instancetype)initWithPath:(NSString *)path;
/// `piece`: see HVMFind. nil or empty: the file itself.
- (nullable instancetype)initWithPath:(NSString *)path piece:(nullable NSString *)piece;
- (instancetype)init NS_UNAVAILABLE;
@property (nonatomic, readonly) NSInteger width;
@property (nonatomic, readonly) NSInteger height;
/// What lies at a place, upright, no side longer than `longest` (0: as large as it is). nil: the place is not on it.
- (nullable CGImageRef)pictureAt:(HVMArtPlace)place longest:(NSInteger)longest CF_RETURNS_RETAINED NS_SWIFT_NAME(picture(at:longest:));
/// Puts a picture there: all of it, in the middle, or cut to fill the place. NO: the place is not on it.
- (BOOL)put:(CGImageRef)picture at:(HVMArtPlace)place fill:(BOOL)fill NS_SWIFT_NAME(put(_:at:fill:));
/// Puts back what lies there on `original`.
- (BOOL)putBackFrom:(HVMArt *)original at:(HVMArtPlace)place NS_SWIFT_NAME(putBack(from:at:));
/// Puts what lies at `there` on another picture at a place on this one. NO: one of the two is not there.
- (BOOL)putFrom:(HVMArt *)other there:(HVMArtPlace)there at:(HVMArtPlace)place fill:(BOOL)fill NS_SWIFT_NAME(put(from:there:at:fill:));
/// Changes all of it: "night", "grey", "comic", "big-pixels" or "other-colors".
- (BOOL)remix:(NSString *)name NS_SWIFT_NAME(remix(_:));
/// The changed picture as the same kind of file as it was. nil: that kind can't be written, or it is a piece of a file.
@property (nonatomic, readonly, nullable) NSData *file;
/// For a piece: what to write into its file for the changed picture. nil: it can't be written there.
@property (nonatomic, readonly, nullable) NSArray<HVMPatch *> *patches;
@end

/// The game asks the phone to vibrate, or to stop.
@interface HVMVibration : NSObject
/// iOS games: the iPhone's one fixed buzz.
@property (nonatomic, readonly) BOOL classic;
/// Android games: wait, buzz, wait, buzz ... in milliseconds. Empty, and not classic: stop.
@property (nonatomic, readonly, copy) NSArray<NSNumber *> *pattern;
/// The pattern starts over here until it is stopped; -1: it plays once.
@property (nonatomic, readonly) NSInteger repeatFrom;
@end

/// Set on the GPU drawable layer (an NSValue holding a CGAffineTransform): maps a
/// drawable pixel, from its top-left, onto the guest screen scaled to 0...1.
FOUNDATION_EXPORT NSString *const HVMGLLayerUnitTransformKey;
/// Posted on the main queue (object: the layer) when that transform changes.
FOUNDATION_EXPORT NSNotificationName const HVMGLLayerGeometryDidChangeNotification;

typedef NS_ENUM(NSInteger, HVMLogLevel) {
    HVMLogLevelDebug, HVMLogLevelInfo, HVMLogLevelWarning, HVMLogLevelError, HVMLogLevelStdout, HVMLogLevelStderr,
};

typedef NS_ENUM(NSInteger, HVMTouchPhase) { HVMTouchPhaseBegan = 0, HVMTouchPhaseMoved = 1, HVMTouchPhaseEnded = 3, HVMTouchPhaseCancelled = 4 };

/// One running guest app. Callbacks arrive on the main queue.
/// What a focused guest text field asks the host keyboard for (UIKeyboardType / UIReturnKeyType raw values).
@interface HVMPhotoPickerRequest : NSObject
@property (nonatomic, readonly) BOOL active;
@property (nonatomic, readonly) uint64_t requestId;
@end

@interface HVMDocumentPickerRequest : HVMPhotoPickerRequest
@property (nonatomic, readonly, copy) NSArray<NSString *> *types;
@end

/// A video file the game wants played (active), or one to take down (not active).
@interface HVMMovieRequest : NSObject
@property (nonatomic, readonly) BOOL active;
@property (nonatomic, readonly) uint64_t requestId;
/// The file on this device; empty when not active.
@property (nonatomic, readonly, copy) NSString *path;
@end

@interface HVMTextInputRequest : NSObject
@property (nonatomic, readonly) BOOL active;   // NO = hide the keyboard
/// Identifies the guest focus this request belongs to; every event sent back must echo it.
@property (nonatomic, readonly) uint64_t focusId;
/// The last submitText sequence number the guest has processed; a correction is current only if it matches the
/// newest edit the player made.
@property (nonatomic, readonly) uint64_t ackSeq;
@property (nonatomic, readonly, copy) NSString *text;
@property (nonatomic, readonly, copy) NSString *placeholder;
@property (nonatomic, readonly) NSInteger keyboardType;
@property (nonatomic, readonly) NSInteger returnKeyType;
@property (nonatomic, readonly) NSInteger autocapitalizationType;
@property (nonatomic, readonly) NSInteger autocorrectionType;
@property (nonatomic, readonly) BOOL secure;
@property (nonatomic, readonly) BOOL multiline;
@property (nonatomic, readonly) BOOL keyInput;
@property (nonatomic, readonly) BOOL hasText;
@end

/// What came of a search for a number, or of a change (runtime/NumberFinder.hpp).
typedef NS_ENUM(NSInteger, HVMNumberAnswerKind) {
    HVMNumberAnswerKindDone,
    HVMNumberAnswerKindNothing,      // no place has it, or no longer has it. A search goes on with the places it had
    HVMNumberAnswerKindEverywhere,   // too many places
    HVMNumberAnswerKindTooBig,       // see `most`
    HVMNumberAnswerKindInternet,     // not in a game that may use the internet
    HVMNumberAnswerKindNotNow,       // only while the game is paused
    HVMNumberAnswerKindPartly,       // put back, but not everywhere: it can be tried again
};
/// Why a line of the game can have a rule of the player's, or not (runtime/NumberRules.hpp).
typedef NS_ENUM(NSInteger, HVMRuleFit) {
    HVMRuleFitYes,
    HVMRuleFitOurOwn,     // no line of the game did it, but a function of the system
    HVMRuleFitSeveral,    // that line writes more than one number at once
    HVMRuleFitNowhere,    // it is in no file of the game
    HVMRuleFitEveryone,   // it runs all the time for everything: a game made of scripts
};
@interface HVMRuleClue : NSObject
@property (nonatomic, readonly) HVMRuleFit fit;
@property (nonatomic, readonly, copy) NSDictionary<NSString *, id> *rule;
@property (nonatomic, readonly, copy) NSString *name;
@property (nonatomic, readonly) NSInteger down;
@property (nonatomic, readonly) NSInteger up;
@property (nonatomic, readonly) double before;
@property (nonatomic, readonly) double after;
@end
@interface HVMRuleEvent : NSObject
@property (nonatomic, readonly) NSInteger rule;
@property (nonatomic, readonly) double before;
@property (nonatomic, readonly) double after;
/// What was given to it is in there now.
@property (nonatomic, readonly) BOOL gift;
@end
@interface HVMCaughtPicture : NSObject
@property (nonatomic, readonly, copy) NSString *key;
@property (nonatomic, readonly) NSInteger width;
@property (nonatomic, readonly) NSInteger height;
@property (nonatomic, readonly) BOOL onScreen;
@property (nonatomic, readonly) BOOL swapped;
@property (nonatomic, readonly, nullable) CGImageRef small;
@end

@interface HVMNumberAnswer : NSObject
@property (nonatomic, readonly) HVMNumberAnswerKind kind;
@property (nonatomic, readonly) NSInteger places;
/// The largest number that they have room for.
@property (nonatomic, readonly) double most;
/// What a changed number is known by from then on.
@property (nonatomic, readonly) NSInteger identifier;
@end
@interface HVMFoundNumber : NSObject
@property (nonatomic, readonly) NSInteger identifier;
@property (nonatomic, readonly) double value;
/// What it was when the player found it.
@property (nonatomic, readonly) double before;
@property (nonatomic, readonly) BOOL held;
/// The game threw away what the number was in.
@property (nonatomic, readonly) BOOL lost;
@end

@interface HVMSession : NSObject
- (instancetype)initWithBundlePath:(NSString *)bundlePath homePath:(NSString *)homePath;
- (instancetype)init NS_UNAVAILABLE;

/// Runs on the game's thread before the game does, e.g. to back up its save. The player can leave
/// meanwhile, as during loading. Called once; takes effect at start.
@property (nonatomic, copy, nullable) void (^beforeLaunch)(void);
/// Runs on the game's thread once the game is gone, however it ended. Unlike onExit it also runs when nothing
/// holds on to this session any more, as after the player closed the game's screen.
@property (nonatomic, copy, nullable) void (^afterExit)(void);
@property (nonatomic, copy, nullable) void (^onFrame)(CGImageRef image);
/// The layer that shows the guest's OpenGL ES drawable when it renders on the GPU
/// (useGPU). onFrame images are then an overlay with a transparent hole over it.
/// Sized in drawable pixels; the player scales it like the frame image.
@property (nonatomic, copy, nullable) void (^onGLLayer)(CALayer *_Nullable layer);
@property (nonatomic, readonly, nullable) CALayer *glLayer;
/// Render OpenGL ES on the GPU (default YES). NO uses the software rasterizer.
/// Takes effect at start.
@property (nonatomic) BOOL useGPU;
/// A game the player is playing (not a Test All Games run). Its run log is kept under
/// Documents/Logs/Play, apart from test logs, so a test export can include it. Takes effect at start.
@property (nonatomic) BOOL playSession;
/// Capture a private replay with guest file contents and network replies for this launch.
@property (nonatomic) BOOL detailedRecording;
/// The player's per-game "Allow internet" switch: real sockets and name lookups instead of the
/// offline network. Off by default. Takes effect at start.
@property (nonatomic) BOOL allowInternet;
/// Experimental, per game: display links every frame and 30 fps timers at 60 (game may run fast).
@property (nonatomic) BOOL unlockFrameRate;
/// Phase E1: persist decoded ARM/Thumb Op blocks across launches (default YES).
@property (nonatomic) BOOL useBlockCache;
/// Per-game "Higher resolution" (GPU only): the most the game's drawable is enlarged (1 = off, 2, 3; default 1).
@property (nonatomic) NSInteger resolutionScale;
/// With resolutionScale > 1: the display's short side in pixels, so the factor stops at what it can show.
@property (nonatomic) NSInteger displayShortSidePixels;
/// Android window height at a 320-point portrait width. Zero retains the standard 16:9 window.
@property (nonatomic) NSInteger androidScreenHeight;
/// "Boot into Android" (docs/ANDROID_ENVIRONMENT.md): the folder with Android's own framework. The bundle is then one of
/// Android's own apps, such as its home screen. nil: a game, which runs as it always does. Set before start.
@property (nonatomic, copy, nullable) NSString *androidSystem;
/// The player's Android games, which the home screen lists.
@property (nonatomic, copy) NSArray<NSString *> *androidApps;
/// What to open in the bundle, from the nextIntent of the one before.
@property (nonatomic, copy, nullable) NSString *androidIntent;
/// A game that was opened from Android's home screen: its notifications go into this file, for the status bar there.
@property (nonatomic, copy, nullable) NSString *androidNotices;
/// The app that this one opened, known in onExit: one of Android's own apps or of androidApps. nil: none.
@property (nonatomic, readonly, copy, nullable) NSString *nextApp;
@property (nonatomic, readonly, copy, nullable) NSString *nextIntent;
/// "Sharper 2D": the game's picture is enlarged along its edges, not across them. And the look: "vivid", "old-tv",
/// "comic", "protan", "deutan" or "tritan"; "" is none. Both need displayShortSidePixels, and leave the game itself
/// alone (runtime/gl/Finish.hpp). With the software renderer only a look's colours show.
@property (nonatomic) BOOL sharpPicture;
@property (nonatomic, copy) NSString *look;
/// Test runs: check every GL call for errors and count draws (slower). Read the
/// results from diagnostics (glErrors, glDraws, glEmptyPresents, glLastFrameDraws)
/// and glErrorLog. Set before start.
@property (nonatomic) BOOL glTrace;
/// glTrace: the first distinct GL errors, "call -> 0xCODE [main|worker]".
@property (nonatomic, readonly, copy) NSArray<NSString *> *glErrorLog;
/// Path to the current session's input/seed recording (`last-session.hvmrec`).
@property (nonatomic, readonly, copy, nullable) NSString *recordingPath;
/// Safe-mode fallback identifier (e.g. "gles1-emulation"), if launched with one.
@property (nonatomic, copy, nullable) NSString *safeModeFallback;
/// Safe-mode fallback: force GLES1-over-ES2 emulation.
@property (nonatomic) BOOL gles1Emulate;
/// Safe-mode fallback: cap reported GL_MAX_TEXTURE_SIZE (0 = default 4096).
@property (nonatomic) uint32_t maxTextureSize;
/// Safe-mode fallback: override guest memory budget in bytes (0 = default).
@property (nonatomic) uint64_t memoryBudgetBytes;
/// The player's choices on the game's page. Left alone, a game sees what it always saw. Set before start.
///
/// How far the game's date is from today, in seconds. Its clock runs on from there.
@property (nonatomic) int64_t clockShiftSeconds;
/// "de", "pt-BR", "zh-Hans" (+[HVMEngine languagesOfAppAtPath:]). nil: English.
@property (nonatomic, copy, nullable) NSString *language;
/// A game made for iPhone and iPad starts as on an iPad.
@property (nonatomic) BOOL tabletVersion;
/// Where this save's achievements and scores are kept. nil: the game finds nobody signed in to Game Center.
@property (nonatomic, copy, nullable) NSString *trophyFile;
/// What the game calls the player who is signed in.
@property (nonatomic, copy, nullable) NSString *playerName;
/// The game wants the phone to vibrate (main queue). nil: the phone has no motor.
@property (nonatomic, copy, nullable) void (^onVibrate)(HVMVibration *vibration);
/// An achievement was completed, or the game shows a notice (then `achievement` is NO). Main queue.
@property (nonatomic, copy, nullable) void (^onTrophy)(NSString *title, NSString *message, BOOL achievement);
/// How loud the game's music and its effects are, 0...1; 1 is how the game has them. May change while it plays.
@property (nonatomic) float musicLevel;
@property (nonatomic) float effectLevel;
/// Slow motion (0.25) and fast forward (4): how fast time goes by for the game. 1 is its own speed. May change while it plays.
@property (nonatomic) double speed;
/// How fast that is right now: fast forward goes no faster than the phone can run the game.
@property (nonatomic, readonly) double currentSpeed;
/// The player listens to something else, so the game's own music is silent.
@property (nonatomic, readonly) BOOL otherMusicPlays;
/// Has the next frame that the graphics chip draws copied, for `stillPicture`. That frame takes a little longer.
- (void)keepNextFrame;
/// The game as it was then, upright for `orientation` (a guest UIInterfaceOrientation), with `overlay` (the last onFrame
/// image) over it; `longSide` pixels at most. nil: no frame was copied since the last time, or there is nothing to see on it.
- (nullable CGImageRef)newStillPictureWithOverlay:(nullable CGImageRef)overlay orientation:(NSInteger)orientation longSide:(NSInteger)longSide CF_RETURNS_RETAINED;
/// "Change a number", while the game is paused. The work is done one after the other off the main thread, and `then` comes
/// on it. A number as the screen shows it: 1,440 with a step of 1, 2.50 with 0.01, and 12.5K is 12,500 with a step of 100.
/// The first search looks everywhere, and the ones after it only at the places that are left.
- (void)findNumber:(double)value step:(double)step then:(void (^)(HVMNumberAnswer *answer))then NS_SWIFT_NAME(findNumber(_:step:then:));
- (void)startNumberSearchOver;
/// In all places that are left.
- (void)changeNumberTo:(double)value then:(void (^)(HVMNumberAnswer *answer))then NS_SWIFT_NAME(changeNumber(to:then:));
/// The numbers that were changed, as they are now.
- (void)listNumbers:(void (^)(NSArray<HVMFoundNumber *> *numbers))then NS_SWIFT_NAME(listNumbers(then:));
- (void)setNumber:(NSInteger)identifier to:(double)value then:(void (^)(HVMNumberAnswer *answer))then NS_SWIFT_NAME(setNumber(_:to:then:));
- (void)putNumberBack:(NSInteger)identifier then:(void (^)(HVMNumberAnswer *answer))then NS_SWIFT_NAME(putNumberBack(_:then:));
/// Whenever the game changes it, it gets its value back.
- (void)holdNumber:(NSInteger)identifier on:(BOOL)on then:(void (^)(HVMNumberAnswer *answer))then NS_SWIFT_NAME(holdNumber(_:on:then:));
- (void)forgetNumber:(NSInteger)identifier;

/// "Rule hunter" (runtime/NumberRules.hpp). A rule is a dictionary of what GameRule.swift keeps in its file. These answer on
/// the main thread, and only while the game is paused; the three without `then` work at any time.
/// `identifier`: a number of listNumbers, or 0 for what the search is left with. From then on the game is watched while it goes on.
- (void)huntRuleOf:(NSInteger)identifier then:(void (^)(HVMNumberAnswer *answer))then NS_SWIFT_NAME(huntRule(of:then:));
/// Ends the hunt. The best line first.
- (void)takeRuleClues:(void (^)(NSArray<HVMRuleClue *> *clues))then NS_SWIFT_NAME(takeRuleClues(then:));
/// All rules of the game at once. Answers with the identifiers of those that don't fit this version of it.
- (void)setRules:(NSArray<NSDictionary<NSString *, id> *> *)rules then:(void (^)(NSArray<NSNumber *> *strangers))then NS_SWIFT_NAME(setRules(_:then:));
/// Those of the last setRules, or of firstRules, that don't fit this version of the game. At any time.
@property (nonatomic, readonly) NSArray<NSNumber *> *strangeRules;
/// The next time the game changes the number of this rule, it gets this much more.
- (void)giveToRule:(NSInteger)rule amount:(double)amount NS_SWIFT_NAME(give(toRule:amount:));
/// What the rules saw since the last call.
- (NSArray<HVMRuleEvent *> *)takeRuleEvents;
/// On how many of the game's numbers a rule acted so far: enemies may share a line with the player.
- (NSDictionary<NSNumber *, NSNumber *> *)rulePlaces;
/// The rules from the start of the game on.
@property (nonatomic, copy) NSArray<NSDictionary<NSString *, id> *> *firstRules;

/// "Catch pictures" (runtime/gl/PictureCatcher.hpp). The folder with the player's pictures; set before start.
@property (nonatomic, copy, nullable) NSString *pictureFolder;
/// What the game draws from now on counts as "on the screen".
- (void)watchPictures;
- (void)collectSounds:(BOOL)enabled then:(void (^)(NSArray<NSData *> *clips))then NS_SWIFT_NAME(collectSounds(_:then:));
/// While the game is paused, answered on the main thread.
- (void)lookAtPictures:(void (^)(NSArray<HVMCaughtPicture *> *pictures))then NS_SWIFT_NAME(lookAtPictures(then:));
/// Writes the game's own picture into the folder.
- (void)savePicture:(NSString *)key then:(void (^)(BOOL done))then NS_SWIFT_NAME(savePicture(_:then:));
/// The files in the folder changed.
- (void)reloadPictures:(void (^)(NSInteger changed))then NS_SWIFT_NAME(reloadPictures(then:));

/// What the player's own rules do for a while: see runtime/gl/ScreenEffect.hpp and audio/SoundEffect.hpp for
/// the names. nil: the game as it is.
@property (nonatomic, copy, nullable) NSString *screenEffect;
@property (nonatomic, copy, nullable) NSString *soundEffect;
/// Corruption Mode (runtime/Corruptor.hpp). Off by default. Set before start.
@property (nonatomic) BOOL corruptionEnabled;
@property (nonatomic) float corruptionIntervalSeconds;
@property (nonatomic) NSInteger corruptionMaxCount;
@property (nonatomic) BOOL corruptionAffectMemory;
@property (nonatomic) BOOL corruptionAffectGraphics;
@property (nonatomic) BOOL corruptionAffectAudio;
/// 1 a little, 2 wild, 3 total chaos.
@property (nonatomic) NSInteger corruptionStrength;
/// The same number gives the same glitches in the same order. 0: new ones.
@property (nonatomic) uint32_t corruptionSeed;
/// The one that this game goes by, 0 before it runs.
@property (nonatomic, readonly) uint32_t runningCorruptionSeed;
@property (nonatomic, readonly) NSInteger activeCorruptions;
/// The newest one, in words. Empty without any.
@property (nonatomic, readonly) NSString *lastCorruption;
/// These three happen with the game's next picture.
- (void)triggerCorruptionBlast;
- (void)undoCorruption;
- (void)clearCorruptions;
@property (nonatomic, copy, nullable) void (^onLog)(NSString *line, HVMLogLevel level);
/// exitCode is the guest's exit status; crashReport is non-nil when it crashed (or failed to load).
@property (nonatomic, copy, nullable) void (^onExit)(NSInteger exitCode, NSString *_Nullable crashReport);
/// Emulated screen in points (known once the app has started; 320x480 or 320x568).
@property (nonatomic, readonly) CGSize screenSize;
/// Guest UIInterfaceOrientation (1...4). Read live from the guest, so it stays
/// current on the GPU path, where UIKit frames are no longer delivered every frame.
@property (nonatomic, readonly) NSInteger interfaceOrientation;
/// Git revision the emulator core was built from ("unknown" if not recorded).
@property (class, nonatomic, readonly) NSString *emulatorCommit;
/// Lifecycle background acknowledgement; not a filesystem replacement barrier.
@property (nonatomic, readonly, getter=isBackgrounded) BOOL backgrounded;
/// Guest frame-hook work, lifetime p95 in milliseconds; zero before samples.
@property (nonatomic, readonly) double frameTimeP95Milliseconds;
/// Frames shown so far (software composites and GPU presents).
@property (nonatomic, readonly) uint64_t framesPresented;
/// How many times its own size the game is drawn in at the moment (`resolutionScale` is the most). 0: it has drawn nothing with the graphics chip yet.
@property (nonatomic, readonly) NSInteger drawnScale;
/// It has stopped with an error, and `onExit` tells that as soon as its files are closed.
@property (nonatomic, readonly) BOOL hasCrashed;
/// Test counters while the game runs (empty before it starts and after it ends):
/// audioFramesRendered, audibleFrames, musicFrames, effectFrames, musicVoices,
/// effectVoices, finishedMixVoices (the game mixes its sound itself, so music and effects can't be told apart), audioPeak (0...1, the game's own volume, before outputVolume),
/// offscreenPresents (GL frames drawn to a layer the screen doesn't show),
/// faultsToApp (bad accesses handed to the game's signal handler),
/// missingCount (distinct missing functions/APIs called), timeToFirstFrameMs.
@property (nonatomic, readonly, copy) NSDictionary<NSString *, NSNumber *> *diagnostics;
/// Where the time goes: wallSeconds, guestMIPS (millions of guest instructions per second),
/// frames (60 Hz frame loop passes), avg/p50/p95/p99/maxFrameMs (time inside one pass),
/// slowFrames (passes over 16.7 ms), compositeMs, presentWaitMs (GL presents held back to the display rate).
@property (nonatomic, readonly, copy) NSDictionary<NSString *, NSNumber *> *perfDetail;
/// Host output gain, 0...1. Does not change guest audio source gains.
@property (nonatomic) float outputVolume;
@property (nonatomic, readonly, getter=isRunning) BOOL running;
/// JSON captured before the guest process is released.
@property (nonatomic, readonly, copy, nullable) NSString *crashBundle;
/// When YES, missing functions log and return 0 instead of stopping the app.
@property (nonatomic) BOOL keepGoing;

/// A guest text field gained or lost focus, or its text changed behind the keyboard (main queue).
@property (nonatomic, copy, nullable) void (^onTextInput)(HVMTextInputRequest *request);
@property (nonatomic, copy, nullable) void (^onDocumentPicker)(HVMDocumentPickerRequest *request);
- (void)submitDocument:(nullable NSString *)sourcePath requestId:(uint64_t)requestId;
@property (nonatomic, copy, nullable) void (^onPhotoPicker)(HVMPhotoPickerRequest *request);
- (void)submitPhoto:(nullable NSData *)imageData requestId:(uint64_t)requestId;
/// The game plays or stops a video; the host shows it over the game (main queue).
@property (nonatomic, copy, nullable) void (^onMovie)(HVMMovieRequest *request);
/// The video ended, failed or was skipped: the game is told it finished.
- (void)movieFinished:(uint64_t)requestId;
/// The player's new full text for the focused guest field (delegate-checked in the guest). Dropped by the guest if
/// focusId is no longer the focused field's.
- (void)submitText:(NSString *)text focusId:(uint64_t)focusId sequence:(uint64_t)sequence;
/// Incremental UIKeyInput events for custom guest responders that own their text and caret.
- (void)insertText:(NSString *)text focusId:(uint64_t)focusId;
- (void)deleteBackwardForFocus:(uint64_t)focusId;
/// The return key was pressed on the host keyboard.
- (void)submitReturnKeyForFocus:(uint64_t)focusId;
/// The player dismissed the host keyboard; the guest field resigns first responder (if it allows).
- (void)dismissKeyboardForFocus:(uint64_t)focusId;

- (void)start;
/// Stops immediately (no chance to save).
- (void)stop;
/// Tells the app it's being closed (resign active, enter background, will terminate) so it
/// can save, then stops it. onExit follows; a hung app is stopped after a few seconds.
- (void)stopGracefully;
/// At once, for a player who has waited long enough for the game to save.
- (void)stopNow;
/// HydrogenVM went to the background: the app gets its background callbacks (and saves),
/// then is paused. enterForeground resumes it.
- (void)enterBackground;
- (void)enterForeground;
/// Touch in emulated-screen points (portrait).
- (void)touch:(HVMTouchPhase)phase x:(float)x y:(float)y finger:(NSUInteger)finger;
/// Accelerometer in g, device axes (portrait), like UIAcceleration.
- (void)setAccelerationX:(double)x y:(double)y z:(double)z;
/// Android key event (e.g. KEYCODE_BACK = 4, controller buttons).
- (void)sendAndroidKey:(int32_t)keyCode down:(BOOL)down;
/// Android joystick axes (-1...1).
- (void)sendJoystickLX:(float)lx ly:(float)ly rx:(float)rx ry:(float)ry hatX:(float)hatX hatY:(float)hatY;
@end

@interface HVMCrashJournal : NSObject
+ (void)installSignalHandlers;
+ (void)openSignalFile:(NSString *)path;
+ (void)closeSignalFile;
+ (uint64_t)availableMemory;
@end

@interface HVMEngine : NSObject
/// Whether a 4 GB guest arena can be reserved on this device (entitlement check).
+ (BOOL)canReserveGuestArena:(NSString *_Nullable *_Nullable)error;
/// Number of currently live 4 GB guest arenas.
+ (NSUInteger)liveGuestArenaCount;
/// Wait up to timeout seconds for all live guest arenas to be released.
+ (BOOL)waitForGuestArenaRelease:(NSTimeInterval)timeout;
+ (BOOL)waitForGuestArenaRelease:(NSTimeInterval)timeout targetCount:(NSUInteger)targetCount;
/// Runs a small built-in ARM + Thumb program and times it. Call off the main thread.
+ (HVMSelfTestResult *)runSelfTest;
/// Extract an .ipa into appsRoot/<bundle id>/<Name>.app. Call off the main thread.
+ (nullable HVMAppInfo *)importIPA:(NSString *)ipaPath intoDirectory:(NSString *)appsRoot error:(NSError **)error;
/// Import an Android .apk (32-bit ARM native code) into the same Apps folder.
+ (nullable HVMAppInfo *)importAPK:(NSString *)apkPath intoDirectory:(NSString *)appsRoot error:(NSError **)error;
/// The phone's battery, for Android's status bar: 0 to 100.
+ (void)setBattery:(NSInteger)percent charging:(BOOL)charging;
/// Makes the folder for HVMSession.androidSystem from the archive that the app brings along. Quick when it is there already.
/// Call off the main thread.
+ (BOOL)installAndroidSystem:(NSString *)archive into:(NSString *)folder error:(NSError **)error;
/// Inspect an already extracted .app.
+ (nullable HVMAppInfo *)appInfoAtPath:(NSString *)appPath;
/// The languages a game brings along, as "de" or "pt-BR", English first. Empty when it doesn't say. Reads its folder.
+ (NSArray<NSString *> *)languagesOfAppAtPath:(NSString *)appPath;
/// A picture as "Sharper 2D" and a look (see HVMSession.look) show it, enlarged for a display whose short side has that
/// many pixels. With neither it is only enlarged. nil: it can't be read.
+ (nullable CGImageRef)finishedPicture:(CGImageRef)picture look:(NSString *)look sharp:(BOOL)sharp forDisplay:(NSInteger)shortSide CF_RETURNS_RETAINED;
/// Decode an image file with the engine's decoder (handles Xcode-crushed CgBI PNGs).
+ (nullable CGImageRef)decodeImageAtPath:(NSString *)path CF_RETURNS_RETAINED;
/// A sound file as a .wav that every player in iOS takes. nil: there is no sound in it that the engine can read.
+ (nullable NSData *)waveFromSound:(NSData *)file NS_SWIFT_NAME(wave(ofSound:));
/// What to write in the place of the game's sound at `original` so that `made` is heard instead: a file of the same kind
/// (runtime/audio/SoundFile.hpp). nil: `made` can't be turned into that kind.
+ (nullable NSData *)soundLikeFileAtPath:(NSString *)original from:(NSData *)made NS_SWIFT_NAME(sound(likeFileAt:from:));
/// Install the CoreText text renderer and what ImageIO reads and writes (call once at launch).
+ (void)installPlatformServices;
/// Choose ONE safe-mode fallback id from a crash report/log and current session settings.
+ (nullable NSString *)chooseFallbackForCrashReport:(NSString *)crashReport
                                     internetAccess:(BOOL)internetAccess
                                    unlockFrameRate:(BOOL)unlockFrameRate
                                       gles1Emulate:(BOOL)gles1Emulate
                                     maxTextureSize:(uint32_t)maxTextureSize;
/// Human-readable label for a safe-mode fallback id.
+ (nullable NSString *)fallbackLabelForId:(NSString *)fallbackId;
@end

NS_ASSUME_NONNULL_END
