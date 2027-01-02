#import "HVMEngine.h"
#import "HostGLEAGL.h"
#import "TlsBridgeApple.h"
#import "HttpClientApple.h"
#import <QuartzCore/QuartzCore.h>
#import <CoreText/CoreText.h>
#import <ImageIO/ImageIO.h>
#import <AVFoundation/AVFoundation.h>
#import <UIKit/UIKit.h>
#include "core/memory/GuestArena.hpp"
#include "loader/AppBundle.hpp"
#include "loader/Apk.hpp"
#include "loader/AndroidSystem.hpp"
#include "loader/Languages.hpp"
#include "runtime/MemoryDiagnostics.hpp"
#include "runtime/Process.hpp"
#include "runtime/android/Android.hpp"
#include "runtime/NumberFinder.hpp"
#include "runtime/NumberRules.hpp"
#include "runtime/compat/Profiles.hpp"
#include "runtime/audio/Audio.hpp"
#include "runtime/audio/SoundFile.hpp"
#include "runtime/gl/Finish.hpp"
#include "runtime/gl/HostGL.hpp"
#include "runtime/gl/PictureCatcher.hpp"
#include "runtime/gl/ScreenEffect.hpp"
#include "runtime/graphics/ArtFile.hpp"
#include "runtime/graphics/Graphics.hpp"
#include "runtime/museum/Museum.hpp"
#include "runtime/Trophies.hpp"
#include "runtime/uikit/UIKit.hpp"
#include "selftest/SelfTest.hpp"
#include <pthread.h>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <span>
#include <unordered_map>
#include <vector>

namespace RT = Hydrogen::Runtime;
namespace G = Hydrogen::Graphics;
namespace M = Hydrogen::Museum;

// An image of the picture's own, to be released by the caller.
static CGImageRef newImage(const RT::Pixels &picture) {
    NSData *data = [NSData dataWithBytes:picture.rgba.data() length:picture.rgba.size()];
    CGDataProviderRef provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)data);
    CGColorSpaceRef colors = CGColorSpaceCreateDeviceRGB();
    CGImageRef image = CGImageCreate(size_t(picture.width), size_t(picture.height), 8, 32, size_t(picture.width) * 4, colors,
                                     kCGImageAlphaNoneSkipLast | kCGBitmapByteOrder32Big, provider, nullptr, true, kCGRenderingIntentDefault);
    CGColorSpaceRelease(colors);
    CGDataProviderRelease(provider);
    return image;
}
// Whatever the image is made of, over black. Empty if it is too large to be a game's picture.
static RT::Pixels pixelsOf(CGImageRef image) {
    RT::Pixels p;
    const size_t w = CGImageGetWidth(image), h = CGImageGetHeight(image);
    if (!w || !h || w > 4096 || h > 4096) return p;
    p.width = int(w);
    p.height = int(h);
    p.rgba.assign(w * h * 4, 0);
    CGColorSpaceRef colors = CGColorSpaceCreateDeviceRGB();
    CGContextRef context = CGBitmapContextCreate(p.rgba.data(), w, h, 8, w * 4, colors, uint32_t(kCGImageAlphaNoneSkipLast) | uint32_t(kCGBitmapByteOrder32Big));
    CGColorSpaceRelease(colors);
    if (!context) return {};
    CGContextDrawImage(context, CGRectMake(0, 0, CGFloat(w), CGFloat(h)), image);
    CGContextRelease(context);
    return p;
}
static NSString *str(const std::string &s) {
    return [[NSString alloc] initWithBytes:s.data() length:s.size() encoding:NSUTF8StringEncoding]
        ?: [[NSString alloc] initWithBytes:s.data() length:s.size() encoding:NSISOLatin1StringEncoding] ?: @"";
}

// ------------------------------------------------------------ self test ---

@interface HVMSelfTestResult ()
- (instancetype)initWithResult:(const Hydrogen::SelfTestResult &)r;
@end

@implementation HVMSelfTestResult
- (instancetype)initWithResult:(const Hydrogen::SelfTestResult &)r {
    if ((self = [super init])) {
        _passed = r.passed;
        _mips = r.mips;
        _instructions = r.instructions;
        _detail = str(r.detail);
    }
    return self;
}
@end

// ------------------------------------------------------------- app info ---

@interface HVMAppInfo ()
- (instancetype)initWithInfo:(const Hydrogen::Loader::AppInfo &)a;
@end

@implementation HVMAppInfo
- (instancetype)initWithInfo:(const Hydrogen::Loader::AppInfo &)a {
    if ((self = [super init])) {
        _bundlePath = str(a.bundlePath);
        _bundleIdentifier = str(a.bundleId);
        _name = str(a.name);
        _displayName = a.displayName.empty() ? _name : str(a.displayName);
        _version = str(a.version);
        _minimumOSVersion = str(a.minimumOS);
        _iconPath = a.iconPaths.empty() ? nil : str(a.iconPaths.front());
        _runnable = a.runnable;
        _encrypted = a.encrypted;
        _isAndroid = !a.androidLibrary.empty() || a.minimumOS == "Android";
        _engine = str(a.engine);
        _engineSupported = a.engineSupport == "driver";
        _problem = str(a.problem);
        NSMutableArray<NSString *> *files = [NSMutableArray array];
        for (const auto &file : a.expansionFiles) [files addObject:str(file)];
        _expansionFiles = [files copy];
        const auto &family = a.deviceFamily;
        const bool phone = std::find(family.begin(), family.end(), 1) != family.end(), tablet = std::find(family.begin(), family.end(), 2) != family.end();
        _hasTabletVersion = phone && tablet;
        _onlyTablet = tablet && !phone;
    }
    return self;
}
@end

// ------------------------------------------------------------- trophies ---

@interface HVMAchievement ()
- (instancetype)initWith:(const RT::Trophies::Achievement &)a name:(NSString *)name;
@end
@implementation HVMAchievement
- (instancetype)initWith:(const RT::Trophies::Achievement &)a name:(NSString *)name {
    if ((self = [super init])) {
        _identifier = str(a.id);
        _name = [name copy];
        _percent = a.percent;
        _earned = a.earned ? [NSDate dateWithTimeIntervalSinceReferenceDate:a.earned] : nil;
    }
    return self;
}
@end

@interface HVMHighScore ()
- (instancetype)initWith:(const RT::Trophies::Board &)b name:(NSString *)name;
@end
@implementation HVMHighScore
- (instancetype)initWith:(const RT::Trophies::Board &)b name:(NSString *)name {
    if ((self = [super init])) {
        _identifier = str(b.id);
        _name = [name copy];
        _highest = b.highest.value; _lowest = b.lowest; _latest = b.latest; _count = b.count;
        _latestDate = [NSDate dateWithTimeIntervalSinceReferenceDate:b.latestAt];
    }
    return self;
}
@end

@implementation HVMTrophies
- (instancetype)initWithFile:(NSString *)path bundleIdentifier:(NSString *)bundleIdentifier {
    if ((self = [super init])) {
        const RT::Trophies all(path.fileSystemRepresentation, bundleIdentifier.UTF8String ?: "");
        NSMutableArray *achievements = [NSMutableArray array], *scores = [NSMutableArray array];
        for (const auto &a : all.achievements()) [achievements addObject:[[HVMAchievement alloc] initWith:a name:str(all.achievementName(a.id))]];
        for (const auto &b : all.boards()) [scores addObject:[[HVMHighScore alloc] initWith:b name:str(all.boardName(b.id))]];
        _achievements = [achievements copy];
        _scores = [scores copy];
    }
    return self;
}
@end

// ------------------------------------------------------------ vibration ---

@interface HVMVibration ()
- (instancetype)initWith:(const RT::Vibration &)v;
@end
@implementation HVMVibration
- (instancetype)initWith:(const RT::Vibration &)v {
    if ((self = [super init])) {
        NSMutableArray<NSNumber *> *pattern = [NSMutableArray array];
        for (const uint32_t ms : v.pattern) [pattern addObject:@(ms)];
        _classic = v.classic;
        _pattern = [pattern copy];
        _repeatFrom = v.repeatFrom;
    }
    return self;
}
@end

// ------------------------------------------------------ change a number ---

@interface HVMNumberAnswer ()
- (instancetype)initWith:(const RT::NumberFinder::Result &)result;
@end
@implementation HVMNumberAnswer
- (instancetype)initWith:(const RT::NumberFinder::Result &)result {
    if ((self = [super init])) {
        switch (result.answer) {
        case RT::NumberFinder::Answer::Done: _kind = HVMNumberAnswerKindDone; break;
        case RT::NumberFinder::Answer::None: _kind = HVMNumberAnswerKindNothing; break;
        case RT::NumberFinder::Answer::Everywhere: _kind = HVMNumberAnswerKindEverywhere; break;
        case RT::NumberFinder::Answer::TooBig: _kind = HVMNumberAnswerKindTooBig; break;
        case RT::NumberFinder::Answer::Internet: _kind = HVMNumberAnswerKindInternet; break;
        case RT::NumberFinder::Answer::NotNow: _kind = HVMNumberAnswerKindNotNow; break;
        case RT::NumberFinder::Answer::Partly: _kind = HVMNumberAnswerKindPartly; break;
        }
        _places = NSInteger(result.places);
        _most = result.most;
        _identifier = result.id;
    }
    return self;
}
@end

@interface HVMFoundNumber ()
- (instancetype)initWith:(const RT::NumberFinder::Number &)number;
@end
@implementation HVMFoundNumber
- (instancetype)initWith:(const RT::NumberFinder::Number &)number {
    if ((self = [super init])) {
        _identifier = number.id;
        _value = number.value;
        _before = number.before;
        _held = number.held;
        _lost = number.lost;
    }
    return self;
}
@end

// Between a rule and the dictionary that GameRule.swift keeps in a file.
static NSDictionary<NSString *, id> *dictionaryOf(const RT::NumberRule &r) {
    return @{@"program" : str(r.program), @"line" : @(r.line), @"code" : [NSString stringWithFormat:@"%016llx", (unsigned long long)r.code],
             @"skip" : @(r.skip), @"size" : @(r.size), @"fraction" : @(r.fraction), @"scale" : @(r.scale), @"most" : @(r.most)};
}
static std::vector<RT::NumberRule> rulesOf(NSArray<NSDictionary<NSString *, id> *> *all) {
    std::vector<RT::NumberRule> rules;
    for (NSDictionary<NSString *, id> *d in all) {
        NSString *program = d[@"program"], *code = d[@"code"];
        if (![program isKindOfClass:NSString.class] || ![code isKindOfClass:NSString.class]) continue;
        const auto number = [d](NSString *key) { id v = d[key]; return [v isKindOfClass:NSNumber.class] ? [v doubleValue] : 0.0; };
        RT::NumberRule r;
        r.id = int(number(@"id"));
        r.program = program.UTF8String ?: "";
        r.line = uint32_t(number(@"line"));
        r.code = std::strtoull(code.UTF8String ?: "", nullptr, 16);
        r.skip = uint8_t(std::clamp(number(@"skip"), 0.0, 255.0));
        r.size = uint8_t(std::clamp(number(@"size"), 0.0, 8.0));
        r.fraction = number(@"fraction") != 0;
        r.scale = number(@"scale");
        r.most = number(@"most");
        r.way = int(std::clamp(number(@"way"), -1.0, 1.0));
        r.does = RT::NumberRule::Does(int(std::clamp(number(@"does"), 0.0, 2.0)));
        r.amount = number(@"amount");
        rules.push_back(std::move(r));
    }
    return rules;
}

@interface HVMRuleClue ()
- (instancetype)initWith:(const RT::NumberRules::Clue &)clue;
@end
@implementation HVMRuleClue
- (instancetype)initWith:(const RT::NumberRules::Clue &)clue {
    if ((self = [super init])) {
        switch (clue.fits) {
        case RT::NumberRules::Fits::Yes: _fit = HVMRuleFitYes; break;
        case RT::NumberRules::Fits::OurOwn: _fit = HVMRuleFitOurOwn; break;
        case RT::NumberRules::Fits::Several: _fit = HVMRuleFitSeveral; break;
        case RT::NumberRules::Fits::Nowhere: _fit = HVMRuleFitNowhere; break;
        case RT::NumberRules::Fits::Everyone: _fit = HVMRuleFitEveryone; break;
        }
        _rule = dictionaryOf(clue.rule);
        _name = str(clue.name);
        _down = clue.down;
        _up = clue.up;
        _before = clue.before;
        _after = clue.after;
    }
    return self;
}
@end

@interface HVMRuleEvent ()
- (instancetype)initWith:(const RT::NumberRules::Event &)event;
@end
@implementation HVMRuleEvent
- (instancetype)initWith:(const RT::NumberRules::Event &)event {
    if ((self = [super init])) {
        _rule = event.rule;
        _before = event.before;
        _after = event.after;
        _gift = event.gift;
    }
    return self;
}
@end

namespace { CGImageRef newImage(const G::Image &picture); }
@interface HVMCaughtPicture ()
- (instancetype)initWith:(const RT::PictureCatcher::Caught &)caught;
@end
@implementation HVMCaughtPicture
- (instancetype)initWith:(const RT::PictureCatcher::Caught &)caught {
    if ((self = [super init])) {
        _key = str(caught.key);
        _width = caught.width;
        _height = caught.height;
        _onScreen = caught.onScreen;
        _swapped = caught.swapped;
        if (!caught.small.empty()) {   // with what is seen through, as CoreGraphics wants it
            G::Image image;
            image.width = caught.small.width;
            image.height = caught.small.height;
            image.rgba = caught.small.rgba;
            auto &c = image.rgba;
            bool straight = false;
            for (size_t i = 0; i + 3 < c.size() && !straight; i += 4) straight = std::max({c[i], c[i + 1], c[i + 2]}) > c[i + 3];
            for (size_t i = 0; straight && i + 3 < c.size(); i += 4) {
                for (size_t k = 0; k < 3; ++k) c[i + k] = uint8_t(c[i + k] * c[i + 3] / 255);
            }
            _small = newImage(image);
        }
    }
    return self;
}
- (void)dealloc {
    if (_small) CGImageRelease(_small);
}
@end

// ------------------------------------------------------- platform hooks ---

namespace {

// CoreText-backed text: real fonts instead of the built-in bitmap font.
struct CoreTextBackend final : G::TextBackend {
    std::mutex mu;
    NSCache<NSString *, id> *fonts = [NSCache new];

    static NSString *normalized(NSString *n) {
        return [[n.lowercaseString stringByReplacingOccurrencesOfString:@" " withString:@""]
            stringByReplacingOccurrencesOfString:@"-" withString:@""];
    }

    // Returns a +1 font.
    CTFontRef font(const G::FontDesc &f, float scale) {
        NSString *key = [NSString stringWithFormat:@"%s|%g|%d%d", f.name.c_str(), f.size * scale, f.bold, f.italic];
        std::lock_guard<std::mutex> lk(mu);
        if (id cached = [fonts objectForKey:key]) return (CTFontRef)CFRetain((__bridge CFTypeRef)cached);
        const CGFloat size = std::max(1.0f, f.size * scale);
        CTFontRef base = nullptr;
        if (!f.name.empty()) {
            NSString *want = str(f.name);
            base = CTFontCreateWithName((__bridge CFStringRef)want, size, nullptr);
            // CoreText substitutes silently for unknown names; prefer the system font then.
            NSString *ps = normalized((__bridge_transfer NSString *)CTFontCopyPostScriptName(base));
            NSString *fam = normalized((__bridge_transfer NSString *)CTFontCopyFamilyName(base));
            NSString *w = normalized(want);
            NSString *wFamily = normalized([want componentsSeparatedByString:@"-"].firstObject ?: want);
            if (![ps hasPrefix:wFamily] && ![fam hasPrefix:wFamily] && ![w hasPrefix:fam]) {
                CFRelease(base);
                base = nullptr;
            }
        }
        if (!base) base = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, size, nullptr);
        CTFontSymbolicTraits traits = (f.bold ? kCTFontTraitBold : 0) | (f.italic ? kCTFontTraitItalic : 0);
        if (traits) {
            if (CTFontRef styled = CTFontCreateCopyWithSymbolicTraits(base, size, nullptr, traits, traits)) {
                CFRelease(base);
                base = styled;
            }
        }
        [fonts setObject:(__bridge id)base forKey:key];
        return base;
    }

    // The font's tables, reassembled into a standalone sfnt (system fonts live in .ttc
    // collections, which the TrueType loader does not read).
    std::vector<uint8_t> fontFile(const G::FontDesc &f) override {
        CTFontRef ft = font(f, 1);
        std::vector<uint8_t> out;
        if (!ft) return out;
        CFArrayRef tags = CTFontCopyAvailableTables(ft, kCTFontTableOptionNoOptions);
        std::vector<std::pair<uint32_t, NSData *>> tables;
        for (CFIndex i = 0; tags && i < CFArrayGetCount(tags); ++i) {
            const uint32_t tag = uint32_t(uintptr_t(CFArrayGetValueAtIndex(tags, i)));
            if (CFDataRef d = CTFontCopyTable(ft, tag, kCTFontTableOptionNoOptions))
                tables.push_back({tag, (__bridge_transfer NSData *)d});
        }
        if (tags) CFRelease(tags);
        CFRelease(ft);
        if (tables.empty()) return out;
        std::sort(tables.begin(), tables.end(), [](auto &a, auto &b) { return a.first < b.first; });
        auto put16 = [&](uint32_t v) { out.push_back(uint8_t(v >> 8)); out.push_back(uint8_t(v)); };
        auto put32 = [&](uint32_t v) { put16(v >> 16); put16(v & 0xFFFF); };
        const uint32_t n = uint32_t(tables.size());
        uint32_t pow2 = 1, log2 = 0;
        while (pow2 * 2 <= n) { pow2 *= 2; ++log2; }
        put32(0x00010000); put16(n); put16(pow2 * 16); put16(log2); put16(n * 16 - pow2 * 16);
        uint32_t offset = 12 + n * 16;
        for (auto &[tag, data] : tables) {
            put32(tag); put32(0); put32(offset); put32(uint32_t(data.length));
            offset += (uint32_t(data.length) + 3) & ~3u;
        }
        for (auto &[tag, data] : tables) {
            const uint8_t *b = static_cast<const uint8_t *>(data.bytes);
            out.insert(out.end(), b, b + data.length);
            while (out.size() % 4) out.push_back(0);
        }
        return out;
    }

    std::vector<CTLineRef> lines(const std::string &s, CTFontRef ft) {
        std::vector<CTLineRef> out;
        NSString *text = str(s);
        NSDictionary *attrs = @{(__bridge id)kCTFontAttributeName: (__bridge id)ft,
                                (__bridge id)kCTForegroundColorFromContextAttributeName: @YES};
        for (NSString *ln in [text componentsSeparatedByString:@"\n"]) {
            NSAttributedString *as = [[NSAttributedString alloc] initWithString:ln attributes:attrs];
            out.push_back(CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)as));
        }
        return out;
    }

    G::TextLayout layoutFor(const std::vector<CTLineRef> &ls, CTFontRef ft, float scale) {
        G::TextLayout l;
        l.ascent = float(CTFontGetAscent(ft)) / scale;
        l.descent = float(CTFontGetDescent(ft)) / scale;
        l.lineHeight = float(std::ceil(CTFontGetAscent(ft) + CTFontGetDescent(ft) + CTFontGetLeading(ft))) / scale;
        for (CTLineRef line : ls) l.width = std::max(l.width, float(CTLineGetTypographicBounds(line, nullptr, nullptr, nullptr)) / scale);
        l.height = l.lineHeight * float(ls.size());
        return l;
    }

    G::TextLayout measure(const std::string &s, const G::FontDesc &f) override {
        @autoreleasepool {
            CTFontRef ft = font(f, 1);
            auto ls = lines(s, ft);
            G::TextLayout l = layoutFor(ls, ft, 1);
            for (CTLineRef line : ls) CFRelease(line);
            CFRelease(ft);
            return l;
        }
    }

    std::shared_ptr<G::Image> render(const std::string &s, const G::FontDesc &f, float scale, G::TextLayout *out) override {
        @autoreleasepool {
            if (scale <= 0) scale = 1;
            CTFontRef ft = font(f, scale);
            auto ls = lines(s, ft);
            // Layout in points (measured at device size for crisp metrics).
            G::TextLayout l = layoutFor(ls, ft, scale);
            if (out) *out = l;
            auto img = std::make_shared<G::Image>();
            img->width = std::max(1, int(std::ceil(l.width * scale)) + 1);
            img->height = std::max(1, int(std::ceil(l.height * scale)));
            img->rgba.assign(size_t(img->width) * size_t(img->height) * 4, 0);
            CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
            CGContextRef ctx = CGBitmapContextCreate(img->rgba.data(), size_t(img->width), size_t(img->height), 8, size_t(img->width) * 4, cs,
                                                     kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
            CGColorSpaceRelease(cs);
            if (ctx) {
                CGContextSetRGBFillColor(ctx, 1, 1, 1, 1);
                CGContextSetShouldSmoothFonts(ctx, false);
                const CGFloat lh = CGFloat(l.lineHeight * scale);
                for (size_t i = 0; i < ls.size(); ++i) {
                    // CG is y-up: baseline of line i sits ascent below the top of its line box.
                    const CGFloat baseline = CGFloat(img->height) - (CGFloat(i) * lh + CTFontGetAscent(ft));
                    CGContextSetTextPosition(ctx, 0, baseline);
                    CTLineDraw(ls[i], ctx);
                }
                CGContextRelease(ctx);
            }
            for (CTLineRef line : ls) CFRelease(line);
            CFRelease(ft);
            return img;
        }
    }
};

// An image's pixels, with its colours multiplied by how much each covers.
G::ImagePtr imageOf(CGImageRef cg) {
    auto img = std::make_shared<G::Image>();
    img->width = int(CGImageGetWidth(cg));
    img->height = int(CGImageGetHeight(cg));
    img->rgba.assign(size_t(img->width) * size_t(img->height) * 4, 0);
    const CGImageAlphaInfo ai = CGImageGetAlphaInfo(cg);
    img->opaque = ai == kCGImageAlphaNone || ai == kCGImageAlphaNoneSkipLast || ai == kCGImageAlphaNoneSkipFirst;
    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(img->rgba.data(), size_t(img->width), size_t(img->height), 8, size_t(img->width) * 4, cs,
                                             uint32_t(kCGImageAlphaPremultipliedLast) | uint32_t(kCGBitmapByteOrder32Big));
    CGColorSpaceRelease(cs);
    if (!ctx) return nullptr;
    CGContextSetBlendMode(ctx, kCGBlendModeCopy);
    CGContextDrawImage(ctx, CGRectMake(0, 0, img->width, img->height), cg);
    CGContextRelease(ctx);
    return img;
}
// An image of `picture`'s own pixels, to be released by the caller.
CGImageRef newImage(const G::Image &picture) {
    NSData *pixels = [NSData dataWithBytes:picture.rgba.data() length:picture.rgba.size()];
    CGDataProviderRef provider = CGDataProviderCreateWithCFData((__bridge CFDataRef)pixels);
    CGColorSpaceRef colors = CGColorSpaceCreateDeviceRGB();
    CGImageRef image = CGImageCreate(size_t(picture.width), size_t(picture.height), 8, 32, size_t(picture.width) * 4, colors,
                                     uint32_t(kCGImageAlphaPremultipliedLast) | uint32_t(kCGBitmapByteOrder32Big), provider, nullptr, true,
                                     kCGRenderingIntentDefault);
    CGColorSpaceRelease(colors);
    CGDataProviderRelease(provider);
    return image;
}

// ImageIO for JPEG, GIF, TIFF, BMP, ... (PNG goes through the engine's own decoder first).
G::ImagePtr decodeWithImageIO(const uint8_t *data, size_t n) {
    @autoreleasepool {
        NSData *d = [NSData dataWithBytesNoCopy:(void *)data length:n freeWhenDone:NO];
        CGImageSourceRef src = CGImageSourceCreateWithData((__bridge CFDataRef)d, nullptr);
        if (!src) return nullptr;
        CGImageRef cg = CGImageSourceCreateImageAtIndex(src, 0, nullptr);
        CFRelease(src);
        if (!cg) return nullptr;
        auto img = imageOf(cg);
        CGImageRelease(cg);
        return img;
    }
}
// A JPEG, for a game that has one there. It knows no clear places, so those get black, as in the game's own.
std::vector<uint8_t> encodeJpeg(const G::Image &picture) {
    @autoreleasepool {
        CGImageRef image = newImage(picture);
        if (!image) return {};
        NSMutableData *out = [NSMutableData data];
        CGImageDestinationRef to = CGImageDestinationCreateWithData((__bridge CFMutableDataRef)out, CFSTR("public.jpeg"), 1, nullptr);
        bool ok = false;
        if (to) {
            NSDictionary *how = @{(__bridge NSString *)kCGImageDestinationLossyCompressionQuality: @0.92,
                                  (__bridge NSString *)kCGImageDestinationBackgroundColor: (__bridge id)CGColorGetConstantColor(kCGColorBlack)};
            CGImageDestinationAddImage(to, image, (__bridge CFDictionaryRef)how);
            ok = CGImageDestinationFinalize(to);
            CFRelease(to);
        }
        CGImageRelease(image);
        const auto *bytes = static_cast<const uint8_t *>(out.bytes);
        return ok ? std::vector<uint8_t>(bytes, bytes + out.length) : std::vector<uint8_t>{};
    }
}

// Run `fn` on a fresh thread with a big stack (guest calls nest deeply).
void spawnBigStack(void (^fn)(void)) {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 16u << 20);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    void *ctx = (__bridge_retained void *)[fn copy];
    pthread_t t;
    int rc = pthread_create(&t, &attr, [](void *p) -> void * {
        pthread_setname_np("HydrogenVM main");
        void (^block)(void) = (__bridge_transfer void (^)(void))p;
        @autoreleasepool { block(); }
        return nullptr;
    }, ctx);
    pthread_attr_destroy(&attr);
    if (rc != 0) {
        void (^block)(void) = (__bridge_transfer void (^)(void))ctx;
        block();
    }
}

} // namespace

// -------------------------------------------------------------- session ---

namespace {
// Shared between the session object and its run thread (which may outlive it).
struct SessionCore {
    std::mutex mu;
    std::shared_ptr<RT::Process> proc;
    double speed = 1;                     // slow motion and fast forward; guarded by mu
    std::atomic<bool> ready{false};       // load() finished: input handlers are installed
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> framePending{false};
    std::shared_ptr<const RT::Pixels> plainFrame;   // the last frame before a look coloured it; guarded by mu
    std::atomic<float> outputVolume{1};
    // Log batching: lines are flushed to the main queue a few times a second.
    std::mutex logMu;
    std::vector<std::pair<std::string, RT::LogLevel>> logs;
    bool logFlushScheduled = false;
    AVAudioEngine *audioEngine = nil;   // pulls from the guest's mixer
    std::mutex audioMu;
    bool micOn = false;                  // input tap installed (the guest has recorded this run)
    std::atomic<bool> micWanted{false};  // the guest is recording right now: the tap's sound reaches it
    id audioConfigObserver = nil;        // restarts the engine after the system reconfigures or interrupts it
    id audioInterruptObserver = nil;
    id audioOthersObserver = nil;        // another app starts or stops playing
    std::weak_ptr<Hydrogen::Runtime::Audio::Mixer> mixer;   // of the running game; guarded by audioMu
    float musicLevel = 1, effectLevel = 1;                  // the player's; guarded by audioMu
    std::atomic<bool> otherMusic{false};
    // Per-run log file in Documents/Logs (visible in the Files app). Written and
    // flushed line by line on the engine thread, so it survives a hard crash.
    FILE *logFile = nullptr;
    ~SessionCore() { if (logFile) fclose(logFile); }
    void logToFile(const char *tag, const std::string &msg) {
        if (!logFile) return;
        fputs(tag, logFile);
        fputs(msg.c_str(), logFile);
        if (msg.empty() || msg.back() != '\n') fputc('\n', logFile);
        fflush(logFile);
    }
};

// Opens Documents/Logs/<date>-<app>.log and keeps the 30 newest logs. Games the player plays
// log to Documents/Logs/Play, so a Test All Games run (one log per game) never pushes them out.
FILE *openRunLog(const std::string &bundlePath, bool play) {
    NSString *docs = NSSearchPathForDirectoriesInDomains(NSDocumentDirectory, NSUserDomainMask, YES).firstObject;
    if (!docs) return nullptr;
    NSString *dir = [docs stringByAppendingPathComponent:play ? @"Logs/Play" : @"Logs"];
    NSFileManager *fm = NSFileManager.defaultManager;
    [fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:nil];
    NSArray<NSString *> *old = [[fm contentsOfDirectoryAtPath:dir error:nil] sortedArrayUsingSelector:@selector(compare:)];
    NSMutableArray<NSString *> *logs = [NSMutableArray array];
    for (NSString *f in old) if ([f hasSuffix:@".log"]) [logs addObject:f];
    while (logs.count >= 30) {
        // Names start with the date stamp, so the first one is the oldest.
        [fm removeItemAtPath:[dir stringByAppendingPathComponent:logs.firstObject] error:nil];
        [logs removeObjectAtIndex:0];
    }
    NSDateFormatter *df = [[NSDateFormatter alloc] init];
    df.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
    df.dateFormat = @"yyyyMMdd-HHmmss";
    NSString *app = [[str(bundlePath) lastPathComponent] stringByDeletingPathExtension];
    NSString *name = [NSString stringWithFormat:@"%@-%@.log", [df stringFromDate:NSDate.date], app];
    FILE *f = fopen([dir stringByAppendingPathComponent:name].fileSystemRepresentation, "w");
    if (f) {
        NSDictionary *info = NSBundle.mainBundle.infoDictionary;
        UIDevice *dev = UIDevice.currentDevice;
        fprintf(f, "HydrogenVM %s (%s) on %s %s\nguest: %s\n\n",
                [info[@"CFBundleShortVersionString"] UTF8String] ?: "?", [info[@"CFBundleVersion"] UTF8String] ?: "?",
                dev.systemName.UTF8String, dev.systemVersion.UTF8String, bundlePath.c_str());
        fflush(f);
    }
    return f;
}
}

namespace {
// Game audio: one AVAudioEngine whose source node renders the guest's mixer on
// the audio thread. The playback category keeps it audible with the ring/silent
// switch on (as a media app), mixing with other audio.
// The microphone tap: the input node's first channel goes to the guest while it is recording.
// Installed with the bus's own format (nil), which is the only one valid after a route change.
// Caller holds audioMu.
bool installMicTap(const std::shared_ptr<SessionCore> &core, AVAudioEngine *engine) {
    std::weak_ptr<SessionCore> weak = core;
    AVAudioInputNode *input = engine.inputNode;
    AVAudioFormat *fmt = [input outputFormatForBus:0];
    if (fmt.sampleRate <= 0 || fmt.channelCount == 0) {   // no usable input: a tap would raise
        NSLog(@"HydrogenVM: no microphone input is available; the app records silence");
        return false;
    }
    @try {
        [input installTapOnBus:0 bufferSize:1024 format:nil block:^(AVAudioPCMBuffer *buffer, AVAudioTime *) {
            auto c = weak.lock();
            if (!c || !c->micWanted.load() || !buffer.floatChannelData || buffer.format.sampleRate <= 0) return;
            std::shared_ptr<RT::Process> p;
            { std::lock_guard<std::mutex> plk(c->mu); p = c->proc; }
            if (p) p->pushMicrophone(buffer.floatChannelData[0], buffer.frameLength, buffer.format.sampleRate);
        }];
    } @catch (NSException *e) {
        NSLog(@"HydrogenVM: microphone tap failed: %@", e.reason);
        return false;
    }
    return true;
}
// AVAudioSession setActive: blocks while the audio server reconfigures, and iOS faults when it
// runs on the main thread (the phone log showed it). Everything that activates the session
// after launch (resume, microphone) runs on this serial queue instead; start and stop already
// run on the session's own thread. audioMu still guards the engine.
dispatch_queue_t numberQueue() {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        q = dispatch_queue_create("hvm.numbers", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
    });
    return q;
}

dispatch_queue_t audioSessionQueue() {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        q = dispatch_queue_create("hvm.audio-session",
                                  dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
    });
    return q;
}
NSOperationQueue *audioSessionOperationQueue() {
    static NSOperationQueue *q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        q = [[NSOperationQueue alloc] init];
        q.underlyingQueue = audioSessionQueue();
        q.maxConcurrentOperationCount = 1;
    });
    return q;
}
// The player's levels. A game's own music is silent while the player listens to something else. Caller holds audioMu.
void applyLevels(const std::shared_ptr<SessionCore> &core) {
    if (auto mixer = core->mixer.lock()) {
        mixer->setOtherMusic(core->otherMusic);
        mixer->setPlayerLevels(core->otherMusic ? 0 : core->musicLevel, core->effectLevel);
    }
}
// Starts the engine again if the system stopped it. Audio-session queue.
void resumeAudio(const std::shared_ptr<SessionCore> &core) {
    std::lock_guard<std::mutex> lk(core->audioMu);
    // While HydrogenVM was away the player may have started or stopped their own music; nobody tells an app about that later.
    core->otherMusic = AVAudioSession.sharedInstance.secondaryAudioShouldBeSilencedHint;
    applyLevels(core);
    AVAudioEngine *engine = core->audioEngine;
    if (!engine || engine.isRunning) return;
    [AVAudioSession.sharedInstance setActive:YES error:nil];
    if (core->micOn) {   // the input format may have changed with the hardware
        [engine.inputNode removeTapOnBus:0];
        core->micOn = installMicTap(core, engine);
    }
    engine.mainMixerNode.outputVolume = core->outputVolume.load();
    NSError *err = nil;
    if (![engine startAndReturnError:&err]) NSLog(@"HydrogenVM: audio engine failed to resume: %@", err);
}
void startAudio(const std::shared_ptr<SessionCore> &core, std::shared_ptr<Hydrogen::Runtime::Audio::Mixer> mixer) {
    std::lock_guard<std::mutex> lk(core->audioMu);
    if (core->audioEngine) return;
    AVAudioSession *session = AVAudioSession.sharedInstance;
    [session setCategory:AVAudioSessionCategoryPlayback withOptions:AVAudioSessionCategoryOptionMixWithOthers error:nil];
    [session setActive:YES error:nil];
    core->mixer = mixer;
    core->otherMusic = session.secondaryAudioShouldBeSilencedHint;
    applyLevels(core);
    std::weak_ptr<Hydrogen::Runtime::Audio::Mixer> weak = mixer;
    AVAudioFormat *fmt = [[AVAudioFormat alloc] initStandardFormatWithSampleRate:Hydrogen::Runtime::Audio::Mixer::kRate channels:2];
    AVAudioSourceNode *src = [[AVAudioSourceNode alloc] initWithFormat:fmt renderBlock:^OSStatus(BOOL *isSilence, const AudioTimeStamp *, AVAudioFrameCount frames, AudioBufferList *abl) {
        float *l = static_cast<float *>(abl->mBuffers[0].mData);
        float *r = abl->mNumberBuffers > 1 ? static_cast<float *>(abl->mBuffers[1].mData) : nullptr;
        auto m = weak.lock();
        if (!m || !l) {
            for (UInt32 b = 0; b < abl->mNumberBuffers; ++b) std::memset(abl->mBuffers[b].mData, 0, abl->mBuffers[b].mDataByteSize);
            *isSilence = YES;
            return noErr;
        }
        if (r) m->render(l, r, frames);
        else {
            std::vector<float> right(frames);
            m->render(l, right.data(), frames);
            for (AVAudioFrameCount i = 0; i < frames; ++i) l[i] = 0.5f * (l[i] + right[i]);
        }
        return noErr;
    }];
    AVAudioEngine *engine = [[AVAudioEngine alloc] init];
    [engine attachNode:src];
    [engine connect:src to:engine.mainMixerNode format:fmt];
    engine.mainMixerNode.outputVolume = core->outputVolume.load();
    NSError *err = nil;
    if (![engine startAndReturnError:&err]) NSLog(@"HydrogenVM: audio engine failed to start: %@", err);
    core->audioEngine = engine;
    // The system stops an AVAudioEngine whenever the audio hardware is reconfigured (the
    // session switching to play-and-record for a game's microphone, headphones plugged in, a
    // Bluetooth route) or interrupted (a call, Siri, an alarm), and never starts it again.
    // Nothing restarted it, so a game's sound went silent for the rest of the run.
    std::weak_ptr<SessionCore> weakCore = core;
    core->audioConfigObserver = [NSNotificationCenter.defaultCenter addObserverForName:AVAudioEngineConfigurationChangeNotification
                                                                               object:engine queue:audioSessionOperationQueue()
                                                                           usingBlock:^(NSNotification *) {
        if (auto c = weakCore.lock()) resumeAudio(c);
    }];
    core->audioInterruptObserver = [NSNotificationCenter.defaultCenter addObserverForName:AVAudioSessionInterruptionNotification
                                                                                  object:nil queue:audioSessionOperationQueue()
                                                                              usingBlock:^(NSNotification *note) {
        if ([note.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue] != AVAudioSessionInterruptionTypeEnded) return;
        if (auto c = weakCore.lock()) resumeAudio(c);
    }];
    core->audioOthersObserver = [NSNotificationCenter.defaultCenter addObserverForName:AVAudioSessionSilenceSecondaryAudioHintNotification
                                                                               object:nil queue:audioSessionOperationQueue()
                                                                           usingBlock:^(NSNotification *note) {
        auto c = weakCore.lock();
        if (!c) return;
        std::lock_guard<std::mutex> guard(c->audioMu);
        c->otherMusic = [note.userInfo[AVAudioSessionSilenceSecondaryAudioHintTypeKey] unsignedIntegerValue] == AVAudioSessionSilenceSecondaryAudioHintTypeBegin;
        applyLevels(c);
    }];
}
void stopAudio(const std::shared_ptr<SessionCore> &core) {
    std::lock_guard<std::mutex> lk(core->audioMu);
    if (core->audioOthersObserver) [NSNotificationCenter.defaultCenter removeObserver:core->audioOthersObserver];
    core->audioOthersObserver = nil;
    if (core->audioConfigObserver) [NSNotificationCenter.defaultCenter removeObserver:core->audioConfigObserver];
    if (core->audioInterruptObserver) [NSNotificationCenter.defaultCenter removeObserver:core->audioInterruptObserver];
    core->audioConfigObserver = nil;
    core->audioInterruptObserver = nil;
    const bool hadMic = core->micOn;
    if (core->micOn) [core->audioEngine.inputNode removeTapOnBus:0];
    core->micOn = false;
    core->micWanted = false;
    [core->audioEngine stop];
    core->audioEngine = nil;
    if (hadMic) [AVAudioSession.sharedInstance setCategory:AVAudioSessionCategoryPlayback withOptions:AVAudioSessionCategoryOptionMixWithOthers error:nil];
}

// Microphone: the first time the guest records, the session switches to play-and-record
// (still out of the speaker) and the engine's input node is tapped, so apps that never
// record never ask for the microphone. The tap then stays for the rest of the run and only
// its delivery follows the guest: a Talking game turns recording off and on around every
// sound it plays, and restarting the engine each time cut those sounds and its listening.
void beginCapture(const std::shared_ptr<SessionCore> &core) {
    std::lock_guard<std::mutex> lk(core->audioMu);
    AVAudioEngine *engine = core->audioEngine;
    if (!engine || core->micOn) return;
    AVAudioSession *session = AVAudioSession.sharedInstance;
    [engine stop];
    // AllowBluetoothA2DP keeps Bluetooth headphones as the output while the phone's own
    // microphone records; without it iOS moves a play-and-record session to the speaker.
    // DefaultToSpeaker only replaces the earpiece, so wired headphones stay in use too.
    [session setCategory:AVAudioSessionCategoryPlayAndRecord
             withOptions:AVAudioSessionCategoryOptionDefaultToSpeaker | AVAudioSessionCategoryOptionMixWithOthers |
                         AVAudioSessionCategoryOptionAllowBluetoothA2DP | AVAudioSessionCategoryOptionAllowAirPlay
                   error:nil];
    [session setActive:YES error:nil];
    core->micOn = installMicTap(core, engine);
    NSError *err = nil;
    if (![engine startAndReturnError:&err]) NSLog(@"HydrogenVM: audio engine failed to restart for recording: %@", err);
}
void setMicrophone(const std::shared_ptr<SessionCore> &core, bool on) {
    core->micWanted = on;
    if (!on) return;
    [AVAudioApplication requestRecordPermissionWithCompletionHandler:^(BOOL granted) {
        dispatch_async(audioSessionQueue(), ^{
            if (granted) beginCapture(core);
            else NSLog(@"HydrogenVM: microphone permission denied; the app records silence");
        });
    }];
}
}

// ---------------------------------------------------------- a game's art ---

@implementation HVMFigure
- (instancetype)initWithFigure:(const M::Figure &)f {
    if ((self = [super init])) {
        _name = str(f.name);
        _place = HVMArtPlace{f.place.x, f.place.y, f.place.w, f.place.h, f.place.turn};
    }
    return self;
}
@end

@implementation HVMFind
- (instancetype)initWithFound:(const M::Found &)f file:(NSString *)file {
    if ((self = [super init])) {
        _kind = f.kind == M::Found::Kind::Sound ? HVMFindKindSound : f.kind == M::Found::Kind::List ? HVMFindKindList : HVMFindKindPicture;
        _file = file;
        _piece = str(f.piece);
        _name = str(f.name);
        _type = str(f.type);
        _bytes = NSInteger(std::min<uint64_t>(f.bytes, INT64_MAX));
        _width = f.width;
        _height = f.height;
        _seconds = f.seconds;
        _isFixed = f.isFixed;
        NSMutableArray<HVMFigure *> *figures = [NSMutableArray arrayWithCapacity:f.figures.size()];
        for (const auto &one : f.figures) [figures addObject:[[HVMFigure alloc] initWithFigure:one]];
        _figures = figures;
    }
    return self;
}
@end

@implementation HVMPatch
- (instancetype)initWithPatch:(const M::Patch &)p {
    if ((self = [super init])) {
        _at = p.at;
        _bytes = [NSData dataWithBytes:p.bytes.data() length:p.bytes.size()];
    }
    return self;
}
@end

static NSArray<HVMPatch *> *patchesOf(const std::vector<M::Patch> &patches) {
    if (patches.empty()) return nil;
    NSMutableArray<HVMPatch *> *all = [NSMutableArray arrayWithCapacity:patches.size()];
    for (const auto &one : patches) [all addObject:[[HVMPatch alloc] initWithPatch:one]];
    return all;
}

@implementation HVMFinder
+ (NSArray<HVMFind *> *)findsInFolder:(NSString *)folder files:(NSArray<NSString *> *)files unread:(NSInteger *)unread {
    NSMutableArray<HVMFind *> *finds = [NSMutableArray array];
    *unread = 0;
    try {
        // Names go out as they came in: the engine's own text can differ from Swift's in how an accent is written.
        std::vector<std::string> paths;
        std::unordered_map<std::string, NSString *> names;
        for (NSString *file in files) {
            const char *path = file.fileSystemRepresentation;
            if (!path) continue;
            paths.emplace_back(path);
            names[path] = file;
        }
        const M::Look look = M::look(folder.fileSystemRepresentation, paths);
        *unread = look.unread;
        for (const auto &one : look.found) {
            const auto name = names.find(one.file);
            [finds addObject:[[HVMFind alloc] initWithFound:one file:name == names.end() ? str(one.file) : name->second]];
        }
    } catch (const std::exception &e) { NSLog(@"HydrogenVM: the museum's search stopped: %s", e.what()); }
    return finds;
}
+ (NSData *)fileOfPiece:(NSString *)piece inFileAtPath:(NSString *)path most:(NSInteger)most {
    try {
        const auto bytes = M::file(path.fileSystemRepresentation, piece.UTF8String, most > 0 ? static_cast<size_t>(most) : 0);
        return bytes.empty() ? nil : [NSData dataWithBytes:bytes.data() length:bytes.size()];
    } catch (const std::exception &) { return nil; }
}
+ (NSArray<HVMPatch *> *)patchesForSound:(NSData *)sound ofPiece:(NSString *)piece inFileAtPath:(NSString *)path {
    try {
        const std::span<const uint8_t> bytes(static_cast<const uint8_t *>(sound.bytes), static_cast<size_t>(sound.length));
        return patchesOf(M::put(path.fileSystemRepresentation, piece.UTF8String, bytes));
    } catch (const std::exception &) { return nil; }
}
+ (NSArray<HVMPatch *> *)patchesToRestorePiece:(NSString *)piece fromFileAtPath:(NSString *)path {
    try { return patchesOf(M::asItIs(path.fileSystemRepresentation, piece.UTF8String)); } catch (const std::exception &) { return nil; }
}
+ (void)forget { M::forget(); }
@end

@implementation HVMArt {
    NSData *_original;
    std::shared_ptr<G::Image> _image;
    // Of a piece, which has no `_original`: the file may be far larger than what is changed in it.
    std::string _path, _piece;
}
- (instancetype)initWithPath:(NSString *)path { return [self initWithPath:path piece:nil]; }
- (instancetype)initWithPath:(NSString *)path piece:(NSString *)piece {
    if ((self = [super init])) {
        if (piece.length) {
            _path = path.fileSystemRepresentation;
            _piece = piece.UTF8String;
            try { if (const auto image = M::picture(_path, _piece)) _image = std::make_shared<G::Image>(*image); } catch (const std::exception &) {}
            return _image ? self : nil;
        }
        _original = [NSData dataWithContentsOfFile:path];
        if (!_original.length) return nil;
        // A picture may be shared by whoever asked for it before; this one is changed.
        if (const auto image = G::decodeArt(static_cast<const uint8_t *>(_original.bytes), _original.length)) _image = std::make_shared<G::Image>(*image);
        if (!_image) return nil;
    }
    return self;
}
- (NSInteger)width { return _image->width; }
- (NSInteger)height { return _image->height; }
static G::ArtPlace artPlace(HVMArtPlace p, const G::Image &on) {
    if (!p.width) return {0, 0, on.width, on.height, 0};
    // A list can say anything. What is larger than a picture can be is not on it either.
    const auto side = [](NSInteger v) { return int(std::clamp<NSInteger>(v, -1, G::kLongestArt + 1)); };
    return {side(p.x), side(p.y), side(p.width), side(p.height), int(p.turn)};
}
- (CGImageRef)pictureAt:(HVMArtPlace)place longest:(NSInteger)longest {
    auto picture = place.width ? G::cutOut(*_image, artPlace(place, *_image)) : G::ImagePtr(_image);
    if (picture && longest > 0) picture = G::shrunk(picture, int(std::min<NSInteger>(longest, G::kLongestArt)));
    return picture ? newImage(*picture) : nullptr;
}
- (BOOL)put:(CGImageRef)picture at:(HVMArtPlace)place fill:(BOOL)fill {
    if (!picture || CGImageGetWidth(picture) > size_t(G::kLongestArt) || CGImageGetHeight(picture) > size_t(G::kLongestArt)) return NO;
    const auto image = imageOf(picture);
    return image && G::putInto(*_image, artPlace(place, *_image), *image, fill);
}
- (BOOL)putBackFrom:(HVMArt *)original at:(HVMArtPlace)place {
    if (original.width != self.width || original.height != self.height) return NO;
    const auto old = G::cutOut(*original->_image, artPlace(place, *original->_image));
    return old && G::putInto(*_image, artPlace(place, *_image), *old, true);
}
- (BOOL)putFrom:(HVMArt *)other there:(HVMArtPlace)there at:(HVMArtPlace)place fill:(BOOL)fill {
    const auto one = there.width ? G::cutOut(*other->_image, artPlace(there, *other->_image)) : G::ImagePtr(other->_image);
    return one && G::putInto(*_image, artPlace(place, *_image), *one, fill);
}
- (BOOL)remix:(NSString *)name {
    G::Remix how;
    if (!G::remixNamed(name.UTF8String ?: "", how)) return NO;
    G::remix(*_image, how);
    return YES;
}
- (NSArray<HVMPatch *> *)patches {
    if (_piece.empty()) return nil;
    try { return patchesOf(M::put(_path, _piece, *_image)); } catch (const std::exception &) { return nil; }
}
- (NSData *)file {
    if (!_original) return nil;
    const auto bytes = G::encodeLike(static_cast<const uint8_t *>(_original.bytes), _original.length, *_image);
    return bytes.empty() ? nil : [NSData dataWithBytes:bytes.data() length:bytes.size()];
}
@end

@interface HVMSession ()
@property (nonatomic, readwrite, copy, nullable) NSString *crashBundle;
@property (nonatomic, readwrite, copy, nullable) NSString *nextApp;
@property (nonatomic, readwrite, copy, nullable) NSString *nextIntent;
@property (nonatomic, readwrite) CGSize screenSize;
@property (nonatomic, readwrite) NSInteger interfaceOrientation;
@property (nonatomic, readwrite, getter=isRunning) BOOL running;
@property (nonatomic, readwrite, nullable) CALayer *glLayer;
@end

@interface HVMPhotoPickerRequest ()
- (instancetype)initWithActive:(BOOL)active requestId:(uint64_t)requestId;
@end

@interface HVMDocumentPickerRequest ()
- (instancetype)initWithRequest:(const RT::UIKit::DocumentPickerRequest &)q;
@end

@interface HVMMovieRequest ()
- (instancetype)initWithActive:(BOOL)active requestId:(uint64_t)requestId path:(NSString *)path;
@end

@interface HVMTextInputRequest ()
- (instancetype)initWithRequest:(const RT::UIKit::TextInputRequest &)q;
@end

@implementation HVMSession {
    NSString *_bundlePath;
    NSString *_homePath;
    std::shared_ptr<SessionCore> _core;
}

- (instancetype)initWithBundlePath:(NSString *)bundlePath homePath:(NSString *)homePath {
    if ((self = [super init])) {
        _bundlePath = [bundlePath copy];
        _homePath = [homePath copy];
        _recordingPath = [[homePath stringByAppendingPathComponent:@"Library/HydrogenVM/last-session.hvmrec"] copy];
        _core = std::make_shared<SessionCore>();
        _screenSize = CGSizeMake(320, 480);
        _interfaceOrientation = 1;
        _useGPU = YES;
        _useBlockCache = YES;
        _resolutionScale = 1;
        _look = @"";
        _firstRules = @[];
        _androidApps = @[];
        _musicLevel = 1;
        _effectLevel = 1;
        _corruptionIntervalSeconds = 5.0f;
        _corruptionStrength = 2;
        _corruptionAffectMemory = YES;
        _corruptionAffectGraphics = YES;
        _corruptionAffectAudio = YES;
    }
    return self;
}

- (void)dealloc {
    // Let a game that's still open save before it goes (the engine stops it after a few seconds at most).
    [self stopGracefully];
}

- (void)start {
    if (_running) return;
    _running = YES;
    auto core = _core;
    __weak HVMSession *weakSelf = self;
    const std::string bundle = _bundlePath.UTF8String, home = _homePath.UTF8String;
    const bool keepGoing = _keepGoing;
    const bool useGPU = _useGPU;
    const bool playSession = _playSession;
    const bool allowInternet = _allowInternet;
    const bool unlockFrameRate = _unlockFrameRate;
    const bool useBlockCache = _useBlockCache;
    const int resolutionScale = int(std::max<NSInteger>(1, std::min<NSInteger>(3, _resolutionScale)));
    const int androidHeight = (_androidScreenHeight >= 480 && _androidScreenHeight <= 1024) ? int(_androidScreenHeight) : 0;
    const std::string androidSystem = _androidSystem.fileSystemRepresentation ?: "", androidIntent = _androidIntent.UTF8String ?: "", androidNotices = _androidNotices.fileSystemRepresentation ?: "";
    std::vector<std::string> androidApps;
    for (NSString *one in _androidApps) androidApps.push_back(one.fileSystemRepresentation);
    const uint32_t displayShortSidePixels = uint32_t(std::max<NSInteger>(0, std::min<NSInteger>(16384, _displayShortSidePixels)));
    const bool glTrace = _glTrace;
    const bool gles1Emulate = _gles1Emulate;
    const uint32_t maxTextureSize = _maxTextureSize;
    const uint64_t memoryBudgetBytes = _memoryBudgetBytes;
    const std::string safeModeFallback = _safeModeFallback.length > 0 ? _safeModeFallback.UTF8String : "";
    const std::string look = _look.UTF8String ?: "";
    const RT::Finish finish{RT::lookNamed(look), bool(_sharpPicture)};
    const int64_t clockShiftSeconds = _clockShiftSeconds;
    const std::string language = _language.UTF8String ?: "", trophyFile = _trophyFile.fileSystemRepresentation ?: "", playerName = _playerName.UTF8String ?: "";
    const bool tabletVersion = _tabletVersion, vibrates = _onVibrate != nil;
    const auto numberRules = rulesOf(_firstRules);
    const std::string pictureFolder = _pictureFolder.fileSystemRepresentation ?: "";
    RT::CorruptionConfig corruptionCfg;
    corruptionCfg.enabled = _corruptionEnabled;
    corruptionCfg.intervalSeconds = std::max(0.2f, _corruptionIntervalSeconds);
    corruptionCfg.maxCorruptions = int(std::max<NSInteger>(0, _corruptionMaxCount));
    corruptionCfg.affectMemory = _corruptionAffectMemory;
    corruptionCfg.affectGraphics = _corruptionAffectGraphics;
    corruptionCfg.affectAudio = _corruptionAffectAudio;
    corruptionCfg.strength = int(_corruptionStrength);
    corruptionCfg.seed = _corruptionSeed;

    auto flushLogs = [core, weakSelf]() {
        std::vector<std::pair<std::string, RT::LogLevel>> batch;
        {
            std::lock_guard<std::mutex> lk(core->logMu);
            batch.swap(core->logs);
            core->logFlushScheduled = false;
        }
        HVMSession *s = weakSelf;
        if (!s || !s.onLog) return;
        for (auto &[line, lvl] : batch) s.onLog(str(line), HVMLogLevel(int(lvl)));
    };

    core->logFile = openRunLog(bundle, playSession);

    NSFileManager *fm = [NSFileManager defaultManager];
    NSString *recDir = [_homePath stringByAppendingPathComponent:@"Library/HydrogenVM"];
    [fm createDirectoryAtPath:recDir withIntermediateDirectories:YES attributes:nil error:nil];
    NSString *lastRec = [recDir stringByAppendingPathComponent:@"last-session.hvmrec"];
    NSString *prevRec = [recDir stringByAppendingPathComponent:@"previous-session.hvmrec"];
    if ([fm fileExistsAtPath:lastRec]) {
        [fm removeItemAtPath:prevRec error:nil];
        [fm moveItemAtPath:lastRec toPath:prevRec error:nil];
    }
    NSString *privateRec = [lastRec stringByAppendingPathExtension:@"private"];
    NSString *prevPrivate = [prevRec stringByAppendingPathExtension:@"private"];
    [fm removeItemAtPath:prevPrivate error:nil];
    if ([fm fileExistsAtPath:privateRec]) [fm moveItemAtPath:privateRec toPath:prevPrivate error:nil];
    const bool detailedRecording = _detailedRecording;
    const std::string recordPath = detailedRecording ? privateRec.UTF8String : lastRec.UTF8String;
    const std::string inputPath = detailedRecording ? lastRec.UTF8String : "";
    const std::string blockCachePath = useBlockCache
        ? [recDir stringByAppendingPathComponent:@"blocks.hvbc"].UTF8String
        : "";

    void (^beforeLaunch)(void) = _beforeLaunch;
    _beforeLaunch = nil;
    void (^afterExit)(void) = _afterExit;
    _afterExit = nil;

    spawnBigStack(^{
        if (beforeLaunch) @autoreleasepool { beforeLaunch(); }
        RT::ProcessConfig cfg;
        cfg.bundlePath = bundle;
        cfg.homePath = home;
        cfg.androidSystem = androidSystem;
        cfg.androidIntent = androidIntent;
        cfg.androidNotices = androidNotices;
        cfg.androidApps = androidApps;
        cfg.containerPath = NSHomeDirectory().UTF8String;   // the other games, backups and mods in it are not this game's
        cfg.recordPath = recordPath;
        cfg.detailedRecording = detailedRecording;
        cfg.inputRecordingPath = inputPath;
        cfg.blockCachePath = blockCachePath;
        cfg.resolutionScale = resolutionScale;
        cfg.displayShortSidePixels = displayShortSidePixels;
        // Debug: keep freed Objective-C objects and name them when messaged (Library menu toggle).
        cfg.enableZombies = [[NSUserDefaults standardUserDefaults] boolForKey:@"hvm.zombies"];
        cfg.stopOnMissingFunction = !keepGoing;
        // Offline protocol lives inside the host process; no Python or remote
        // server is needed. Process::load verifies the exact executable hash.
        // An unreadable Info.plist is Process::load's error to report, not this thread's.
        try {
            auto offlineInfo = Hydrogen::Plist::parseFile(bundle + "/Info.plist");
            cfg.offlineClash = offlineInfo && offlineInfo->getString("CFBundleIdentifier") == "com.supercell.scroll" &&
                offlineInfo->getString("CFBundleShortVersionString") == "2.1306.1";
        } catch (...) {
            cfg.offlineClash = false;
        }
        cfg.glTrace = glTrace;
        cfg.gles1Emulate = gles1Emulate;
        cfg.internetAccess = allowInternet;
        cfg.unlockFrameRate = unlockFrameRate;
        cfg.clockShiftSeconds = clockShiftSeconds;
        cfg.language = language;
        cfg.tabletVersion = tabletVersion;
        cfg.trophyFile = trophyFile;
        cfg.playerName = playerName;
        cfg.numberRules = numberRules;
        cfg.pictureSwaps = pictureFolder;
        cfg.corruption = corruptionCfg;
        if (vibrates)
            cfg.vibrate = [weakSelf](const RT::Vibration &v) {
                HVMVibration *vibration = [[HVMVibration alloc] initWith:v];
                dispatch_async(dispatch_get_main_queue(), ^{ if (HVMSession *s = weakSelf; s && s.onVibrate) s.onVibrate(vibration); });
            };
        cfg.trophyNews = [weakSelf](const RT::TrophyNews &news) {
            NSString *title = str(news.title), *message = str(news.message);
            const BOOL achievement = news.achievement;
            dispatch_async(dispatch_get_main_queue(), ^{ if (HVMSession *s = weakSelf; s && s.onTrophy) s.onTrophy(title, message, achievement); });
        };
        // Secure connections: the game's old TLS in, the system's modern TLS out (TlsBridgeApple.mm).
        if (allowInternet) cfg.tlsBridge = Hydrogen::App::makeAppleTlsBridge();
        // Foundation downloads (NSURLConnection / NSURLSession) on the system's own HTTP stack.
        if (allowInternet) cfg.httpClient = Hydrogen::App::makeAppleHttpClient();
        if (useGPU) {
            // GLES runs on the GPU through OpenGLES.framework; the host layer is
            // handed to the player view, which puts it under the UIKit overlay.
            cfg.hostGL = Hydrogen::App::makeEaglPlatform([weakSelf](CALayer *layer) {
                HVMSession *s = weakSelf;
                if (!s) return;
                s.glLayer = layer;
                if (s.onGLLayer) s.onGLLayer(layer);
            });
            cfg.hostGL = RT::finishingPlatform(cfg.hostGL, finish, int(displayShortSidePixels), [weakCore = std::weak_ptr<SessionCore>(core)] {
                std::shared_ptr<RT::Process> p;
                if (auto c = weakCore.lock()) { std::lock_guard<std::mutex> lk(c->mu); p = c->proc; }
                return p ? int(RT::UIKit::ui(*p).statusBarOrientation) : 1;
            }, true);
        }
        cfg.screenWidth = 320;
        cfg.screenHeight = androidHeight ? androidHeight : 568;   // UIKit drops to 480 unless the app opts into 4"
        cfg.screenScale = 2;
        cfg.rotateAndroidReadback = true;   // the player's screen is portrait
        auto sessionLog = [core, flushLogs](RT::LogLevel lvl, const std::string &msg) {
            std::lock_guard<std::mutex> lk(core->logMu);
            core->logToFile("", msg);
            if (core->logs.size() < 5000) core->logs.emplace_back(msg, lvl);
            if (!core->logFlushScheduled) {
                core->logFlushScheduled = true;
                dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ flushLogs(); });
            }
        };
        cfg.log = sessionLog;
        // Process::log already records runtime lines. Only direct bridge logs
        // need forwarding here, otherwise every runtime line would be doubled.
        auto hostLog = [sessionLog](RT::LogLevel lvl, const std::string &msg) {
            Hydrogen::CPU::Engine::recordLogLineAsyncSafe(msg.data(), msg.size());
            sessionLog(lvl, msg);
        };
        // A problem report has to say when a game saw something else than usual.
        if (clockShiftSeconds || !language.empty() || tabletVersion || !trophyFile.empty() || finish.any())
            hostLog(RT::LogLevel::Info, "[choices]" + (clockShiftSeconds ? " date moved by " + std::to_string(clockShiftSeconds / 86400) + " days" : std::string()) +
                                            (language.empty() ? "" : " language " + language) + (tabletVersion ? " iPad version" : "") + (trophyFile.empty() ? "" : " trophies") +
                                            (finish.sharp ? " sharper 2D" : "") + (finish.look == RT::Look::None ? "" : " look " + look));
        cfg.microphone = [core](bool on) { setMicrophone(core, on); };
        // The game runs inside of one pool that is only emptied when it ends: whatever comes with each picture needs its own.
        cfg.present = [core, weakSelf, finish](const uint8_t *rgba, int w, int h) { @autoreleasepool {
            if (core->framePending.exchange(true)) return;   // the UI hasn't taken the last one: drop
            // Read UIKit only on this guest render thread. Capture metadata with
            // the pixels, rather than reading mutable state from the host queue.
            std::shared_ptr<RT::Process> p;
            { std::lock_guard<std::mutex> lk(core->mu); p = core->proc; }
            const NSInteger orientation = p ? RT::UIKit::ui(*p).statusBarOrientation : 1;
            // The guest's screen in points (touches are sent in these). Not pixels / 2: an
            // iPad-only game runs a 768x1024 canvas at scale 1, and halving it put every
            // touch at half its place (buttons answered away from where they are drawn).
            const float gw = p ? RT::UIKit::ui(*p).screenW : 0, gh = p ? RT::UIKit::ui(*p).shownH() : 0;   // the shown band (Fill the screen)
            const CGSize size = gw > 0 && gh > 0 ? CGSizeMake(gw, gh) : CGSizeMake(float(w) / 2, float(h) / 2);
            NSMutableData *pixels = [NSMutableData dataWithBytes:rgba length:size_t(w) * size_t(h) * 4];
            if (finish.look != RT::Look::None && RT::Finish{finish.look}.colourOnly()) {   // else nothing changes below
                auto plain = std::make_shared<RT::Pixels>(RT::Pixels{w, h, std::vector<uint8_t>(rgba, rgba + size_t(w) * size_t(h) * 4), false});
                std::lock_guard<std::mutex> lk(core->mu);
                core->plainFrame = std::move(plain);
            }
            // What UIKit draws over the game, or all of the frame when the graphics chip doesn't show it.
            RT::finishColours(static_cast<uint8_t *>(pixels.mutableBytes), size_t(w) * size_t(h), finish.look);
            CGDataProviderRef dp = CGDataProviderCreateWithCFData((__bridge CFDataRef)pixels);
            CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
            CGImageRef img = CGImageCreate(size_t(w), size_t(h), 8, 32, size_t(w) * 4, cs,
                                           kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big, dp, nullptr, false, kCGRenderingIntentDefault);
            CGColorSpaceRelease(cs);
            CGDataProviderRelease(dp);
            dispatch_async(dispatch_get_main_queue(), ^{
                core->framePending = false;
                HVMSession *s = weakSelf;
                if (s) {
                    s.screenSize = size;
                    s.interfaceOrientation = orientation;
                    if (s.onFrame && img) s.onFrame(img);
                }
                if (img) CGImageRelease(img);
            });
        } };
        int code = -1;
        std::string crash, bundleJSON;
        std::optional<RT::Android::OpenApp> next;
        std::shared_ptr<RT::Process> proc;
        try {
            proc = std::make_shared<RT::Process>(std::move(cfg));
            {
                std::lock_guard<std::mutex> lk(core->mu);
                core->proc = proc;
                if (core->speed != 1) proc->setSpeed(core->speed);
            }
            RT::UIKit::setTextInputObserver(*proc, [weakSelf](const RT::UIKit::TextInputRequest &q) {
                HVMTextInputRequest *req = [[HVMTextInputRequest alloc] initWithRequest:q];
                dispatch_async(dispatch_get_main_queue(), ^{
                    HVMSession *s = weakSelf;
                    if (s && s.onTextInput) s.onTextInput(req);
                });
            });
            RT::UIKit::setDocumentPickerObserver(*proc, [weakSelf](const RT::UIKit::DocumentPickerRequest &q) {
                HVMDocumentPickerRequest *req = [[HVMDocumentPickerRequest alloc] initWithRequest:q];
                dispatch_async(dispatch_get_main_queue(), ^{
                    HVMSession *s = weakSelf;
                    if (s && s.onDocumentPicker) s.onDocumentPicker(req);
                });
            });
            RT::UIKit::setPhotoPickerObserver(*proc, [weakSelf](const RT::UIKit::PhotoPickerRequest &q) {
                HVMPhotoPickerRequest *req = [[HVMPhotoPickerRequest alloc] initWithActive:q.active requestId:q.requestId];
                dispatch_async(dispatch_get_main_queue(), ^{
                    HVMSession *s = weakSelf;
                    if (s && s.onPhotoPicker) s.onPhotoPicker(req);
                });
            });
            RT::UIKit::setMovieObserver(*proc, [weakSelf](const RT::UIKit::MovieRequest &q) {
                NSString *path = [NSString stringWithUTF8String:q.hostPath.c_str()] ?: @"";
                HVMMovieRequest *req = [[HVMMovieRequest alloc] initWithActive:q.active requestId:q.requestId path:path];
                dispatch_async(dispatch_get_main_queue(), ^{
                    HVMSession *s = weakSelf;
                    if (s && s.onMovie) s.onMovie(req);
                    // Nobody to show it (a batch test run): the movie is over at once.
                    else if (s && req.active) [s movieFinished:req.requestId];
                });
            });
            startAudio(core, proc->mixerPtr());
            if (!core->stopRequested) {
                proc->load();
                core->ready = true;
                {   // The guest screen in points, before any frame: GPU-presented games never send one.
                    // Android initializes UIKit dimensions later, in runActivity. Direct GPU
                    // presentation never replaces a stale 320x480 snapshot with a software frame.
                    const auto& screen = proc->config();
                    const CGSize guestScreen = screen.androidLib.empty()
                        ? CGSizeMake(RT::UIKit::ui(*proc).screenW, RT::UIKit::ui(*proc).shownH())
                        : CGSizeMake(screen.screenWidth, screen.screenHeight);
                    if (guestScreen.width > 0 && guestScreen.height > 0)
                        dispatch_async(dispatch_get_main_queue(), ^{ if (HVMSession *s = weakSelf) s.screenSize = guestScreen; });
                }
                if (core->stopRequested) proc->requestStop();
                hostLog(RT::LogLevel::Info, "[teardown] waiting for the guest run to finish");
                code = proc->run();
                if (!proc->crashed() && !core->stopRequested) next = RT::Android::nextApp(*proc);
                hostLog(RT::LogLevel::Info, "[teardown] guest run returned status " + std::to_string(code));
                if (proc->closedLate() && core->stopRequested) {
                    // The player closed it and it is closed. iOS ends a game that takes too long just the same, and says nothing.
                    hostLog(RT::LogLevel::Info, "[teardown] it was still busy when its time to close was over, so it was ended; its files and settings are written");
                } else if (proc->crashed()) {
                    crash = proc->crashReport().empty() ? "The app crashed." : proc->crashReport();
                    bundleJSON = proc->crashBundle();
                }
            }
            core->ready = false;
            {
                std::lock_guard<std::mutex> lk(core->mu);
                core->proc.reset();
            }
            hostLog(RT::LogLevel::Info, "[teardown] destroying the guest process");
            proc.reset();
            hostLog(RT::LogLevel::Info, "[teardown] guest process destroyed; live arenas " +
                                            std::to_string(Hydrogen::Memory::GuestArena::liveCount()));
        } catch (const std::exception &e) {
            const bool ran = core->ready.exchange(false);
            if (dynamic_cast<const std::bad_alloc *>(&e)) crash = "HydrogenVM ran out of memory (" + RT::memoryNote() + "). Close other apps, or play with \u201CHigher resolution\u201D off.";
            else crash = std::string(ran ? "HydrogenVM error: " : "Could not start the app: ") + e.what();
            {
                std::lock_guard<std::mutex> lk(core->mu);
                core->proc.reset();
            }
            hostLog(RT::LogLevel::Info, "[teardown] destroying the guest process after an error");
            proc.reset();
            hostLog(RT::LogLevel::Info, "[teardown] guest process destroyed after an error; live arenas " +
                                            std::to_string(Hydrogen::Memory::GuestArena::liveCount()));
        }
        hostLog(RT::LogLevel::Info, "[teardown] stopping host audio");
        stopAudio(core);
        hostLog(RT::LogLevel::Info, "[teardown] host audio stopped; queueing the exit callback");
        if (afterExit) @autoreleasepool { afterExit(); }
        const bool userStopped = core->stopRequested;
        {
            std::lock_guard<std::mutex> lk(core->logMu);
            core->logToFile("\n[exit] ", "status " + std::to_string(code) + (userStopped ? " (stopped by user)" : ""));
            if (!crash.empty()) core->logToFile("[crash]\n", crash);
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            hostLog(RT::LogLevel::Info, "[teardown] delivering the exit callback");
            flushLogs();
            HVMSession *s = weakSelf;
            if (!s) return;
            s.running = NO;
            s.nextApp = next ? str(next->bundlePath) : nil;
            s.nextIntent = next ? str(next->intent) : nil;
            s.crashBundle = bundleJSON.empty() ? nil : str(bundleJSON);
            if (s.onExit) s.onExit(code, crash.empty() ? nil : str(crash));
        });
    });
}

- (void)stop {
    _core->stopRequested = true;
    std::shared_ptr<RT::Process> p;
    {
        std::lock_guard<std::mutex> lk(_core->mu);
        p = _core->proc;
    }
    if (p && _core->ready) p->requestStop();
}

- (void)stopGracefully {
    _core->stopRequested = true;   // the user closed it: no crash alert for the stop itself
    std::shared_ptr<RT::Process> p;
    {
        std::lock_guard<std::mutex> lk(_core->mu);
        p = _core->proc;
    }
    if (p && _core->ready) p->requestGracefulStop();
    else if (p) p->requestStop();
}

- (void)stopNow {
    _core->stopRequested = true;
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    if (p) p->requestStop();
}

- (void)enterBackground {
    std::shared_ptr<RT::Process> p;
    {
        std::lock_guard<std::mutex> lk(_core->mu);
        p = _core->proc;
    }
    if (p && _core->ready) p->enterBackground();
}

- (BOOL)isBackgrounded {
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    return p && _core->ready && p->backgrounded();
}

- (double)frameTimeP95Milliseconds {
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    return p ? double(p->perf().frameTimes.percentile(95)) / 1e6 : 0;
}

- (NSDictionary<NSString *, NSNumber *> *)perfDetail {
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    if (!p) return @{};
    auto& pf = p->perf();
    const double wall = std::chrono::duration<double>(std::chrono::steady_clock::now() - pf.origin).count();
    const uint64_t frames = pf.frames.load(), insns = p->guestInstructions();
    return @{
        @"wallSeconds": @(wall), @"guestMIPS": @(wall > 0 ? double(insns) / 1e6 / wall : 0),
        @"frames": @(frames), @"framesPresented": @(pf.framesPresented.load()),
        @"avgFrameMs": @(frames ? double(pf.frameNs.load()) / 1e6 / double(frames) : 0),
        @"p50FrameMs": @(double(pf.frameTimes.percentile(50)) / 1e6),
        @"p95FrameMs": @(double(pf.frameTimes.percentile(95)) / 1e6),
        @"p99FrameMs": @(double(pf.frameTimes.percentile(99)) / 1e6),
        @"maxFrameMs": @(double(pf.maxFrameNs.load()) / 1e6), @"slowFrames": @(pf.slowFrames.load()),
        @"compositeMs": @(double(pf.compositeNs.load()) / 1e6), @"presentWaitMs": @(double(pf.presentWaitNs.load()) / 1e6),
        // GL presents (more than frames means a game presents twice a frame) and the time the
        // driver took to take them; guest instructions per present shows how much game code runs
        // for each frame the game renders (frame hooks run at 60 Hz whatever the game's rate).
        @"presentCalls": @(pf.presentCalls.load()), @"presentCallMs": @(double(pf.presentCallNs.load()) / 1e6),
        @"guestInstructionsPerPresent": @(pf.presentCalls.load() ? double(insns) / double(pf.presentCalls.load()) : 0),
    };
}

- (NSInteger)interfaceOrientation {
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    // UIKit state exists once a frame has been shown; before that keep the captured value.
    if (p && p->perf().framesPresented.load() > 0) {
        const int32_t o = RT::UIKit::ui(*p).statusBarOrientation;
        if (o >= 1 && o <= 4) return o;
    }
    return _interfaceOrientation;
}

+ (NSString *)emulatorCommit {
#ifdef HVM_COMMIT
    return @HVM_COMMIT;
#else
    return @"unknown";
#endif
}

- (NSDictionary<NSString *, NSNumber *> *)diagnostics {
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    if (!p) return @{};
    const auto ms = p->mixer().stats();
    auto& pf = p->perf();
    const uint64_t ttff = pf.timeToFirstFrameNs.load();
    return @{
        @"audioFramesRendered": @(ms.framesRendered), @"audibleFrames": @(ms.audibleFrames),
        @"musicFrames": @(ms.musicFrames), @"effectFrames": @(ms.effectFrames),
        @"musicVoices": @(ms.musicVoices), @"effectVoices": @(ms.effectVoices), @"finishedMixVoices": @(ms.finishedMixVoices), @"audioPeak": @(ms.peak),
        @"offscreenPresents": @(pf.offscreenPresents.load()), @"faultsToApp": @(pf.faultsToApp.load()),
        @"missingCount": @(p->missingCount()), @"framesPresented": @(pf.framesPresented.load()),
        @"timeToFirstFrameMs": @(ttff == ~uint64_t{0} ? -1.0 : double(ttff) / 1e6),
        @"glErrors": @(pf.glErrors.load()), @"glDraws": @(pf.glDraws.load()),
        @"glPresents": @(pf.glPresents.load()), @"glEmptyPresents": @(pf.glEmptyPresents.load()), @"glLastFrameDraws": @(pf.glLastFrameDraws.load()),
    };
}

- (NSArray<NSString *> *)glErrorLog {
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    if (!p) return @[];
    NSMutableArray<NSString *> *out = [NSMutableArray array];
    for (const auto& line : p->glErrorLog()) [out addObject:str(line)];
    return out;
}

- (NSInteger)drawnScale {
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    return p && _core->ready ? RT::HostGL::drawnScale(*p) : 0;
}

- (BOOL)hasCrashed {
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    return p && p->crashed() && !p->closedLate();
}

- (uint64_t)framesPresented {
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    return p ? p->perf().framesPresented.load() : 0;
}

- (float)outputVolume { return _core->outputVolume.load(); }
- (void)setOutputVolume:(float)value {
    if (!std::isfinite(value)) return;
    value = std::clamp(value, 0.0f, 1.0f);
    std::lock_guard<std::mutex> lk(_core->audioMu);
    _core->outputVolume = value;
    _core->audioEngine.mainMixerNode.outputVolume = value;
}

- (void)setMusicLevel:(float)value {
    if (!std::isfinite(value)) return;
    std::lock_guard<std::mutex> lk(_core->audioMu);
    _musicLevel = _core->musicLevel = std::clamp(value, 0.0f, 1.0f);
    applyLevels(_core);
}
- (void)setEffectLevel:(float)value {
    if (!std::isfinite(value)) return;
    std::lock_guard<std::mutex> lk(_core->audioMu);
    _effectLevel = _core->effectLevel = std::clamp(value, 0.0f, 1.0f);
    applyLevels(_core);
}
- (double)speed {
    std::lock_guard<std::mutex> lk(_core->mu);
    return _core->speed;
}
- (void)setSpeed:(double)value {
    if (!(value > 0)) return;
    std::lock_guard<std::mutex> lk(_core->mu);
    _core->speed = value;
    if (_core->proc) _core->proc->setSpeed(value);
}
- (double)currentSpeed {
    std::lock_guard<std::mutex> lk(_core->mu);
    return _core->proc ? RT::GuestClock::speed() : 1;
}
- (BOOL)otherMusicPlays { return _core->otherMusic; }

/// Before the game has started, and once it is gone, there is no finder.
- (void)withNumbers:(void (^)(RT::NumberFinder *finder))work {
    auto core = _core;
    dispatch_async(numberQueue(), ^{
        std::shared_ptr<RT::Process> p;
        { std::lock_guard<std::mutex> lk(core->mu); p = core->proc; }
        work(p && core->ready ? &p->numbers() : nullptr);
    });
}
- (void)number:(RT::NumberFinder::Result (^)(RT::NumberFinder &finder))work then:(void (^)(HVMNumberAnswer *))then {
    [self withNumbers:^(RT::NumberFinder *finder) {
        HVMNumberAnswer *answer = [[HVMNumberAnswer alloc] initWith:finder ? work(*finder) : RT::NumberFinder::Result{}];
        dispatch_async(dispatch_get_main_queue(), ^{ then(answer); });
    }];
}
- (void)findNumber:(double)value step:(double)step then:(void (^)(HVMNumberAnswer *))then {
    [self number:^(RT::NumberFinder &finder) { return finder.find({value, step}); } then:then];
}
- (void)startNumberSearchOver {
    [self withNumbers:^(RT::NumberFinder *finder) { if (finder) finder->startOver(); }];
}
- (void)changeNumberTo:(double)value then:(void (^)(HVMNumberAnswer *))then {
    [self number:^(RT::NumberFinder &finder) { return finder.change(value); } then:then];
}
- (void)listNumbers:(void (^)(NSArray<HVMFoundNumber *> *))then {
    [self withNumbers:^(RT::NumberFinder *finder) {
        NSMutableArray<HVMFoundNumber *> *all = [NSMutableArray array];
        if (finder) {
            for (const auto &number : finder->list()) [all addObject:[[HVMFoundNumber alloc] initWith:number]];
        }
        dispatch_async(dispatch_get_main_queue(), ^{ then(all); });
    }];
}
- (void)setNumber:(NSInteger)identifier to:(double)value then:(void (^)(HVMNumberAnswer *))then {
    [self number:^(RT::NumberFinder &finder) { return finder.set(int(identifier), value); } then:then];
}
- (void)putNumberBack:(NSInteger)identifier then:(void (^)(HVMNumberAnswer *))then {
    [self number:^(RT::NumberFinder &finder) { return finder.putBack(int(identifier)); } then:then];
}
- (void)holdNumber:(NSInteger)identifier on:(BOOL)on then:(void (^)(HVMNumberAnswer *))then {
    [self number:^(RT::NumberFinder &finder) { return finder.hold(int(identifier), on); } then:then];
}
- (void)forgetNumber:(NSInteger)identifier {
    [self withNumbers:^(RT::NumberFinder *finder) { if (finder) finder->forget(int(identifier)); }];
}

- (void)withGame:(void (^)(RT::Process *game))work {
    auto core = _core;
    dispatch_async(numberQueue(), ^{
        std::shared_ptr<RT::Process> p;
        { std::lock_guard<std::mutex> lk(core->mu); p = core->proc; }
        work(core->ready ? p.get() : nullptr);
    });
}
- (void)huntRuleOf:(NSInteger)identifier then:(void (^)(HVMNumberAnswer *))then {
    [self withGame:^(RT::Process *game) {
        RT::NumberFinder::Result result;
        if (game) result.answer = game->rules().hunt(int(identifier));
        HVMNumberAnswer *answer = [[HVMNumberAnswer alloc] initWith:result];
        dispatch_async(dispatch_get_main_queue(), ^{ then(answer); });
    }];
}
- (void)takeRuleClues:(void (^)(NSArray<HVMRuleClue *> *))then {
    [self withGame:^(RT::Process *game) {
        NSMutableArray<HVMRuleClue *> *all = [NSMutableArray array];
        if (game) {
            for (const auto &clue : game->rules().clues()) [all addObject:[[HVMRuleClue alloc] initWith:clue]];
            game->rules().stopHunt();
        }
        dispatch_async(dispatch_get_main_queue(), ^{ then(all); });
    }];
}
- (void)setRules:(NSArray<NSDictionary<NSString *, id> *> *)rules then:(void (^)(NSArray<NSNumber *> *))then {
    [self withGame:^(RT::Process *game) {
        NSMutableArray<NSNumber *> *strangers = [NSMutableArray array];
        if (game) {
            for (const int one : game->rules().set(rulesOf(rules))) [strangers addObject:@(one)];
        }
        dispatch_async(dispatch_get_main_queue(), ^{ then(strangers); });
    }];
}
- (std::shared_ptr<RT::Process>)runningGame {
    std::lock_guard<std::mutex> lk(_core->mu);
    return _core->ready ? _core->proc : nullptr;
}
- (NSArray<NSNumber *> *)strangeRules {
    NSMutableArray<NSNumber *> *all = [NSMutableArray array];
    if (const auto p = [self runningGame]) {
        for (const int one : p->rules().strangers()) [all addObject:@(one)];
    }
    return all;
}
- (void)giveToRule:(NSInteger)rule amount:(double)amount {
    if (const auto p = [self runningGame]) p->rules().give(int(rule), amount);
}
- (NSArray<HVMRuleEvent *> *)takeRuleEvents {
    NSMutableArray<HVMRuleEvent *> *all = [NSMutableArray array];
    if (const auto p = [self runningGame]) {
        for (const auto &event : p->rules().events()) [all addObject:[[HVMRuleEvent alloc] initWith:event]];
    }
    return all;
}
- (NSDictionary<NSNumber *, NSNumber *> *)rulePlaces {
    NSMutableDictionary<NSNumber *, NSNumber *> *all = [NSMutableDictionary dictionary];
    if (const auto p = [self runningGame]) {
        for (const auto &use : p->rules().uses()) all[@(use.rule)] = @(use.places);
    }
    return all;
}

- (void)collectSounds:(BOOL)enabled then:(void (^)(NSArray<NSData *> *))then {
    [self withGame:^(RT::Process *game) {
        NSMutableArray<NSData *> *clips = [NSMutableArray array];
        if (game) {
            try {
                for (const auto &clip : game->mixer().collectSounds(enabled)) {
                    RT::Audio::DecodedAudio decoded;
                    decoded.sampleRate = clip.rate;
                    decoded.stereoPcm = *clip.pcm;
                    auto wave = RT::Audio::waveFile(decoded);
                    if (!wave.empty()) [clips addObject:[NSData dataWithBytes:wave.data() length:wave.size()]];
                }
            } catch (const std::exception &e) { NSLog(@"Museum audio: %s", e.what()); }
        }
        dispatch_async(dispatch_get_main_queue(), ^{ then(clips); });
    }];
}
- (void)watchPictures {
    if (const auto p = [self runningGame]) p->pictures().watch();
}
- (void)lookAtPictures:(void (^)(NSArray<HVMCaughtPicture *> *))then {
    [self withGame:^(RT::Process *game) {
        NSMutableArray<HVMCaughtPicture *> *all = [NSMutableArray array];
        if (game) {
            for (const auto &one : game->pictures().look()) [all addObject:[[HVMCaughtPicture alloc] initWith:one]];
        }
        dispatch_async(dispatch_get_main_queue(), ^{ then(all); });
    }];
}
- (void)savePicture:(NSString *)key then:(void (^)(BOOL))then {
    [self withGame:^(RT::Process *game) {
        const BOOL done = game && game->pictures().save(key.UTF8String ?: "");
        dispatch_async(dispatch_get_main_queue(), ^{ then(done); });
    }];
}
- (void)reloadPictures:(void (^)(NSInteger))then {
    [self withGame:^(RT::Process *game) {
        const auto changed = NSInteger(game ? game->pictures().reload() : 0);
        dispatch_async(dispatch_get_main_queue(), ^{ then(changed); });
    }];
}

- (void)setScreenEffect:(NSString *)name {
    _screenEffect = [name copy];
    if (const auto p = [self runningGame]) p->effects().set(RT::screenEffectNamed(name.UTF8String ?: ""));
}
- (void)setSoundEffect:(NSString *)name {
    _soundEffect = [name copy];
    if (const auto p = [self runningGame]) p->mixer().setEffect(RT::Audio::SoundEffect::named(name.UTF8String ?: ""));
}

- (NSInteger)activeCorruptions {
    if (const auto p = [self runningGame]) return NSInteger(p->corruptor().activeCount());
    return 0;
}
- (void)triggerCorruptionBlast {
    if (const auto p = [self runningGame]) p->corruptor().ask(RT::Corruptor::Ask::Blast);
}
- (void)undoCorruption {
    if (const auto p = [self runningGame]) p->corruptor().ask(RT::Corruptor::Ask::Undo);
}
- (void)clearCorruptions {
    if (const auto p = [self runningGame]) p->corruptor().ask(RT::Corruptor::Ask::Clear);
}
- (NSString *)lastCorruption {
    if (const auto p = [self runningGame]) return @(p->corruptor().lastName().c_str());
    return @"";
}
- (uint32_t)runningCorruptionSeed {
    if (const auto p = [self runningGame]) return p->corruptor().seed();
    return 0;
}

- (void)keepNextFrame {
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    if (p && _core->ready) RT::HostGL::keepNextFrame(*p);
}

- (CGImageRef)newStillPictureWithOverlay:(CGImageRef)overlay orientation:(NSInteger)orientation longSide:(NSInteger)longSide {
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    if (!p || !_core->ready) return nil;
    RT::Pixels drawn, over;
    float unit[6] = {};
    if (_glLayer && !RT::HostGL::takeKeptFrame(*p, drawn, unit)) return nil;
    if (overlay) {   // made in cfg.present: rows of RGBA without padding
        NSData *data = (__bridge_transfer NSData *)CGDataProviderCopyData(CGImageGetDataProvider(overlay));
        const size_t w = CGImageGetWidth(overlay), h = CGImageGetHeight(overlay);
        const auto *bytes = static_cast<const uint8_t *>(data.bytes);
        std::shared_ptr<const RT::Pixels> plain;
        { std::lock_guard<std::mutex> lk(_core->mu); plain = _core->plainFrame; }
        if (plain && plain->width == int(w) && plain->height == int(h)) over = *plain;   // a picture has the game's own colours; whoever shows it adds a look
        else if (data.length == w * h * 4) over = {int(w), int(h), std::vector<uint8_t>(bytes, bytes + data.length), false};
    }
    const CGSize screen = self.screenSize;
    RT::Pixels picture = RT::stillPicture(drawn, unit, over, float(screen.width), float(screen.height), int(orientation), int(longSide));
    if (picture.empty()) return nil;
    return newImage(picture);
}

- (void)enterForeground {
    std::shared_ptr<RT::Process> p;
    {
        std::lock_guard<std::mutex> lk(_core->mu);
        p = _core->proc;
    }
    if (p && _core->ready) p->enterForeground();
    // Sound the system stopped while the app was away starts again.
    std::shared_ptr<SessionCore> core = _core;
    dispatch_async(audioSessionQueue(), ^{ resumeAudio(core); });
}

- (void)submitDocument:(NSString *)sourcePath requestId:(uint64_t)requestId {
    if (!_core->ready) return;
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lock(_core->mu); p = _core->proc; }
    if (p) RT::UIKit::submitDocumentPickerResult(*p, requestId, sourcePath ? sourcePath.UTF8String : "");
}

- (void)submitPhoto:(NSData *)imageData requestId:(uint64_t)requestId {
    if (!_core->ready) return;
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    if (!p) return;
    std::vector<uint8_t> data;
    if (imageData && imageData.length <= 16u * 1024 * 1024) {
        const auto *bytes = static_cast<const uint8_t *>(imageData.bytes);
        data.assign(bytes, bytes + imageData.length);
    }
    RT::UIKit::submitPhotoPickerResult(*p, requestId, std::move(data));
}

- (void)movieFinished:(uint64_t)requestId {
    if (!_core->ready) return;
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    if (!p) return;
    RT::UIKit::movieFinished(*p, requestId);
}

- (void)submitTextInput:(RT::UIKit::TextInputEvent)ev {
    if (!_core->ready) return;
    std::shared_ptr<RT::Process> p;
    { std::lock_guard<std::mutex> lk(_core->mu); p = _core->proc; }
    if (p) RT::UIKit::submitTextInput(*p, std::move(ev));
}
- (void)submitText:(NSString *)text focusId:(uint64_t)focusId sequence:(uint64_t)sequence {
    RT::UIKit::TextInputEvent ev{RT::UIKit::TextInputEvent::SetText, std::string(text.UTF8String ?: ""), focusId, sequence};
    [self submitTextInput:ev];
}
- (void)submitReturnKeyForFocus:(uint64_t)focusId {
    RT::UIKit::TextInputEvent ev{RT::UIKit::TextInputEvent::Return, std::string(), focusId, 0};
    [self submitTextInput:ev];
}
- (void)insertText:(NSString *)text focusId:(uint64_t)focusId {
    RT::UIKit::TextInputEvent ev{RT::UIKit::TextInputEvent::InsertText, std::string(text.UTF8String ?: ""), focusId, 0};
    [self submitTextInput:ev];
}
- (void)deleteBackwardForFocus:(uint64_t)focusId {
    RT::UIKit::TextInputEvent ev{RT::UIKit::TextInputEvent::DeleteBackward, std::string(), focusId, 0};
    [self submitTextInput:ev];
}
- (void)dismissKeyboardForFocus:(uint64_t)focusId {
    RT::UIKit::TextInputEvent ev{RT::UIKit::TextInputEvent::Dismiss, std::string(), focusId, 0};
    [self submitTextInput:ev];
}

- (void)touch:(HVMTouchPhase)phase x:(float)x y:(float)y finger:(NSUInteger)finger {
    if (!_core->ready) return;
    std::shared_ptr<RT::Process> p;
    {
        std::lock_guard<std::mutex> lk(_core->mu);
        p = _core->proc;
    }
    if (p) p->injectTouch(RT::TouchPhase(int(phase)), x, y, uint32_t(finger));
}


- (void)setAccelerationX:(double)x y:(double)y z:(double)z {
    if (!_core->ready) return;
    std::shared_ptr<RT::Process> p;
    {
        std::lock_guard<std::mutex> lk(_core->mu);
        p = _core->proc;
    }
    if (p) p->setAcceleration(float(x), float(y), float(z));
}

- (void)sendAndroidKey:(int32_t)keyCode down:(BOOL)down {
    if (!_core->ready) return;
    std::shared_ptr<RT::Process> p;
    {
        std::lock_guard<std::mutex> lk(_core->mu);
        p = _core->proc;
    }
    if (p) p->injectKey(keyCode, down != NO);
}

- (void)sendJoystickLX:(float)lx ly:(float)ly rx:(float)rx ry:(float)ry hatX:(float)hatX hatY:(float)hatY {
    if (!_core->ready) return;
    std::shared_ptr<RT::Process> p;
    {
        std::lock_guard<std::mutex> lk(_core->mu);
        p = _core->proc;
    }
    if (p) p->injectJoystick(lx, ly, rx, ry, hatX, hatY);
}

@end

// --------------------------------------------------------------- engine ---

@implementation HVMDocumentPickerRequest
- (instancetype)initWithRequest:(const RT::UIKit::DocumentPickerRequest &)q {
    if ((self = [super initWithActive:q.active requestId:q.requestId])) {
        NSMutableArray<NSString *> *types = [NSMutableArray array];
        for (const auto &type : q.types) [types addObject:[NSString stringWithUTF8String:type.c_str()]];
        _types = [types copy];
    }
    return self;
}
@end

@implementation HVMPhotoPickerRequest
- (instancetype)initWithActive:(BOOL)active requestId:(uint64_t)requestId {
    if ((self = [super init])) { _active = active; _requestId = requestId; }
    return self;
}
@end

@implementation HVMMovieRequest
- (instancetype)initWithActive:(BOOL)active requestId:(uint64_t)requestId path:(NSString *)path {
    if ((self = [super init])) { _active = active; _requestId = requestId; _path = [path copy]; }
    return self;
}
@end

@implementation HVMTextInputRequest
- (instancetype)initWithRequest:(const RT::UIKit::TextInputRequest &)q {
    if ((self = [super init])) {
        _active = q.active;
        _focusId = q.focusId; _ackSeq = q.ackSeq;
        _text = str(q.text);
        _placeholder = str(q.placeholder);
        _keyboardType = q.keyboardType; _returnKeyType = q.returnKeyType;
        _autocapitalizationType = q.autocapitalization; _autocorrectionType = q.autocorrection;
        _secure = q.secure; _multiline = q.multiline;
        _keyInput = q.keyInput; _hasText = q.hasText;
    }
    return self;
}
@end

@implementation HVMEngine

+ (BOOL)canReserveGuestArena:(NSString **)error {
    try {
        Hydrogen::Memory::GuestArena probe;
        return YES;
    } catch (const std::exception &e) {
        if (error) *error = str(e.what());
        return NO;
    }
}

+ (NSUInteger)liveGuestArenaCount {
    return Hydrogen::Memory::GuestArena::liveCount();
}

+ (BOOL)waitForGuestArenaRelease:(NSTimeInterval)timeout {
    return Hydrogen::Memory::GuestArena::waitForRelease(timeout, 0);
}

+ (BOOL)waitForGuestArenaRelease:(NSTimeInterval)timeout targetCount:(NSUInteger)targetCount {
    return Hydrogen::Memory::GuestArena::waitForRelease(timeout, targetCount);
}

+ (HVMSelfTestResult *)runSelfTest {
    return [[HVMSelfTestResult alloc] initWithResult:Hydrogen::runSelfTest()];
}

+ (HVMAppInfo *)importIPA:(NSString *)ipaPath intoDirectory:(NSString *)appsRoot error:(NSError **)error {
    try {
        auto info = Hydrogen::Loader::importIpa(ipaPath.UTF8String, appsRoot.UTF8String);
        return [[HVMAppInfo alloc] initWithInfo:info];
    } catch (const std::exception &e) {
        if (error)
            *error = [NSError errorWithDomain:@"HydrogenVM" code:1 userInfo:@{NSLocalizedDescriptionKey: str(e.what())}];
        return nil;
    }
}

+ (HVMAppInfo *)importAPK:(NSString *)apkPath intoDirectory:(NSString *)appsRoot error:(NSError **)error {
    try {
        auto info = Hydrogen::Loader::importApk(apkPath.UTF8String, appsRoot.UTF8String);
        return [[HVMAppInfo alloc] initWithInfo:info];
    } catch (const std::exception &e) {
        if (error)
            *error = [NSError errorWithDomain:@"HydrogenVM" code:1 userInfo:@{NSLocalizedDescriptionKey: str(e.what())}];
        return nil;
    }
}

+ (void)setBattery:(NSInteger)percent charging:(BOOL)charging {
    RT::Android::setHostBattery(int(std::max<NSInteger>(0, std::min<NSInteger>(100, percent))) | (charging ? 0x100 : 0));
}

+ (BOOL)installAndroidSystem:(NSString *)archive into:(NSString *)folder error:(NSError **)error {
    try {
        Hydrogen::Loader::installAndroidSystem(archive.fileSystemRepresentation, folder.fileSystemRepresentation);
        return YES;
    } catch (const std::exception &e) {
        if (error)
            *error = [NSError errorWithDomain:@"HydrogenVM" code:1 userInfo:@{NSLocalizedDescriptionKey: str(e.what())}];
        return NO;
    }
}

+ (NSArray<NSString *> *)languagesOfAppAtPath:(NSString *)appPath {
    NSMutableArray<NSString *> *out = [NSMutableArray array];
    try {
        const std::string bundle = appPath.fileSystemRepresentation;
        const auto info = Hydrogen::Plist::parseFile(bundle + "/Info.plist");
        for (const auto &tag : Hydrogen::Loader::gameLanguages(bundle, info.get())) [out addObject:str(tag)];
    } catch (const std::exception &) {}   // no list to choose from
    return out;
}

+ (HVMAppInfo *)appInfoAtPath:(NSString *)appPath {
    try {
        return [[HVMAppInfo alloc] initWithInfo:Hydrogen::Loader::readBundle(appPath.UTF8String)];
    } catch (...) {
        return nil;
    }
}

+ (CGImageRef)finishedPicture:(CGImageRef)picture look:(NSString *)look sharp:(BOOL)sharp forDisplay:(NSInteger)shortSide {
    const RT::Pixels pixels = pixelsOf(picture);
    if (pixels.empty()) return nullptr;
    const RT::Pixels done = RT::finishPicture(pixels, {RT::lookNamed(look.UTF8String ?: ""), bool(sharp)},
                                              RT::finishFactor(pixels.width, pixels.height, int(std::clamp<NSInteger>(shortSide, 0, 16384))));
    return done.empty() ? nullptr : newImage(done);
}

+ (CGImageRef)decodeImageAtPath:(NSString *)path {
    NSData *d = [NSData dataWithContentsOfFile:path];
    if (!d.length) return nullptr;
    const auto img = G::decodeImage(static_cast<const uint8_t *>(d.bytes), d.length);
    return img && img->width > 0 && img->height > 0 ? newImage(*img) : nullptr;
}

+ (NSData *)waveFromSound:(NSData *)file {
    if (!file.length) return nil;
    const auto wave = RT::Audio::waveFile(RT::Audio::decode(static_cast<const uint8_t *>(file.bytes), file.length));
    return wave.empty() ? nil : [NSData dataWithBytes:wave.data() length:wave.size()];
}

+ (NSData *)soundLikeFileAtPath:(NSString *)original from:(NSData *)made {
    NSData *old = [NSData dataWithContentsOfFile:original];
    if (!old.length || !made.length) return nil;
    const auto file = RT::Audio::soundLike(static_cast<const uint8_t *>(old.bytes), old.length, static_cast<const uint8_t *>(made.bytes), made.length);
    return file.empty() ? nil : [NSData dataWithBytes:file.data() length:file.size()];
}

+ (void)installPlatformServices {
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        G::setTextBackend(std::make_shared<CoreTextBackend>());
        G::setPlatformImageDecoder(&decodeWithImageIO);
        G::setPlatformJpegEncoder(&encodeJpeg);
    });
}

+ (nullable NSString *)chooseFallbackForCrashReport:(NSString *)crashReport
                                     internetAccess:(BOOL)internetAccess
                                    unlockFrameRate:(BOOL)unlockFrameRate
                                       gles1Emulate:(BOOL)gles1Emulate
                                     maxTextureSize:(uint32_t)maxTextureSize {
    RT::ProcessConfig cfg;
    cfg.internetAccess = internetAccess;
    cfg.unlockFrameRate = unlockFrameRate;
    cfg.gles1Emulate = gles1Emulate;
    cfg.maxTextureSize = maxTextureSize;
    const std::string text = crashReport.length > 0 ? crashReport.UTF8String : "";
    auto fb = RT::Compat::chooseFallback(text, cfg);
    if (!fb) return nil;
    for (const auto &info : RT::Compat::fallbacks()) {
        if (info.fallback == *fb) return str(info.id);
    }
    return nil;
}

+ (nullable NSString *)fallbackLabelForId:(NSString *)fallbackId {
    if (fallbackId.length == 0) return nil;
    if (const auto *info = RT::Compat::findFallback(fallbackId.UTF8String)) {
        return str(info->label);
    }
    return nil;
}

@end
