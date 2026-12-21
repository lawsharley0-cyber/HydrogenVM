// HydrogenVM — CoreGraphics HLE: geometry, affine transforms, colour spaces,
// colours, data providers, images, paths, gradients and bitmap contexts
// (drawing into guest-visible pixel memory with the software rasterizer).
//
// CG objects are Objective-C instances of private host classes so CFRetain /
// CFRelease / CFGetTypeID work on them like on iOS.
#include <map>
#include "CoreGraphics.hpp"
#include "runtime/Support.hpp"
#include "runtime/graphics/TrueType.hpp"
#include <cmath>
#include <fstream>
#include <limits>
#include <mutex>

namespace Hydrogen::Runtime::CG {

namespace {

using ObjC::rt;

struct CGState {
    explicit CGState(Process&) {}
    Class context = 0, image = 0, colorSpace = 0, color = 0, provider = 0, path = 0, gradient = 0, font = 0, ctfont = 0, descriptor = 0, text = 0, frame = 0, paragraph = 0;
    Class function = 0, shading = 0, layer = 0;
    id rgbSpace = 0, graySpace = 0;
};
CGState& S(Ctx& x) { return x.proc.service<CGState>(); }

thread_local std::vector<id> t_contextStack;

constexpr float kPi = 3.14159265358979f;

id newObject(Ctx& x, Class cls, std::unique_ptr<ObjC::HostObject> h) {
    const id o = rt(x).createInstance(cls);
    rt(x).setHost(o, std::move(h));
    return o;
}
template <typename T> T* hd(Ctx& x, id o) { return o ? rt(x).hostIf<T>(o) : nullptr; }
void obj_dealloc(Ctx& x, id self, SEL) { rt(x).disposeInstance(x.cpu, self); }
uint32_t cf_retain(Ctx& x, id o) { return o ? rt(x).retain(x.cpu, o) : 0; }
void cf_release(Ctx& x, id o) { if (o) rt(x).release(x.cpu, o); }

// ============================================================== geometry ===

constexpr float kInf = std::numeric_limits<float>::infinity();
CGRect nullRect() { return {{kInf, kInf}, {0, 0}}; }
bool isNull(const CGRect& r) { return std::isinf(r.origin.x) || std::isinf(r.origin.y); }
CGRect standardize(CGRect r) {
    if (r.size.width < 0) { r.origin.x += r.size.width; r.size.width = -r.size.width; }
    if (r.size.height < 0) { r.origin.y += r.size.height; r.size.height = -r.size.height; }
    return r;
}

float r_minX(Ctx&, CGRect r) { r = standardize(r); return r.origin.x; }
float r_minY(Ctx&, CGRect r) { r = standardize(r); return r.origin.y; }
float r_maxX(Ctx&, CGRect r) { r = standardize(r); return r.origin.x + r.size.width; }
float r_maxY(Ctx&, CGRect r) { r = standardize(r); return r.origin.y + r.size.height; }
float r_midX(Ctx&, CGRect r) { r = standardize(r); return r.origin.x + r.size.width / 2; }
float r_midY(Ctx&, CGRect r) { r = standardize(r); return r.origin.y + r.size.height / 2; }
float r_width(Ctx&, CGRect r) { return std::fabs(r.size.width); }
float r_height(Ctx&, CGRect r) { return std::fabs(r.size.height); }
bool r_isEmpty(Ctx&, CGRect r) { return isNull(r) || r.size.width == 0 || r.size.height == 0; }
bool r_isNull(Ctx&, CGRect r) { return isNull(r); }
bool r_isInfinite(Ctx&, CGRect r) { return r.size.width >= 1e30f && r.size.height >= 1e30f; }
bool r_containsPoint(Ctx&, CGRect r, CGPoint p) {
    if (isNull(r)) return false;
    r = standardize(r);
    return p.x >= r.origin.x && p.x < r.origin.x + r.size.width && p.y >= r.origin.y && p.y < r.origin.y + r.size.height;
}
bool r_containsRect(Ctx&, CGRect a, CGRect b) {
    if (isNull(a) || isNull(b)) return false;
    a = standardize(a); b = standardize(b);
    return b.origin.x >= a.origin.x && b.origin.y >= a.origin.y && b.origin.x + b.size.width <= a.origin.x + a.size.width &&
           b.origin.y + b.size.height <= a.origin.y + a.size.height;
}
bool r_intersects(Ctx&, CGRect a, CGRect b) {
    if (isNull(a) || isNull(b)) return false;
    return !toG(a).intersect(toG(b)).empty();
}
bool r_equal(Ctx&, CGRect a, CGRect b) {
    a = standardize(a); b = standardize(b);
    return a.origin.x == b.origin.x && a.origin.y == b.origin.y && a.size.width == b.size.width && a.size.height == b.size.height;
}
bool p_equal(Ctx&, CGPoint a, CGPoint b) { return a.x == b.x && a.y == b.y; }
bool s_equal(Ctx&, CGSize a, CGSize b) { return a.width == b.width && a.height == b.height; }
id r_createDictionary(Ctx& x, CGRect r) {
    using namespace Foundation;
    // Preserve the supplied components, including negative sizes. The Create
    // rule gives the caller ownership of this CFDictionary (+1).
    return makeDict(x, {
        {constString(x.proc, "X"), makeNumberFloat(x, r.origin.x)},
        {constString(x.proc, "Y"), makeNumberFloat(x, r.origin.y)},
        {constString(x.proc, "Width"), makeNumberFloat(x, r.size.width)},
        {constString(x.proc, "Height"), makeNumberFloat(x, r.size.height)},
    }, true);
}
bool r_makeWithDictionary(Ctx& x, id dict, GuestPtr out) {
    using namespace Foundation;
    if (!out || !isDict(x, dict)) return false;
    const id a = dictGet(x, dict, "X"), b = dictGet(x, dict, "Y");
    const id c = dictGet(x, dict, "Width"), d = dictGet(x, dict, "Height");
    if (!isNumber(x, a) || !isNumber(x, b) || !isNumber(x, c) || !isNumber(x, d)) return false;
    const CGRect r{{float(numberDouble(x, a)), float(numberDouble(x, b))},
                   {float(numberDouble(x, c)), float(numberDouble(x, d))}};
    uint32_t fault = 0;
    return x.mem.copyInWritable(out, &r, sizeof(r), fault);
}
// CGPoint / CGSize as dictionaries ({X, Y} and {Width, Height}), the form games store in
// plists and archives (Trucks & Skulls' level files decode their sizes this way).
id p_createDictionary(Ctx& x, CGPoint pt) {
    using namespace Foundation;
    return makeDict(x, {{constString(x.proc, "X"), makeNumberFloat(x, pt.x)}, {constString(x.proc, "Y"), makeNumberFloat(x, pt.y)}}, true);
}
id s_createDictionary(Ctx& x, CGSize sz) {
    using namespace Foundation;
    return makeDict(x, {{constString(x.proc, "Width"), makeNumberFloat(x, sz.width)}, {constString(x.proc, "Height"), makeNumberFloat(x, sz.height)}}, true);
}
bool pairFromDictionary(Ctx& x, id dict, const char* k1, const char* k2, GuestPtr out) {
    using namespace Foundation;
    if (!out || !isDict(x, dict)) return false;
    const id a = dictGet(x, dict, k1), b = dictGet(x, dict, k2);
    if (!isNumber(x, a) || !isNumber(x, b)) return false;
    const float v[2] = {float(numberDouble(x, a)), float(numberDouble(x, b))};
    uint32_t fault = 0;
    return x.mem.copyInWritable(out, v, sizeof(v), fault);
}
bool p_makeWithDictionary(Ctx& x, id dict, GuestPtr out) { return pairFromDictionary(x, dict, "X", "Y", out); }
bool s_makeWithDictionary(Ctx& x, id dict, GuestPtr out) { return pairFromDictionary(x, dict, "Width", "Height", out); }
void r_intersection(Ctx& x, GuestPtr ret, CGRect a, CGRect b) {
    if (isNull(a) || isNull(b)) { writeStruct(x, ret, nullRect()); return; }
    const G::Rect r = toG(a).intersect(toG(b));
    writeStruct(x, ret, r.empty() ? nullRect() : fromG(r));
}
void r_union(Ctx& x, GuestPtr ret, CGRect a, CGRect b) {
    if (isNull(a)) { writeStruct(x, ret, b); return; }
    if (isNull(b)) { writeStruct(x, ret, a); return; }
    writeStruct(x, ret, fromG(toG(standardize(a)).unite(toG(standardize(b)))));
}
void r_inset(Ctx& x, GuestPtr ret, CGRect r, float dx, float dy) {
    if (isNull(r)) { writeStruct(x, ret, r); return; }
    r = standardize(r);
    r.origin.x += dx; r.origin.y += dy; r.size.width -= 2 * dx; r.size.height -= 2 * dy;
    writeStruct(x, ret, r.size.width < 0 || r.size.height < 0 ? nullRect() : r);
}
void r_offset(Ctx& x, GuestPtr ret, CGRect r, float dx, float dy) {
    if (!isNull(r)) { r.origin.x += dx; r.origin.y += dy; }
    writeStruct(x, ret, r);
}
void r_integral(Ctx& x, GuestPtr ret, CGRect r) {
    if (isNull(r)) { writeStruct(x, ret, r); return; }
    r = standardize(r);
    const float x0 = std::floor(r.origin.x), y0 = std::floor(r.origin.y);
    const float x1 = std::ceil(r.origin.x + r.size.width), y1 = std::ceil(r.origin.y + r.size.height);
    writeStruct(x, ret, CGRect{{x0, y0}, {x1 - x0, y1 - y0}});
}
void r_standardize(Ctx& x, GuestPtr ret, CGRect r) { writeStruct(x, ret, standardize(r)); }
void r_divide(Ctx& x, CGRect r, GuestPtr slice, GuestPtr rem, float amount, uint32_t edge) {
    r = standardize(r);
    CGRect s = r, m = r;
    switch (edge) {
        case 0: amount = std::min(amount, r.size.width); s.size.width = amount; m.origin.x += amount; m.size.width -= amount; break;   // MinX
        case 1: amount = std::min(amount, r.size.height); s.size.height = amount; m.origin.y += amount; m.size.height -= amount; break; // MinY
        case 2: amount = std::min(amount, r.size.width); s.origin.x = r.origin.x + r.size.width - amount; s.size.width = amount; m.size.width -= amount; break;
        default: amount = std::min(amount, r.size.height); s.origin.y = r.origin.y + r.size.height - amount; s.size.height = amount; m.size.height -= amount; break;
    }
    if (slice) writeStruct(x, slice, s);
    if (rem) writeStruct(x, rem, m);
}
void p_apply(Ctx& x, GuestPtr ret, CGPoint p, CGAffineTransform t) { writeStruct(x, ret, fromG(toG(t).apply(toG(p)))); }
void s_apply(Ctx& x, GuestPtr ret, CGSize s, CGAffineTransform t) {
    const G::Point v = toG(t).applyVector({s.width, s.height});
    writeStruct(x, ret, CGSize{v.x, v.y});
}
void r_apply(Ctx& x, GuestPtr ret, CGRect r, CGAffineTransform t) {
    if (isNull(r)) { writeStruct(x, ret, r); return; }
    writeStruct(x, ret, fromG(toG(t).applyRect(toG(standardize(r)))));
}

void t_make(Ctx& x, GuestPtr ret, float a, float b, float c, float d, float tx, float ty) { writeStruct(x, ret, CGAffineTransform{a, b, c, d, tx, ty}); }
void t_makeTranslation(Ctx& x, GuestPtr ret, float tx, float ty) { writeStruct(x, ret, fromG(G::Affine::translate(tx, ty))); }
void t_makeScale(Ctx& x, GuestPtr ret, float sx, float sy) { writeStruct(x, ret, fromG(G::Affine::scale(sx, sy))); }
void t_makeRotation(Ctx& x, GuestPtr ret, float a) { writeStruct(x, ret, fromG(G::Affine::rotate(a))); }
void t_translate(Ctx& x, GuestPtr ret, CGAffineTransform t, float tx, float ty) { writeStruct(x, ret, fromG(G::Affine::translate(tx, ty).then(toG(t)))); }
void t_scale(Ctx& x, GuestPtr ret, CGAffineTransform t, float sx, float sy) { writeStruct(x, ret, fromG(G::Affine::scale(sx, sy).then(toG(t)))); }
void t_rotate(Ctx& x, GuestPtr ret, CGAffineTransform t, float a) { writeStruct(x, ret, fromG(G::Affine::rotate(a).then(toG(t)))); }
void t_concat(Ctx& x, GuestPtr ret, CGAffineTransform a, CGAffineTransform b) { writeStruct(x, ret, fromG(toG(a).then(toG(b)))); }
void t_invert(Ctx& x, GuestPtr ret, CGAffineTransform t) { writeStruct(x, ret, fromG(toG(t).inverted())); }
bool t_isIdentity(Ctx&, CGAffineTransform t) { return toG(t).isIdentity(); }
bool t_equal(Ctx&, CGAffineTransform a, CGAffineTransform b) { return std::memcmp(&a, &b, sizeof a) == 0; }

// ========================================================== colour spaces ===

struct SpaceData : ObjC::HostObject { int model = 1; };   // 0 gray, 1 RGB
id cs_rgb(Ctx& x) {
    auto& s = S(x);
    if (!s.rgbSpace) { auto h = std::make_unique<SpaceData>(); h->model = 1; s.rgbSpace = newObject(x, s.colorSpace, std::move(h)); rt(x).makeImmortal(s.rgbSpace); }
    return s.rgbSpace;
}
id cs_gray(Ctx& x) {
    auto& s = S(x);
    if (!s.graySpace) { auto h = std::make_unique<SpaceData>(); h->model = 0; s.graySpace = newObject(x, s.colorSpace, std::move(h)); rt(x).makeImmortal(s.graySpace); }
    return s.graySpace;
}
int spaceModel(Ctx& x, id cs) { SpaceData* d = hd<SpaceData>(x, cs); return d ? d->model : 1; }
uint32_t cs_createWithName(Ctx& x, id name) {
    const std::string n = name ? Foundation::utf8(x, name) : "";
    return n.find("Gray") != std::string::npos ? cs_gray(x) : cs_rgb(x);
}
int32_t cs_components(Ctx& x, id cs) { return spaceModel(x, cs) == 0 ? 1 : 3; }
int32_t cs_model(Ctx& x, id cs) { return spaceModel(x, cs); }

// ================================================================ colours ===

struct ColorData : ObjC::HostObject {
    Process* proc = nullptr;
    G::Color c;
    id space = 0;
    uint32_t components = 0;   // guest float[4] (or float[2] for gray)
    ~ColorData() override { if (components && proc) proc->heap().free(components); }
};
id makeColor(Ctx& x, G::Color c, id space) {
    auto h = std::make_unique<ColorData>();
    h->proc = &x.proc;
    h->c = c;
    h->space = space ? space : cs_rgb(x);
    const bool gray = spaceModel(x, h->space) == 0;
    h->components = x.proc.heap().alloc(16);
    if (gray) { x.mem.write<float>(h->components, c.r); x.mem.write<float>(h->components + 4, c.a); }
    else { x.mem.write<float>(h->components, c.r); x.mem.write<float>(h->components + 4, c.g); x.mem.write<float>(h->components + 8, c.b); x.mem.write<float>(h->components + 12, c.a); }
    return newObject(x, S(x).color, std::move(h));
}
uint32_t col_create(Ctx& x, id space, GuestPtr comps) {
    if (!comps) return 0;
    if (spaceModel(x, space) == 0) { const float v = x.mem.read<float>(comps); return makeColor(x, {v, v, v, x.mem.read<float>(comps + 4)}, space); }
    return makeColor(x, {x.mem.read<float>(comps), x.mem.read<float>(comps + 4), x.mem.read<float>(comps + 8), x.mem.read<float>(comps + 12)}, space);
}
uint32_t col_createGenericRGB(Ctx& x, float r, float g, float b, float a) { return makeColor(x, {r, g, b, a}, cs_rgb(x)); }
uint32_t col_createGenericGray(Ctx& x, float v, float a) { return makeColor(x, {v, v, v, a}, cs_gray(x)); }
uint32_t col_copyWithAlpha(Ctx& x, id c, float a) {
    ColorData* d = hd<ColorData>(x, c);
    if (!d) return 0;
    G::Color k = d->c;
    k.a = a;
    return makeColor(x, k, d->space);
}
uint32_t col_copy(Ctx& x, id c) { ColorData* d = hd<ColorData>(x, c); return d ? makeColor(x, d->c, d->space) : 0; }
uint32_t col_components(Ctx& x, id c) { ColorData* d = hd<ColorData>(x, c); return d ? d->components : 0; }
int32_t col_numComponents(Ctx& x, id c) { ColorData* d = hd<ColorData>(x, c); return d && spaceModel(x, d->space) == 0 ? 2 : 4; }
float col_alpha(Ctx& x, id c) { ColorData* d = hd<ColorData>(x, c); return d ? d->c.a : 1; }
uint32_t col_space(Ctx& x, id c) { ColorData* d = hd<ColorData>(x, c); return d ? d->space : 0; }
bool col_equal(Ctx& x, id a, id b) {
    if (a == b) return true;
    ColorData *p = hd<ColorData>(x, a), *q = hd<ColorData>(x, b);
    return p && q && p->c.r == q->c.r && p->c.g == q->c.g && p->c.b == q->c.b && p->c.a == q->c.a;
}
uint32_t col_getConstant(Ctx& x, id name) {
    const std::string n = name ? Foundation::utf8(x, name) : "";
    if (n == "kCGColorWhite") return makeColor(x, {1, 1, 1, 1}, cs_gray(x));
    if (n == "kCGColorClear") return makeColor(x, {0, 0, 0, 0}, cs_gray(x));
    return makeColor(x, {0, 0, 0, 1}, cs_gray(x));
}

// ========================================================= data providers ===

struct ProviderData : ObjC::HostObject {
    Process* proc = nullptr;
    std::vector<uint8_t> bytes;      // host copy (files, CFData)
    uint32_t guestData = 0, guestSize = 0, info = 0, releaseFn = 0;
    id cfdata = 0;
    GuestPtr getBytes = 0, releaseInfo = 0;
    std::once_flag streamRead;
    bool streamFailed = false;

    // All current consumers request the complete contents. Buffer once so a
    // forward-only source can also serve a second image or CGDataProviderCopyData.
    bool readStream(Ctx& x) {
        constexpr uint32_t chunk = 16 * 1024;
        constexpr size_t limit = 256u * 1024 * 1024;
        struct Buffer {
            Heap& heap;
            GuestPtr address;
            ~Buffer() { heap.free(address); }
        } scratch{x.proc.heap(), x.proc.heap().alloc(chunk)};
        if (!scratch.address) return false;
        for (;;) {
            const uint32_t n = uint32_t(x.proc.callGuest(x.cpu, getBytes, {info, scratch.address, chunk}));
            if (!n) return true;
            if (n > chunk || n > limit - bytes.size()) {
                x.proc.logf(LogLevel::Warning, "CGDataProvider: invalid read count or stream exceeds 256 MiB");
                return false;
            }
            const auto* src = x.mem.host(scratch.address);
            bytes.insert(bytes.end(), src, src + n);
        }
    }
    std::vector<uint8_t> contents(Ctx& x) {
        if (getBytes) {
            std::call_once(streamRead, [&] {
                streamFailed = !readStream(x);
                if (streamFailed) std::vector<uint8_t>().swap(bytes);
            });
        }
        if (cfdata) return Foundation::dataBytes(x, cfdata);
        if (guestData) return std::vector<uint8_t>(x.mem.host(guestData), x.mem.host(guestData) + guestSize);
        return bytes;
    }
};
id newProvider(Ctx& x, std::unique_ptr<ProviderData> h) { h->proc = &x.proc; return newObject(x, S(x).provider, std::move(h)); }
uint32_t dp_createWithData(Ctx& x, uint32_t info, GuestPtr data, uint32_t size, uint32_t releaseFn) {
    auto h = std::make_unique<ProviderData>();
    h->guestData = data; h->guestSize = size; h->info = info; h->releaseFn = releaseFn;
    return newProvider(x, std::move(h));
}
uint32_t dp_createSequential(Ctx& x, uint32_t info, GuestPtr callbacks) {
    if (!callbacks || x.mem.read<uint32_t>(callbacks) != 0) return 0;
    auto h = std::make_unique<ProviderData>();
    h->info = info;
    h->getBytes = x.mem.read<uint32_t>(callbacks + 4);
    if (!h->getBytes) return 0;
    h->releaseInfo = x.mem.read<uint32_t>(callbacks + 16);
    return newProvider(x, std::move(h));
}
uint32_t dp_createWithCFData(Ctx& x, id data) {
    auto h = std::make_unique<ProviderData>();
    h->cfdata = rt(x).retain(x.cpu, data);
    return newProvider(x, std::move(h));
}
uint32_t dp_createWithFilename(Ctx& x, GuestPtr name) {
    std::ifstream in(x.proc.hostPath(x.proc.readCString(name)), std::ios::binary);
    if (!in) return 0;
    auto h = std::make_unique<ProviderData>();
    h->bytes.assign(std::istreambuf_iterator<char>(in), {});
    return newProvider(x, std::move(h));
}
uint32_t dp_createWithURL(Ctx& x, id url) {
    std::ifstream in(Foundation::urlFilePath(x, url), std::ios::binary);
    if (!in) return 0;
    auto h = std::make_unique<ProviderData>();
    h->bytes.assign(std::istreambuf_iterator<char>(in), {});
    return newProvider(x, std::move(h));
}
uint32_t dp_copyData(Ctx& x, id p) {
    ProviderData* d = hd<ProviderData>(x, p);
    if (!d) return 0;
    const auto b = d->contents(x);
    return d->streamFailed ? 0 : Foundation::makeData(x, b.data(), uint32_t(b.size()), true);
}
void dp_dealloc(Ctx& x, id self, SEL) {
    if (ProviderData* d = hd<ProviderData>(x, self)) {
        if (d->releaseInfo) x.proc.callGuest(x.cpu, d->releaseInfo, {d->info});
        if (d->releaseFn) x.proc.callGuest(x.cpu, d->releaseFn, {d->info, d->guestData, d->guestSize});
        const id cf = d->cfdata;
        d->cfdata = 0;
        if (cf) rt(x).release(x.cpu, cf);
    }
    rt(x).disposeInstance(x.cpu, self);
}

// ================================================================= images ===

// Convert raw pixels described by CGImageCreate parameters to premultiplied RGBA.
G::ImagePtr convertPixels(const uint8_t* src, size_t avail, int w, int h, int bpc, int bpp, int bpr, uint32_t bitmapInfo, int model, bool mask) {
    if (w <= 0 || h <= 0 || size_t(bpr) * size_t(h - 1) + size_t((w * bpp + 7) / 8) > avail) return nullptr;
    auto img = std::make_shared<G::Image>();
    img->width = w; img->height = h;
    img->rgba.resize(size_t(w) * size_t(h) * 4);
    const uint32_t alphaInfo = bitmapInfo & 0x1F, order = bitmapInfo & 0x7000;
    const bool premul = alphaInfo == 1 || alphaInfo == 2;
    const bool hasAlpha = alphaInfo >= 1 && alphaInfo <= 4;
    const bool alphaFirst = alphaInfo == 2 || alphaInfo == 4 || alphaInfo == 6;
    const bool little = order == 0x2000 || order == 0x1000;
    bool opaque = true;
    for (int y = 0; y < h; ++y) {
        const uint8_t* row = src + size_t(y) * size_t(bpr);
        uint8_t* o = &img->rgba[size_t(y) * size_t(w) * 4];
        for (int x = 0; x < w; ++x, o += 4) {
            uint32_t r = 0, g = 0, b = 0, a = 255;
            if (mask || alphaInfo == 7) {   // alpha-only / image mask
                const uint8_t v = bpc == 8 ? row[x] : uint8_t(((row[x * bpc / 8] >> (8 - bpc - (x * bpc) % 8)) & ((1 << bpc) - 1)) * 255 / ((1 << bpc) - 1));
                a = mask ? 255 - v : v;   // image masks: 0 paints
                r = g = b = 0;
            } else if (bpc == 8 && bpp == 32) {
                uint8_t p[4];
                std::memcpy(p, row + x * 4, 4);
                if (little) std::swap(p[0], p[3]), std::swap(p[1], p[2]);
                if (alphaFirst) { a = p[0]; r = p[1]; g = p[2]; b = p[3]; } else { r = p[0]; g = p[1]; b = p[2]; a = p[3]; }
                if (!hasAlpha) a = 255;
            } else if (bpc == 8 && bpp == 24) {
                r = row[x * 3]; g = row[x * 3 + 1]; b = row[x * 3 + 2];
            } else if (bpc == 8 && bpp == 16 && model == 0) {   // gray + alpha
                r = g = b = row[x * 2]; a = row[x * 2 + 1];
                if (alphaFirst) { a = row[x * 2]; r = g = b = row[x * 2 + 1]; }
            } else if (bpc == 8 && bpp == 8) {
                r = g = b = row[x];
            } else if (bpp == 16) {
                uint16_t v = uint16_t(row[x * 2] | row[x * 2 + 1] << 8);
                if (!little) v = uint16_t(v >> 8 | v << 8);
                if (bpc == 5) {   // 5551
                    if (alphaFirst) { a = (v >> 15) ? 255 : (hasAlpha ? 0 : 255); r = (v >> 10) & 31; g = (v >> 5) & 31; b = v & 31; }
                    else { r = v >> 11; g = (v >> 6) & 31; b = (v >> 1) & 31; a = (v & 1) || !hasAlpha ? 255 : 0; }
                    r = r * 255 / 31; g = g * 255 / 31; b = b * 255 / 31;
                } else if (bpc == 4) {   // 4444
                    if (alphaFirst) { a = v >> 12; r = (v >> 8) & 15; g = (v >> 4) & 15; b = v & 15; }
                    else { r = v >> 12; g = (v >> 8) & 15; b = (v >> 4) & 15; a = v & 15; }
                    r *= 17; g *= 17; b *= 17; a = hasAlpha ? a * 17 : 255;
                }
            }
            if (!premul && a != 255) { r = r * a / 255; g = g * a / 255; b = b * a / 255; }
            if (premul) { r = std::min(r, a); g = std::min(g, a); b = std::min(b, a); }
            o[0] = uint8_t(r); o[1] = uint8_t(g); o[2] = uint8_t(b); o[3] = uint8_t(a);
            if (a != 255) opaque = false;
        }
    }
    img->opaque = opaque;
    return img;
}

id newImage(Ctx& x, G::ImagePtr img, bool mask = false) {
    auto h = std::make_unique<ImageData>();
    h->image = std::move(img);
    h->isMask = mask;
    h->bitmapInfo = h->image && h->image->opaque ? 5 /* NoneSkipLast */ : 1;
    return newObject(x, S(x).image, std::move(h));
}
uint32_t img_create(Ctx& x, uint32_t w, uint32_t h, uint32_t bpc, uint32_t bpp, uint32_t bpr, id space, uint32_t info, id provider,
                    GuestPtr, bool, uint32_t) {
    ProviderData* p = hd<ProviderData>(x, provider);
    if (!p) return 0;
    const auto bytes = p->contents(x);
    auto img = convertPixels(bytes.data(), bytes.size(), int(w), int(h), int(bpc), int(bpp), int(bpr), info, spaceModel(x, space), false);
    if (!img) { x.proc.logf(LogLevel::Warning, "CGImageCreate: unsupported or short pixel data (%ux%u bpc %u bpp %u)", w, h, bpc, bpp); return 0; }
    return newImage(x, img);
}
uint32_t img_maskCreate(Ctx& x, uint32_t w, uint32_t h, uint32_t bpc, uint32_t bpp, uint32_t bpr, id provider, GuestPtr, bool) {
    ProviderData* p = hd<ProviderData>(x, provider);
    if (!p) return 0;
    const auto bytes = p->contents(x);
    auto img = convertPixels(bytes.data(), bytes.size(), int(w), int(h), int(bpc), int(bpp), int(bpr), 0, 0, true);
    return img ? newImage(x, img, true) : 0;
}
uint32_t img_fromProvider(Ctx& x, id provider, GuestPtr, bool, uint32_t) {
    ProviderData* p = hd<ProviderData>(x, provider);
    if (!p) return 0;
    const auto bytes = p->contents(x);
    std::string err;
    auto img = G::decodeImage(bytes.data(), bytes.size(), &err);
    if (!img) { x.proc.logf(LogLevel::Warning, "CGImage: can't decode image data: %s", err.c_str()); return 0; }
    return newImage(x, img);
}
uint32_t img_copy(Ctx& x, id img) { ImageData* d = hd<ImageData>(x, img); return d ? newImage(x, d->image, d->isMask) : 0; }
uint32_t img_inRect(Ctx& x, id img, CGRect r) {
    ImageData* d = hd<ImageData>(x, img);
    if (!d || !d->image) return 0;
    const G::Rect rr = toG(standardize(r)).intersect({0, 0, float(d->image->width), float(d->image->height)});
    const int x0 = int(std::floor(rr.x)), y0 = int(std::floor(rr.y)), x1 = int(std::ceil(rr.maxX())), y1 = int(std::ceil(rr.maxY()));
    if (x1 <= x0 || y1 <= y0) return 0;
    auto out = std::make_shared<G::Image>();
    out->width = x1 - x0; out->height = y1 - y0;
    out->rgba.resize(size_t(out->width) * size_t(out->height) * 4);
    for (int y = y0; y < y1; ++y)
        std::memcpy(&out->rgba[size_t(y - y0) * size_t(out->width) * 4], &d->image->rgba[(size_t(y) * size_t(d->image->width) + size_t(x0)) * 4], size_t(out->width) * 4);
    out->opaque = d->image->opaque;
    return newImage(x, out, d->isMask);
}
uint32_t img_withMask(Ctx& x, id img, id mask) {
    ImageData *d = hd<ImageData>(x, img), *m = hd<ImageData>(x, mask);
    if (!d || !m || !d->image || !m->image) return img_copy(x, img);
    auto out = std::make_shared<G::Image>(*d->image);
    const G::Image& mi = *m->image;
    for (int y = 0; y < out->height; ++y)
        for (int xx = 0; xx < out->width; ++xx) {
            const int mx = xx * mi.width / out->width, my = y * mi.height / out->height;
            const uint8_t* mp = &mi.rgba[(size_t(my) * size_t(mi.width) + size_t(mx)) * 4];
            // masks: alpha channel (image masks were stored inverted) or luminance for gray images
            const uint32_t k = m->isMask ? mp[3] : (mp[3] == 255 ? (mp[0] * 299u + mp[1] * 587u + mp[2] * 114u) / 1000u : mp[3]);
            uint8_t* o = &out->rgba[(size_t(y) * size_t(out->width) + size_t(xx)) * 4];
            for (int c = 0; c < 4; ++c) o[c] = uint8_t(o[c] * k / 255);
        }
    out->opaque = false;
    return newImage(x, out);
}
uint32_t img_width(Ctx& x, id img) { ImageData* d = hd<ImageData>(x, img); return d && d->image ? uint32_t(d->image->width) : 0; }
uint32_t img_height(Ctx& x, id img) { ImageData* d = hd<ImageData>(x, img); return d && d->image ? uint32_t(d->image->height) : 0; }
uint32_t img_bpc(Ctx&, id) { return 8; }
uint32_t img_bpp(Ctx&, id) { return 32; }
uint32_t img_bpr(Ctx& x, id img) { return img_width(x, img) * 4; }
uint32_t img_bitmapInfo(Ctx& x, id img) { ImageData* d = hd<ImageData>(x, img); return d ? d->bitmapInfo : 0; }
uint32_t img_alphaInfo(Ctx& x, id img) { return img_bitmapInfo(x, img) & 0x1F; }
uint32_t img_space(Ctx& x, id) { return cs_rgb(x); }
bool img_isMask(Ctx& x, id img) { ImageData* d = hd<ImageData>(x, img); return d && d->isMask; }
uint32_t img_provider(Ctx& x, id img) {
    ImageData* d = hd<ImageData>(x, img);
    if (!d || !d->image) return 0;
    auto h = std::make_unique<ProviderData>();
    h->bytes = d->image->rgba;
    if (d->bitmapInfo == 5) for (size_t i = 3; i < h->bytes.size(); i += 4) h->bytes[i] = 255;
    // Owned by the image (returned at +0): autorelease it.
    return rt(x).autorelease(x.cpu, newProvider(x, std::move(h)));
}

// ================================================================== paths ===

struct PathData : ObjC::HostObject { G::Path path; };
G::Path* pathOf(Ctx& x, id p) { PathData* d = hd<PathData>(x, p); return d ? &d->path : nullptr; }
G::Affine optTransform(Ctx& x, GuestPtr m) { return m ? toG(readStruct<CGAffineTransform>(x, m)) : G::Affine{}; }

// Build in a scratch user space, then append (transformed) to `dst`.
void appendBuilt(G::Path& dst, const G::Affine& t, const std::function<void(G::Path&)>& build) {
    G::Path tmp;
    const bool cont = dst.hasCurrent && !dst.subpaths.empty() && !dst.closed.back();
    if (dst.hasCurrent) tmp.moveTo(t.inverted().apply(dst.current));
    build(tmp);
    G::Path dev = tmp.transformed(t);
    for (size_t i = 0; i < dev.subpaths.size(); ++i) {
        auto& sp = dev.subpaths[i];
        if (i == 0 && dst.hasCurrent) {
            if (cont) dst.subpaths.back().insert(dst.subpaths.back().end(), sp.begin() + 1, sp.end());
            else if (sp.size() > 1) { dst.subpaths.push_back(sp); dst.closed.push_back(dev.closed[i]); continue; }
            if (dev.closed[i]) dst.closed.back() = true;
            continue;
        }
        dst.subpaths.push_back(sp);
        dst.closed.push_back(dev.closed[i]);
    }
    if (!dev.subpaths.empty()) {
        dst.current = dev.current;
        dst.start = dev.start;
        dst.hasCurrent = dev.hasCurrent;
    }
}
id newPath(Ctx& x, G::Path p = {}) { auto h = std::make_unique<PathData>(); h->path = std::move(p); return newObject(x, S(x).path, std::move(h)); }
uint32_t path_create(Ctx& x) { return newPath(x); }
uint32_t path_copy(Ctx& x, id p) { G::Path* s = pathOf(x, p); return s ? newPath(x, *s) : 0; }
uint32_t path_copyTransform(Ctx& x, id p, GuestPtr m) { G::Path* s = pathOf(x, p); return s ? newPath(x, s->transformed(optTransform(x, m))) : 0; }
uint32_t path_withRect(Ctx& x, CGRect r, GuestPtr m) { G::Path p; p.addRect(toG(r)); return newPath(x, p.transformed(optTransform(x, m))); }
uint32_t path_withEllipse(Ctx& x, CGRect r, GuestPtr m) { G::Path p; p.addEllipse(toG(r)); return newPath(x, p.transformed(optTransform(x, m))); }
uint32_t path_withRounded(Ctx& x, CGRect r, float rw, float rh, GuestPtr m) { G::Path p; p.addRoundedRect(toG(r), rw, rh); return newPath(x, p.transformed(optTransform(x, m))); }
void path_moveTo(Ctx& x, id p, GuestPtr m, float px, float py) { if (G::Path* s = pathOf(x, p)) s->moveTo(optTransform(x, m).apply({px, py})); }
void path_lineTo(Ctx& x, id p, GuestPtr m, float px, float py) { if (G::Path* s = pathOf(x, p)) s->lineTo(optTransform(x, m).apply({px, py})); }
void path_curveTo(Ctx& x, id p, GuestPtr m, float c1x, float c1y, float c2x, float c2y, float px, float py) {
    if (G::Path* s = pathOf(x, p)) { const G::Affine t = optTransform(x, m); s->cubicTo(t.apply({c1x, c1y}), t.apply({c2x, c2y}), t.apply({px, py})); }
}
void path_quadTo(Ctx& x, id p, GuestPtr m, float cx, float cy, float px, float py) {
    if (G::Path* s = pathOf(x, p)) { const G::Affine t = optTransform(x, m); s->quadTo(t.apply({cx, cy}), t.apply({px, py})); }
}
void path_arc(Ctx& x, id p, GuestPtr m, float cx, float cy, float r, float a0, float a1, bool cw) {
    if (G::Path* s = pathOf(x, p)) appendBuilt(*s, optTransform(x, m), [&](G::Path& t) { t.arc({cx, cy}, r, a0, a1, cw); });
}
void path_relativeArc(Ctx& x, id p, GuestPtr m, float cx, float cy, float r, float a0, float delta) {
    if (G::Path* s = pathOf(x, p)) appendBuilt(*s, optTransform(x, m), [&](G::Path& t) { t.arc({cx, cy}, r, a0, a0 + delta, delta < 0); });
}
void path_arcTo(Ctx& x, id p, GuestPtr m, float x1, float y1, float x2, float y2, float r) {
    if (G::Path* s = pathOf(x, p)) appendBuilt(*s, optTransform(x, m), [&](G::Path& t) { t.arcTo({x1, y1}, {x2, y2}, r); });
}
void path_addRect(Ctx& x, id p, GuestPtr m, CGRect r) { if (G::Path* s = pathOf(x, p)) { G::Path t; t.addRect(toG(r)); for (auto& sp : t.transformed(optTransform(x, m)).subpaths) { s->subpaths.push_back(sp); s->closed.push_back(true); } s->hasCurrent = true; s->current = s->start = s->subpaths.back().front(); } }
void path_addRects(Ctx& x, id p, GuestPtr m, GuestPtr rects, uint32_t n) { for (uint32_t i = 0; i < n; ++i) path_addRect(x, p, m, readStruct<CGRect>(x, rects + i * 16)); }
void path_addEllipse(Ctx& x, id p, GuestPtr m, CGRect r) { if (G::Path* s = pathOf(x, p)) { G::Path t; t.addEllipse(toG(r)); for (auto& sp : t.transformed(optTransform(x, m)).subpaths) { s->subpaths.push_back(sp); s->closed.push_back(true); } s->hasCurrent = true; s->current = s->start = s->subpaths.back().front(); } }
void path_addRounded(Ctx& x, id p, GuestPtr m, CGRect r, float rw, float rh) { if (G::Path* s = pathOf(x, p)) { G::Path t; t.addRoundedRect(toG(r), rw, rh); for (auto& sp : t.transformed(optTransform(x, m)).subpaths) { s->subpaths.push_back(sp); s->closed.push_back(true); } s->hasCurrent = true; s->current = s->start = s->subpaths.back().front(); } }
void path_addLines(Ctx& x, id p, GuestPtr m, GuestPtr pts, uint32_t n) {
    G::Path* s = pathOf(x, p);
    if (!s) return;
    const G::Affine t = optTransform(x, m);
    for (uint32_t i = 0; i < n; ++i) {
        const G::Point q = t.apply(toG(readStruct<CGPoint>(x, pts + i * 8)));
        if (i == 0) s->moveTo(q); else s->lineTo(q);
    }
}
void path_addPath(Ctx& x, id p, GuestPtr m, id other) {
    G::Path *s = pathOf(x, p), *o = pathOf(x, other);
    if (!s || !o) return;
    G::Path t = o->transformed(optTransform(x, m));
    s->subpaths.insert(s->subpaths.end(), t.subpaths.begin(), t.subpaths.end());
    s->closed.insert(s->closed.end(), t.closed.begin(), t.closed.end());
    if (t.hasCurrent) { s->hasCurrent = true; s->current = t.current; s->start = t.start; }
}
void path_close(Ctx& x, id p) { if (G::Path* s = pathOf(x, p)) s->close(); }
bool path_isEmpty(Ctx& x, id p) { G::Path* s = pathOf(x, p); return !s || s->empty(); }
bool path_isRect(Ctx& x, id p, GuestPtr out) {
    G::Path* s = pathOf(x, p);
    if (!s || s->subpaths.size() != 1 || s->subpaths[0].size() != 4) return false;
    const auto& q = s->subpaths[0];
    const bool axis = (q[0].y == q[1].y && q[1].x == q[2].x && q[2].y == q[3].y && q[3].x == q[0].x) ||
                      (q[0].x == q[1].x && q[1].y == q[2].y && q[2].x == q[3].x && q[3].y == q[0].y);
    if (axis && out) writeStruct(x, out, fromG(s->bounds()));
    return axis;
}
void path_bbox(Ctx& x, GuestPtr ret, id p) { G::Path* s = pathOf(x, p); writeStruct(x, ret, s && !s->empty() ? fromG(s->bounds()) : nullRect()); }
void path_current(Ctx& x, GuestPtr ret, id p) { G::Path* s = pathOf(x, p); writeStruct(x, ret, s ? fromG(s->current) : CGPoint{0, 0}); }
bool path_contains(Ctx& x, id p, GuestPtr m, CGPoint pt, bool eo) {
    G::Path* s = pathOf(x, p);
    if (!s) return false;
    return s->transformed(optTransform(x, m)).contains(toG(pt), eo);
}
bool path_equal(Ctx& x, id a, id b) {
    G::Path *p = pathOf(x, a), *q = pathOf(x, b);
    if (!p || !q || p->subpaths.size() != q->subpaths.size()) return false;
    for (size_t i = 0; i < p->subpaths.size(); ++i) {
        if (p->subpaths[i].size() != q->subpaths[i].size()) return false;
        for (size_t j = 0; j < p->subpaths[i].size(); ++j) if (p->subpaths[i][j].x != q->subpaths[i][j].x || p->subpaths[i][j].y != q->subpaths[i][j].y) return false;
    }
    return true;
}
uint32_t path_strokeCopy(Ctx& x, id p, GuestPtr m, float width, int32_t cap, int32_t join, float miter) {
    G::Path* s = pathOf(x, p);
    if (!s) return 0;
    return newPath(x, G::strokeToPath(s->transformed(optTransform(x, m)), width, cap, join, miter, {}, 0));
}
void path_apply(Ctx& x, id p, uint32_t info, uint32_t fn) {
    // CGPathApply(path, info, function(info, const CGPathElement*)): element { type; CGPoint *points }
    G::Path* s = pathOf(x, p);
    if (!s || !fn) return;
    const uint32_t elem = x.proc.heap().alloc(8), pts = x.proc.heap().alloc(24);
    x.mem.write<uint32_t>(elem + 4, pts);
    for (size_t i = 0; i < s->subpaths.size(); ++i) {
        const auto& sp = s->subpaths[i];
        for (size_t j = 0; j < sp.size(); ++j) {
            x.mem.write<uint32_t>(elem, j == 0 ? 0 : 1);   // moveTo / addLineTo
            writeStruct(x, pts, fromG(sp[j]));
            x.proc.callGuest(x.cpu, fn, {info, elem});
        }
        if (s->closed[i]) { x.mem.write<uint32_t>(elem, 4); x.proc.callGuest(x.cpu, fn, {info, elem}); }
    }
    x.proc.heap().free(elem);
    x.proc.heap().free(pts);
}

// ============================================================== gradients ===

struct GradientData : ObjC::HostObject { std::vector<std::pair<float, G::Color>> stops; };
G::Color sampleGradient(const GradientData& g, float t) {
    if (g.stops.empty()) return {};
    if (t <= g.stops.front().first) return g.stops.front().second;
    if (t >= g.stops.back().first) return g.stops.back().second;
    for (size_t i = 1; i < g.stops.size(); ++i) {
        if (t <= g.stops[i].first) {
            const auto& [t0, c0] = g.stops[i - 1];
            const auto& [t1, c1] = g.stops[i];
            const float k = t1 > t0 ? (t - t0) / (t1 - t0) : 0;
            return {c0.r + (c1.r - c0.r) * k, c0.g + (c1.g - c0.g) * k, c0.b + (c1.b - c0.b) * k, c0.a + (c1.a - c0.a) * k};
        }
    }
    return g.stops.back().second;
}
id newGradient(Ctx& x, std::vector<std::pair<float, G::Color>> stops) {
    std::sort(stops.begin(), stops.end(), [](auto& a, auto& b) { return a.first < b.first; });
    auto h = std::make_unique<GradientData>();
    h->stops = std::move(stops);
    return newObject(x, S(x).gradient, std::move(h));
}
uint32_t grad_withComponents(Ctx& x, id space, GuestPtr comps, GuestPtr locs, uint32_t n) {
    const bool gray = spaceModel(x, space) == 0;
    std::vector<std::pair<float, G::Color>> stops;
    for (uint32_t i = 0; i < n; ++i) {
        const float t = locs ? x.mem.read<float>(locs + i * 4) : (n > 1 ? float(i) / float(n - 1) : 0);
        G::Color c;
        if (gray) { const float v = x.mem.read<float>(comps + i * 8); c = {v, v, v, x.mem.read<float>(comps + i * 8 + 4)}; }
        else c = {x.mem.read<float>(comps + i * 16), x.mem.read<float>(comps + i * 16 + 4), x.mem.read<float>(comps + i * 16 + 8), x.mem.read<float>(comps + i * 16 + 12)};
        stops.emplace_back(t, c);
    }
    return newGradient(x, std::move(stops));
}
uint32_t grad_withColors(Ctx& x, id, id colors, GuestPtr locs) {
    const auto items = Foundation::arrayItems(x, colors);
    std::vector<std::pair<float, G::Color>> stops;
    for (size_t i = 0; i < items.size(); ++i) {
        const float t = locs ? x.mem.read<float>(locs + uint32_t(i) * 4) : (items.size() > 1 ? float(i) / float(items.size() - 1) : 0);
        stops.emplace_back(t, colorOf(x, items[i]));
    }
    return newGradient(x, std::move(stops));
}

// =============================================================== contexts ===

G::Clip fullClip(const G::Surface& s) { G::Clip c; c.x0 = 0; c.y0 = 0; c.x1 = s.width; c.y1 = s.height; return c; }

float ctmScale(const G::Affine& t) { return std::sqrt(std::fabs(t.det())); }

ContextData* cx(Ctx& x, id c) { return hd<ContextData>(x, c); }

void ctx_save(Ctx& x, id c) { if (ContextData* d = cx(x, c)) d->stack.push_back(d->gs()); }
void ctx_restore(Ctx& x, id c) { if (ContextData* d = cx(x, c); d && d->stack.size() > 1) d->stack.pop_back(); }
void ctx_translate(Ctx& x, id c, float tx, float ty) { if (ContextData* d = cx(x, c)) d->gs().ctm = G::Affine::translate(tx, ty).then(d->gs().ctm); }
void ctx_scale(Ctx& x, id c, float sx, float sy) { if (ContextData* d = cx(x, c)) d->gs().ctm = G::Affine::scale(sx, sy).then(d->gs().ctm); }
void ctx_rotate(Ctx& x, id c, float a) { if (ContextData* d = cx(x, c)) d->gs().ctm = G::Affine::rotate(a).then(d->gs().ctm); }
void ctx_concat(Ctx& x, id c, CGAffineTransform t) { if (ContextData* d = cx(x, c)) d->gs().ctm = toG(t).then(d->gs().ctm); }
G::Affine baseCTM(const ContextData& d) { return {1, 0, 0, -1, 0, float(d.surface.height)}; }
void ctx_getCTM(Ctx& x, GuestPtr ret, id c) {
    ContextData* d = cx(x, c);
    // The CTM reported to apps excludes the device flip, like CG (user → default user space).
    writeStruct(x, ret, d ? fromG(d->gs().ctm.then(baseCTM(*d).inverted())) : CGAffineTransform{1, 0, 0, 1, 0, 0});
}
void ctx_getUserToDevice(Ctx& x, GuestPtr ret, id c) { ContextData* d = cx(x, c); writeStruct(x, ret, d ? fromG(d->gs().ctm) : CGAffineTransform{1, 0, 0, 1, 0, 0}); }

void ctx_setRGBFill(Ctx& x, id c, float r, float g, float b, float a) { if (ContextData* d = cx(x, c)) d->gs().fill = {r, g, b, a}; }
void ctx_setRGBStroke(Ctx& x, id c, float r, float g, float b, float a) { if (ContextData* d = cx(x, c)) d->gs().stroke = {r, g, b, a}; }
void ctx_setGrayFill(Ctx& x, id c, float v, float a) { if (ContextData* d = cx(x, c)) d->gs().fill = {v, v, v, a}; }
void ctx_setGrayStroke(Ctx& x, id c, float v, float a) { if (ContextData* d = cx(x, c)) d->gs().stroke = {v, v, v, a}; }
void ctx_setFillColorWithColor(Ctx& x, id c, id col) { if (ContextData* d = cx(x, c)) d->gs().fill = colorOf(x, col); }
void ctx_setStrokeColorWithColor(Ctx& x, id c, id col) { if (ContextData* d = cx(x, c)) d->gs().stroke = colorOf(x, col); }
G::Color readComponents(Ctx& x, GuestPtr p, bool gray) {
    if (!p) return {0, 0, 0, 1};
    if (gray) { const float v = x.mem.read<float>(p); return {v, v, v, x.mem.read<float>(p + 4)}; }
    return {x.mem.read<float>(p), x.mem.read<float>(p + 4), x.mem.read<float>(p + 8), x.mem.read<float>(p + 12)};
}
void ctx_setFillColor(Ctx& x, id c, GuestPtr comps) { if (ContextData* d = cx(x, c)) d->gs().fill = readComponents(x, comps, false); }
void ctx_setStrokeColor(Ctx& x, id c, GuestPtr comps) { if (ContextData* d = cx(x, c)) d->gs().stroke = readComponents(x, comps, false); }
void ctx_setCMYKFill(Ctx& x, id c, float cy, float m, float y, float k, float a) { if (ContextData* d = cx(x, c)) d->gs().fill = {(1 - cy) * (1 - k), (1 - m) * (1 - k), (1 - y) * (1 - k), a}; }
void ctx_setAlpha(Ctx& x, id c, float a) { if (ContextData* d = cx(x, c)) d->gs().alpha = std::clamp(a, 0.0f, 1.0f); }
void ctx_setLineWidth(Ctx& x, id c, float w) { if (ContextData* d = cx(x, c)) d->gs().lineWidth = w; }
void ctx_setLineCap(Ctx& x, id c, int32_t v) { if (ContextData* d = cx(x, c)) d->gs().lineCap = v; }
void ctx_setLineJoin(Ctx& x, id c, int32_t v) { if (ContextData* d = cx(x, c)) d->gs().lineJoin = v; }
void ctx_setMiter(Ctx& x, id c, float v) { if (ContextData* d = cx(x, c)) d->gs().miterLimit = v; }
void ctx_setFlatness(Ctx& x, id c, float v) { if (ContextData* d = cx(x, c)) d->gs().flatness = v; }
void ctx_setLineDash(Ctx& x, id c, float phase, GuestPtr lengths, uint32_t n) {
    ContextData* d = cx(x, c);
    if (!d) return;
    d->gs().dash.clear();
    for (uint32_t i = 0; i < n && lengths; ++i) d->gs().dash.push_back(x.mem.read<float>(lengths + i * 4));
    d->gs().dashPhase = phase;
}
G::BlendMode blendMode(int32_t m) {
    switch (m) {
        case 1: return G::BlendMode::Multiply;
        case 2: return G::BlendMode::Screen;
        case 3: return G::BlendMode::Overlay;
        case 4: return G::BlendMode::Darken;
        case 5: return G::BlendMode::Lighten;
        case 16: return G::BlendMode::Clear;
        case 17: return G::BlendMode::Copy;
        case 18: return G::BlendMode::SourceIn;
        case 22: return G::BlendMode::DestinationIn;
        case 23: return G::BlendMode::DestinationOut;
        case 27: return G::BlendMode::PlusLighter;
        default: return G::BlendMode::Normal;
    }
}
void ctx_setBlend(Ctx& x, id c, int32_t m) { if (ContextData* d = cx(x, c)) d->gs().blend = blendMode(m); }
void ctx_setAA(Ctx& x, id c, bool v) { if (ContextData* d = cx(x, c)) d->gs().antialias = v; }
void ctx_setInterp(Ctx& x, id c, int32_t q) { if (ContextData* d = cx(x, c)) d->gs().smoothImages = q != 1; }
int32_t ctx_getInterp(Ctx& x, id c) { ContextData* d = cx(x, c); return d && !d->gs().smoothImages ? 1 : 0; }
void ctx_ignore1(Ctx&, id, uint32_t) {}
// Shadows. The offset is in the context's base space, not affected by the CTM: one unit is one
// device pixel times the context's own scale (2 for a @2x UIKit context). Base space is y-up in a
// bitmap context; a UIKit context draws y-down, and there (iOS 3.2+) a positive height moves the
// shadow down. A NULL color turns shadows off.
void setShadow(Ctx& x, id c, CGSize off, float blur, G::Color col) {
    ContextData* d = cx(x, c);
    if (!d) return;
    GState& g = d->gs();
    const float scale = std::max(0.01f, d->baseScale);
    g.shadowDX = off.width * scale;
    g.shadowDY = (d->baseYDown ? off.height : -off.height) * scale;
    g.shadowBlur = std::max(0.0f, blur) * scale;
    g.shadowColor = col;
}
void ctx_setShadow(Ctx& x, id c, CGSize off, float blur) { setShadow(x, c, off, blur, {0, 0, 0, 1.0f / 3.0f}); }
void ctx_setShadowColor(Ctx& x, id c, CGSize off, float blur, id color) {
    setShadow(x, c, off, blur, color ? colorOf(x, color) : G::Color{0, 0, 0, 0});
}

// Runs `draw` (which paints into d.surface with the current state) with the current shadow: the
// shape is first painted alone, its coverage blurred, tinted and composited at the offset, then
// the shape itself is painted.
template <class F> void shadowed(ContextData& d, F&& draw) {
    GState& g = d.gs();
    if (g.shadowColor.a <= 0 || (g.shadowDX == 0 && g.shadowDY == 0 && g.shadowBlur <= 0) ||
        d.surface.width <= 0 || d.surface.height <= 0) {
        draw();
        return;
    }
    const int w = d.surface.width, h = d.surface.height;
    G::Image shape;
    shape.width = w;
    shape.height = h;
    shape.rgba.assign(size_t(w) * size_t(h) * 4, 0);
    const G::Surface saved = d.surface;
    const GState savedState = g;
    d.surface = shape.surface();
    g.clip = G::Clip{0, 0, w, h, nullptr};
    g.blend = G::BlendMode::Normal;
    g.shadowColor.a = 0;
    draw();
    d.surface = saved;
    d.gs() = savedState;
    // Coverage → blurred alpha (three box passes approximate a Gaussian of sigma blur/2).
    std::vector<float> a(size_t(w) * size_t(h)), tmp(a.size());
    for (size_t i = 0; i < a.size(); ++i) a[i] = shape.rgba[i * 4 + 3] / 255.0f;
    const int r = int(std::lround(d.gs().shadowBlur / 2.0f));
    for (int pass = 0; r > 0 && pass < 3; ++pass) {
        for (int y = 0; y < h; ++y) {
            float sum = 0;
            const float* row = &a[size_t(y) * w];
            for (int x = -r; x <= r; ++x) sum += row[std::clamp(x, 0, w - 1)];
            for (int x = 0; x < w; ++x) {
                tmp[size_t(y) * w + x] = sum / float(2 * r + 1);
                sum += row[std::min(x + r + 1, w - 1)] - row[std::max(x - r, 0)];
            }
        }
        for (int x = 0; x < w; ++x) {
            float sum = 0;
            for (int y = -r; y <= r; ++y) sum += tmp[size_t(std::clamp(y, 0, h - 1)) * w + x];
            for (int y = 0; y < h; ++y) {
                a[size_t(y) * w + x] = sum / float(2 * r + 1);
                sum += tmp[size_t(std::min(y + r + 1, h - 1)) * w + x] - tmp[size_t(std::max(y - r, 0)) * w + x];
            }
        }
    }
    const G::Color sc = d.gs().shadowColor;
    G::Image shadow;
    shadow.width = w;
    shadow.height = h;
    shadow.rgba.resize(shape.rgba.size());
    for (size_t i = 0; i < a.size(); ++i) {
        const float cov = a[i] * sc.a;
        shadow.rgba[i * 4 + 0] = uint8_t(std::lround(std::clamp(sc.r * cov, 0.0f, 1.0f) * 255));
        shadow.rgba[i * 4 + 1] = uint8_t(std::lround(std::clamp(sc.g * cov, 0.0f, 1.0f) * 255));
        shadow.rgba[i * 4 + 2] = uint8_t(std::lround(std::clamp(sc.b * cov, 0.0f, 1.0f) * 255));
        shadow.rgba[i * 4 + 3] = uint8_t(std::lround(std::clamp(cov, 0.0f, 1.0f) * 255));
    }
    G::drawImage(d.surface, shadow, G::Affine::translate(d.gs().shadowDX, d.gs().shadowDY), d.gs().clip, 1, false, d.gs().blend);
    draw();
}

// ---- path construction (device space)
void ctx_beginPath(Ctx& x, id c) { if (ContextData* d = cx(x, c)) d->path = {}; }
void ctx_moveTo(Ctx& x, id c, float px, float py) { if (ContextData* d = cx(x, c)) d->path.moveTo(d->gs().ctm.apply({px, py})); }
void ctx_lineTo(Ctx& x, id c, float px, float py) { if (ContextData* d = cx(x, c)) d->path.lineTo(d->gs().ctm.apply({px, py})); }
void ctx_curveTo(Ctx& x, id c, float c1x, float c1y, float c2x, float c2y, float px, float py) {
    if (ContextData* d = cx(x, c)) { const G::Affine& t = d->gs().ctm; d->path.cubicTo(t.apply({c1x, c1y}), t.apply({c2x, c2y}), t.apply({px, py})); }
}
void ctx_quadTo(Ctx& x, id c, float cx_, float cy, float px, float py) {
    if (ContextData* d = cx(x, c)) { const G::Affine& t = d->gs().ctm; d->path.quadTo(t.apply({cx_, cy}), t.apply({px, py})); }
}
void ctx_arc(Ctx& x, id c, float px, float py, float r, float a0, float a1, int32_t cw) {
    if (ContextData* d = cx(x, c)) appendBuilt(d->path, d->gs().ctm, [&](G::Path& t) { t.arc({px, py}, r, a0, a1, cw != 0); });
}
void ctx_arcTo(Ctx& x, id c, float x1, float y1, float x2, float y2, float r) {
    if (ContextData* d = cx(x, c)) appendBuilt(d->path, d->gs().ctm, [&](G::Path& t) { t.arcTo({x1, y1}, {x2, y2}, r); });
}
void addUserPath(ContextData& d, const G::Path& user) {
    G::Path dev = user.transformed(d.gs().ctm);
    d.path.subpaths.insert(d.path.subpaths.end(), dev.subpaths.begin(), dev.subpaths.end());
    d.path.closed.insert(d.path.closed.end(), dev.closed.begin(), dev.closed.end());
    if (dev.hasCurrent) { d.path.hasCurrent = true; d.path.current = dev.current; d.path.start = dev.start; }
}
void ctx_addRect(Ctx& x, id c, CGRect r) { if (ContextData* d = cx(x, c)) { G::Path p; p.addRect(toG(r)); addUserPath(*d, p); } }
void ctx_addRects(Ctx& x, id c, GuestPtr rects, uint32_t n) { for (uint32_t i = 0; i < n; ++i) ctx_addRect(x, c, readStruct<CGRect>(x, rects + i * 16)); }
void ctx_addEllipse(Ctx& x, id c, CGRect r) { if (ContextData* d = cx(x, c)) { G::Path p; p.addEllipse(toG(r)); addUserPath(*d, p); } }
void ctx_addLines(Ctx& x, id c, GuestPtr pts, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        const CGPoint p = readStruct<CGPoint>(x, pts + i * 8);
        if (i == 0) ctx_moveTo(x, c, p.x, p.y); else ctx_lineTo(x, c, p.x, p.y);
    }
}
void ctx_addPath(Ctx& x, id c, id path) { ContextData* d = cx(x, c); G::Path* p = pathOf(x, path); if (d && p) addUserPath(*d, *p); }
void ctx_closePath(Ctx& x, id c) { if (ContextData* d = cx(x, c)) d->path.close(); }
bool ctx_isPathEmpty(Ctx& x, id c) { ContextData* d = cx(x, c); return !d || d->path.empty(); }
void ctx_pathCurrent(Ctx& x, GuestPtr ret, id c) {
    ContextData* d = cx(x, c);
    writeStruct(x, ret, d && d->path.hasCurrent ? fromG(d->gs().ctm.inverted().apply(d->path.current)) : CGPoint{0, 0});
}
void ctx_pathBBox(Ctx& x, GuestPtr ret, id c) {
    ContextData* d = cx(x, c);
    if (!d || d->path.empty()) { writeStruct(x, ret, nullRect()); return; }
    writeStruct(x, ret, fromG(d->gs().ctm.inverted().applyRect(d->path.bounds())));
}
bool ctx_pathContains(Ctx& x, id c, CGPoint p, int32_t mode) {
    ContextData* d = cx(x, c);
    return d && d->path.contains(d->gs().ctm.apply(toG(p)), mode == 1 || mode == 4);
}

G::Path devStroke(ContextData& d, const G::Path& devPath) {
    const GState& g = d.gs();
    const float s = ctmScale(g.ctm);
    std::vector<float> dash = g.dash;
    for (float& v : dash) v *= s;
    return G::strokeToPath(devPath, std::max(g.lineWidth * s, 0.35f), g.lineCap, g.lineJoin, g.miterLimit, dash, g.dashPhase * s);
}
void doFill(ContextData& d, const G::Path& p, bool eo) {
    shadowed(d, [&] { G::fillPath(d.surface, p, eo, d.gs().fill, d.gs().clip, d.gs().blend, d.gs().alpha); });
}
void doStroke(ContextData& d, const G::Path& p) {
    const G::Path stroked = devStroke(d, p);
    shadowed(d, [&] { G::fillPath(d.surface, stroked, false, d.gs().stroke, d.gs().clip, d.gs().blend, d.gs().alpha); });
}

void ctx_fillPath(Ctx& x, id c) { if (ContextData* d = cx(x, c)) { doFill(*d, d->path, false); d->path = {}; } }
void ctx_eoFillPath(Ctx& x, id c) { if (ContextData* d = cx(x, c)) { doFill(*d, d->path, true); d->path = {}; } }
void ctx_strokePath(Ctx& x, id c) { if (ContextData* d = cx(x, c)) { doStroke(*d, d->path); d->path = {}; } }
void ctx_drawPath(Ctx& x, id c, int32_t mode) {
    ContextData* d = cx(x, c);
    if (!d) return;
    // kCGPathFill, EOFill, Stroke, FillStroke, EOFillStroke
    if (mode == 0 || mode == 3) doFill(*d, d->path, false);
    if (mode == 1 || mode == 4) doFill(*d, d->path, true);
    if (mode >= 2) doStroke(*d, d->path);
    d->path = {};
}
void ctx_replaceWithStroked(Ctx& x, id c) { if (ContextData* d = cx(x, c)) d->path = devStroke(*d, d->path); }
void ctx_fillRect(Ctx& x, id c, CGRect r) {
    ContextData* d = cx(x, c);
    if (!d) return;
    G::Path p;
    p.addRect(toG(r));
    G::Path dev = p.transformed(d->gs().ctm);
    if (d->gs().ctm.axisAligned())
        shadowed(*d, [&] { G::fillRect(d->surface, dev.bounds(), d->gs().fill, d->gs().clip, d->gs().blend, d->gs().alpha); });
    else doFill(*d, dev, false);
}
void ctx_fillRects(Ctx& x, id c, GuestPtr rects, uint32_t n) { for (uint32_t i = 0; i < n; ++i) ctx_fillRect(x, c, readStruct<CGRect>(x, rects + i * 16)); }
void ctx_strokeRectWidth(Ctx& x, id c, CGRect r, float w) {
    ContextData* d = cx(x, c);
    if (!d) return;
    const float old = d->gs().lineWidth;
    d->gs().lineWidth = w;
    G::Path p;
    p.addRect(toG(r));
    doStroke(*d, p.transformed(d->gs().ctm));
    d->gs().lineWidth = old;
}
void ctx_strokeRect(Ctx& x, id c, CGRect r) { ContextData* d = cx(x, c); if (d) ctx_strokeRectWidth(x, c, r, d->gs().lineWidth); }
void ctx_clearRect(Ctx& x, id c, CGRect r) {
    ContextData* d = cx(x, c);
    if (!d) return;
    G::Path p;
    p.addRect(toG(r));
    G::fillPath(d->surface, p.transformed(d->gs().ctm), false, {0, 0, 0, 0}, d->gs().clip, G::BlendMode::Copy, 1);
}
void ctx_fillEllipse(Ctx& x, id c, CGRect r) { if (ContextData* d = cx(x, c)) { G::Path p; p.addEllipse(toG(r)); doFill(*d, p.transformed(d->gs().ctm), false); } }
void ctx_strokeEllipse(Ctx& x, id c, CGRect r) { if (ContextData* d = cx(x, c)) { G::Path p; p.addEllipse(toG(r)); doStroke(*d, p.transformed(d->gs().ctm)); } }
void ctx_strokeSegments(Ctx& x, id c, GuestPtr pts, uint32_t n) {
    ContextData* d = cx(x, c);
    if (!d) return;
    G::Path p;
    for (uint32_t i = 0; i + 1 < n; i += 2) {
        p.moveTo(d->gs().ctm.apply(toG(readStruct<CGPoint>(x, pts + i * 8))));
        p.lineTo(d->gs().ctm.apply(toG(readStruct<CGPoint>(x, pts + (i + 1) * 8))));
    }
    doStroke(*d, p);
}

// ---- clipping
void ctx_clip(Ctx& x, id c) { if (ContextData* d = cx(x, c)) { d->gs().clip = G::intersectClip(d->gs().clip, d->path, false); d->path = {}; } }
void ctx_eoClip(Ctx& x, id c) { if (ContextData* d = cx(x, c)) { d->gs().clip = G::intersectClip(d->gs().clip, d->path, true); d->path = {}; } }
void ctx_clipToRect(Ctx& x, id c, CGRect r) {
    ContextData* d = cx(x, c);
    if (!d) return;
    G::Path p;
    p.addRect(toG(standardize(r)));
    d->gs().clip = G::intersectClip(d->gs().clip, p.transformed(d->gs().ctm), false);
}
void ctx_clipToRects(Ctx& x, id c, GuestPtr rects, uint32_t n) {
    ContextData* d = cx(x, c);
    if (!d) return;
    G::Path p;
    for (uint32_t i = 0; i < n; ++i) p.addRect(toG(standardize(readStruct<CGRect>(x, rects + i * 16))));
    d->gs().clip = G::intersectClip(d->gs().clip, p.transformed(d->gs().ctm), false);
}
void ctx_clipToMask(Ctx& x, id c, CGRect r, id mask) {
    ContextData* d = cx(x, c);
    ImageData* m = hd<ImageData>(x, mask);
    if (!d || !m || !m->image) return;
    // Rasterize the mask image into a coverage buffer over the clip bounds.
    G::Clip& cl = d->gs().clip;
    G::Image cov;
    cov.width = cl.x1 - cl.x0; cov.height = cl.y1 - cl.y0;
    if (cov.width <= 0 || cov.height <= 0) return;
    cov.rgba.assign(size_t(cov.width) * size_t(cov.height) * 4, 0);
    G::Surface s = cov.surface();
    const G::Rect rr = toG(r);
    G::Affine m2{rr.w / float(m->image->width), 0, 0, -rr.h / float(m->image->height), rr.x, rr.maxY()};
    G::Affine toCov = m2.then(d->gs().ctm).then(G::Affine::translate(float(-cl.x0), float(-cl.y0)));
    G::Image src = *m->image;
    if (!m->isMask) {   // a normal image: use its luminance (CG uses the image's gray values as alpha)
        for (size_t i = 0; i < src.rgba.size(); i += 4) {
            const uint32_t lum = (src.rgba[i] * 299u + src.rgba[i + 1] * 587u + src.rgba[i + 2] * 114u) / 1000u;
            src.rgba[i + 3] = uint8_t(lum); src.rgba[i] = src.rgba[i + 1] = src.rgba[i + 2] = 0;
        }
    }
    G::Clip all; all.x0 = 0; all.y0 = 0; all.x1 = cov.width; all.y1 = cov.height;
    G::drawImage(s, src, toCov, all, 1, true, G::BlendMode::Copy);
    auto mk = std::make_shared<std::vector<uint8_t>>(size_t(cov.width) * size_t(cov.height));
    for (int y = 0; y < cov.height; ++y)
        for (int xx = 0; xx < cov.width; ++xx)
            (*mk)[size_t(y) * size_t(cov.width) + size_t(xx)] = uint8_t(cov.rgba[(size_t(y) * size_t(cov.width) + size_t(xx)) * 4 + 3] * cl.at(xx + cl.x0, y + cl.y0) / 255);
    G::Clip out = cl;
    out.mask = mk;
    cl = out;
}
void ctx_clipBBox(Ctx& x, GuestPtr ret, id c) {
    ContextData* d = cx(x, c);
    if (!d) { writeStruct(x, ret, nullRect()); return; }
    const G::Clip& cl = d->gs().clip;
    writeStruct(x, ret, fromG(d->gs().ctm.inverted().applyRect({float(cl.x0), float(cl.y0), float(cl.x1 - cl.x0), float(cl.y1 - cl.y0)})));
}

// ---- images
void drawImageUser(ContextData& d, const G::Image& img, const G::Rect& r, bool yDown, float alpha, G::BlendMode m, const G::Color* tint = nullptr) {
    if (img.width <= 0 || img.height <= 0) return;
    const G::Affine toUser = yDown ? G::Affine{r.w / float(img.width), 0, 0, r.h / float(img.height), r.x, r.y}
                                   : G::Affine{r.w / float(img.width), 0, 0, -r.h / float(img.height), r.x, r.maxY()};
    shadowed(d, [&] { G::drawImage(d.surface, img, toUser.then(d.gs().ctm), d.gs().clip, alpha * d.gs().alpha, d.gs().smoothImages, m, tint); });
}
void ctx_drawImage(Ctx& x, id c, CGRect r, id image) {
    ContextData* d = cx(x, c);
    ImageData* i = hd<ImageData>(x, image);
    if (!d || !i || !i->image) return;
    if (i->isMask) { const G::Color f = d->gs().fill; drawImageUser(*d, *i->image, toG(r), false, 1, d->gs().blend, &f); return; }
    drawImageUser(*d, *i->image, toG(r), false, 1, d->gs().blend);
}
void ctx_drawTiled(Ctx& x, id c, CGRect r, id image) {
    ContextData* d = cx(x, c);
    ImageData* i = hd<ImageData>(x, image);
    if (!d || !i || !i->image || r.size.width <= 0 || r.size.height <= 0) return;
    // Tile over the clip bounds (in user space).
    const G::Clip& cl = d->gs().clip;
    const G::Rect ub = d->gs().ctm.inverted().applyRect({float(cl.x0), float(cl.y0), float(cl.x1 - cl.x0), float(cl.y1 - cl.y0)});
    const float tw = r.size.width, th = r.size.height;
    const float sx = r.origin.x + std::floor((ub.x - r.origin.x) / tw) * tw, sy = r.origin.y + std::floor((ub.y - r.origin.y) / th) * th;
    int guard = 0;
    for (float yy = sy; yy < ub.maxY() && guard < 100000; yy += th)
        for (float xx = sx; xx < ub.maxX() && guard < 100000; xx += tw, ++guard) drawImageUser(*d, *i->image, {xx, yy, tw, th}, false, 1, d->gs().blend);
}

// ---- gradients
void drawGradient(ContextData& d, const GradientData& g, uint32_t options, const std::function<bool(G::Point, float&)>& tAt) {
    const G::Clip& cl = d.gs().clip;
    const G::Affine inv = d.gs().ctm.inverted();
    G::Image tmp;
    tmp.width = cl.x1 - cl.x0; tmp.height = cl.y1 - cl.y0;
    if (tmp.width <= 0 || tmp.height <= 0) return;
    tmp.rgba.assign(size_t(tmp.width) * size_t(tmp.height) * 4, 0);
    for (int y = 0; y < tmp.height; ++y)
        for (int xx = 0; xx < tmp.width; ++xx) {
            const G::Point u = inv.apply({float(cl.x0 + xx) + 0.5f, float(cl.y0 + y) + 0.5f});
            float t;
            if (!tAt(u, t)) continue;
            if (t < 0 && !(options & 1)) continue;
            if (t > 1 && !(options & 2)) continue;
            const G::Color c = sampleGradient(g, std::clamp(t, 0.0f, 1.0f));
            uint8_t* o = &tmp.rgba[(size_t(y) * size_t(tmp.width) + size_t(xx)) * 4];
            o[0] = uint8_t(c.r * c.a * 255); o[1] = uint8_t(c.g * c.a * 255); o[2] = uint8_t(c.b * c.a * 255); o[3] = uint8_t(c.a * 255);
        }
    G::drawImage(d.surface, tmp, G::Affine::translate(float(cl.x0), float(cl.y0)), cl, d.gs().alpha, false, d.gs().blend);
}
void ctx_linearGradient(Ctx& x, id c, id grad, CGPoint s, CGPoint e, uint32_t options) {
    ContextData* d = cx(x, c);
    GradientData* g = hd<GradientData>(x, grad);
    if (!d || !g) return;
    const float dx = e.x - s.x, dy = e.y - s.y, len2 = dx * dx + dy * dy;
    drawGradient(*d, *g, options, [&](G::Point u, float& t) {
        t = len2 > 0 ? ((u.x - s.x) * dx + (u.y - s.y) * dy) / len2 : 0;
        return true;
    });
}
// ---- CGFunction / CGShading (axial): the function is the game's own callback, sampled once when
// the shading is made into gradient stops; drawing then works like CGContextDrawLinearGradient.
struct FunctionData : ObjC::HostObject {
    uint32_t info = 0, evaluate = 0, releaseInfo = 0, rangeDim = 0;
    float domain0 = 0, domain1 = 1;
};
struct ShadingData : ObjC::HostObject {
    GradientData gradient;
    CGPoint start{}, end{};
    uint32_t options = 0;   // kCGGradientDrawsBeforeStartLocation | AfterEndLocation
};
void function_dealloc(Ctx& x, id self, SEL) {
    if (FunctionData* f = hd<FunctionData>(x, self)) if (f->releaseInfo) x.proc.callGuest(x.cpu, f->releaseInfo, {f->info});
    rt(x).disposeInstance(x.cpu, self);
}
// CGFunctionCreate(info, domainDimension, domain, rangeDimension, range, callbacks{version, evaluate, releaseInfo})
uint32_t fn_create(Ctx& x, uint32_t info, uint32_t domainDim, GuestPtr domain, uint32_t rangeDim, GuestPtr, GuestPtr callbacks) {
    if (!callbacks || domainDim != 1 || rangeDim == 0 || rangeDim > 16) return 0;
    auto h = std::make_unique<FunctionData>();
    h->info = info;
    h->evaluate = x.mem.read<uint32_t>(callbacks + 4);
    h->releaseInfo = x.mem.read<uint32_t>(callbacks + 8);
    h->rangeDim = rangeDim;
    if (domain) { h->domain0 = x.mem.read<float>(domain); h->domain1 = x.mem.read<float>(domain + 4); }
    if (!h->evaluate) return 0;
    return newObject(x, S(x).function, std::move(h));
}
uint32_t shading_createAxial(Ctx& x, id space, CGPoint start, CGPoint end, id function, bool extendStart, bool extendEnd) {
    FunctionData* f = hd<FunctionData>(x, function);
    if (!f) return 0;
    const uint32_t comps = space ? cs_components(x, space) : 3;
    auto h = std::make_unique<ShadingData>();
    h->start = start;
    h->end = end;
    h->options = (extendStart ? 1u : 0u) | (extendEnd ? 2u : 0u);
    const uint32_t in = x.proc.heap().alloc(4), out = x.proc.heap().alloc(16 * 4);
    constexpr int kSamples = 64;
    for (int i = 0; i <= kSamples; ++i) {
        const float t = float(i) / kSamples;
        x.mem.write<float>(in, f->domain0 + (f->domain1 - f->domain0) * t);
        for (uint32_t k = 0; k < 16; ++k) x.mem.write<float>(out + k * 4, 0);
        x.proc.callGuest(x.cpu, f->evaluate, {f->info, in, out});
        float v[16];
        for (uint32_t k = 0; k < f->rangeDim; ++k) v[k] = x.mem.read<float>(out + k * 4);
        G::Color c;
        if (comps == 1) c = {v[0], v[0], v[0], f->rangeDim > 1 ? v[1] : 1};
        else c = {v[0], f->rangeDim > 1 ? v[1] : 0, f->rangeDim > 2 ? v[2] : 0, f->rangeDim > 3 ? v[3] : 1};
        h->gradient.stops.push_back({t, c});
    }
    x.proc.heap().free(in);
    x.proc.heap().free(out);
    return newObject(x, S(x).shading, std::move(h));
}
void ctx_drawShading(Ctx& x, id c, id shading) {
    ContextData* d = cx(x, c);
    ShadingData* sh = hd<ShadingData>(x, shading);
    if (!d || !sh) return;
    const CGPoint s = sh->start, e = sh->end;
    const float dx = e.x - s.x, dy = e.y - s.y, len2 = dx * dx + dy * dy;
    drawGradient(*d, sh->gradient, sh->options, [&](G::Point u, float& t) {
        t = len2 > 0 ? ((u.x - s.x) * dx + (u.y - s.y) * dy) / len2 : 0;
        return true;
    });
}

void ctx_radialGradient(Ctx& x, id c, id grad, CGPoint c0, float r0, CGPoint c1, float r1, uint32_t options) {
    ContextData* d = cx(x, c);
    GradientData* g = hd<GradientData>(x, grad);
    if (!d || !g) return;
    const float cdx = c1.x - c0.x, cdy = c1.y - c0.y, dr = r1 - r0;
    const float a = cdx * cdx + cdy * cdy - dr * dr;
    drawGradient(*d, *g, options, [&](G::Point u, float& t) {
        const float pdx = u.x - c0.x, pdy = u.y - c0.y;
        const float b = pdx * cdx + pdy * cdy + r0 * dr;
        const float cc = pdx * pdx + pdy * pdy - r0 * r0;
        if (std::fabs(a) < 1e-6f) {
            if (std::fabs(b) < 1e-6f) return false;
            t = cc / (2 * b);
        } else {
            const float disc = b * b - a * cc;
            if (disc < 0) return false;
            const float sq = std::sqrt(disc);
            t = (b + sq) / a;
            if (r0 + t * dr < 0) t = (b - sq) / a;
        }
        return r0 + t * dr >= 0;
    });
}

// ---- text (legacy CGContextShowText family)
void showText(Ctx& x, ContextData& d, const std::string& s, G::Point pos) {
    const GState& g = d.gs();
    G::FontDesc f;
    f.name = g.fontName;
    f.size = g.fontSize;
    f.bold = g.fontName.find("Bold") != std::string::npos;
    const G::Affine textToDevice = g.textMatrix.then(G::Affine::translate(pos.x, pos.y)).then(g.ctm);
    const float scale = std::max(ctmScale(textToDevice), 0.01f);
    G::TextLayout lay;
    auto mask = G::textBackend().render(s, f, scale, &lay);
    if (mask && g.textMode != 3) {   // kCGTextInvisible
        // image pixels (y down) → text space (y up, baseline at 0)
        const G::Affine imgToText{1 / scale, 0, 0, -1 / scale, 0, lay.ascent};
        const G::Color fill = g.fill;
        shadowed(d, [&] { G::drawImage(d.surface, *mask, imgToText.then(textToDevice), d.gs().clip, d.gs().alpha, true, d.gs().blend, &fill); });
    }
    d.textPos = {pos.x + lay.width + g.charSpacing * float(s.size()), pos.y};
}
std::shared_ptr<G::TrueTypeFont> systemFace(Ctx& x, const std::string& name);
void ctx_selectFont(Ctx& x, id c, GuestPtr name, float size, uint32_t) {
    if (ContextData* d = cx(x, c)) {
        d->gs().fontName = x.proc.readCString(name);
        d->gs().fontSize = size;
        d->gs().fontFace = systemFace(x, d->gs().fontName);
    }
}
void ctx_setFontSize(Ctx& x, id c, float size) { if (ContextData* d = cx(x, c)) d->gs().fontSize = size; }
struct FontData : ObjC::HostObject {
    std::string name;
    std::shared_ptr<G::TrueTypeFont> face;
    float size = 12;
    G::Affine matrix;
};
void ctx_setFont(Ctx& x, id c, id font) {
    if (ContextData* d = cx(x,c)) if (FontData* f = hd<FontData>(x,font)) {
        d->gs().fontName = f->name;
        // Saved graphics states own the selected outline independently of the
        // CGFont/provider wrappers, which the guest may release immediately.
        d->gs().fontFace = f->face;
    }
}
void ctx_setCharSpacing(Ctx& x, id c, float v) { if (ContextData* d = cx(x, c)) d->gs().charSpacing = v; }
void ctx_setTextMode(Ctx& x, id c, int32_t m) { if (ContextData* d = cx(x, c)) d->gs().textMode = m; }
void ctx_setTextMatrix(Ctx& x, id c, CGAffineTransform t) { if (ContextData* d = cx(x, c)) d->gs().textMatrix = toG(t); }
void ctx_getTextMatrix(Ctx& x, GuestPtr ret, id c) { ContextData* d = cx(x, c); writeStruct(x, ret, d ? fromG(d->gs().textMatrix) : CGAffineTransform{1, 0, 0, 1, 0, 0}); }
void ctx_setTextPos(Ctx& x, id c, float px, float py) { if (ContextData* d = cx(x, c)) d->textPos = {px, py}; }
void ctx_getTextPos(Ctx& x, GuestPtr ret, id c) { ContextData* d = cx(x, c); writeStruct(x, ret, d ? fromG(d->textPos) : CGPoint{0, 0}); }
void ctx_showTextAt(Ctx& x, id c, float px, float py, GuestPtr str, uint32_t len) {
    ContextData* d = cx(x, c);
    if (!d || !str) return;
    showText(x, *d, std::string(reinterpret_cast<const char*>(x.mem.host(str)), len), {px, py});
}
void ctx_showText(Ctx& x, id c, GuestPtr str, uint32_t len) { ContextData* d = cx(x, c); if (d) ctx_showTextAt(x, c, d->textPos.x, d->textPos.y, str, len); }
void ctx_showGlyphs(Ctx& x, id c, GuestPtr glyphs, uint32_t count) {
    auto* d = cx(x,c);
    if (!d || !count) return;
    const uint64_t end = uint64_t(glyphs) + uint64_t(count)*2;
    auto fault = [&](uint32_t at) {
        throw CPU::GuestFault(CPU::Exit::MemFault,at,x.cpu.r[CPU::kPC],uint32_t(x.cpu.thumb),"CGContextShowGlyphs glyph array is not readable");
    };
    if (end > (uint64_t(1)<<32)) fault(glyphs);
    for (uint64_t at = glyphs; at < end; at = ((at>>12)+1)<<12)
        if (!(x.mem.protAt(uint32_t(at)) & Memory::kProtRead)) fault(uint32_t(at));
    auto& g = d->gs();
    if (!g.fontFace) { x.proc.reportMissing("CGContextShowGlyphs system font outlines"); return; }
    const auto origin = d->textPos;
    float advance = 0;
    G::Path clipPath;
    for (uint32_t i=0;i<count;++i) {
        const auto glyph = x.mem.read<uint16_t>(glyphs+i*2);
        const auto transform = G::Affine::translate(advance,0).then(g.textMatrix)
            .then(G::Affine::translate(origin.x,origin.y)).then(g.ctm);
        if (g.textMode != 3) {
            const auto path = g.fontFace->outline(glyph,g.fontSize).transformed(transform);
            if (g.textMode==0 || g.textMode==2 || g.textMode==4 || g.textMode==6) doFill(*d,path,false);
            if (g.textMode==1 || g.textMode==2 || g.textMode==5 || g.textMode==6) doStroke(*d,path);
            if (g.textMode>=4 && g.textMode<=7) {
                clipPath.subpaths.insert(clipPath.subpaths.end(),path.subpaths.begin(),path.subpaths.end());
                clipPath.closed.insert(clipPath.closed.end(),path.closed.begin(),path.closed.end());
            }
        }
        advance += g.fontFace->advance(glyph,g.fontSize) + g.charSpacing;
    }
    if (g.textMode>=4 && g.textMode<=7) g.clip = G::intersectClip(g.clip,clipPath,false);
    const auto delta = g.textMatrix.applyVector({advance,0});
    d->textPos = {origin.x+delta.x,origin.y+delta.y};
}
void ctx_showGlyphsAt(Ctx& x, id c, float px, float py, GuestPtr glyphs, uint32_t count) {
    if (auto* d = cx(x,c)) { d->textPos = {px,py}; ctx_showGlyphs(x,c,glyphs,count); }
}
// The host's outlines for a system font name (cached), so that a game reading the font's 'cmap'
// and drawing with CGContextShowGlyphs gets glyphs. Army of Darkness Defense draws its HUD text
// that way; without outlines its panels stayed empty.
struct FaceCache { std::mutex mu; std::map<std::string, std::shared_ptr<G::TrueTypeFont>> faces; };
FaceCache& faceCache() { static FaceCache c; return c; }
std::shared_ptr<G::TrueTypeFont> systemFace(Ctx& x, const std::string& name) {
    auto& fc = faceCache();
    auto& cache = fc.faces;
    std::lock_guard<std::mutex> lk(fc.mu);
    auto it = cache.find(name);
    if (it != cache.end()) return it->second;
    G::FontDesc f;
    f.name = name;
    f.size = 12;
    auto face = G::TrueTypeFont::load(G::textBackend().fontFile(f));
    if (face) x.proc.logf(LogLevel::Info, "Font \"%s\": drawing glyphs with the host's %s", name.c_str(), face->name().c_str());
    cache[name] = face;
    return face;
}
uint32_t font_createWithName(Ctx& x, id name) {
    auto h = std::make_unique<FontData>();
    h->name = name ? Foundation::utf8(x, name) : "Helvetica";
    h->face = systemFace(x, h->name);
    return newObject(x, S(x).font, std::move(h));
}
uint32_t font_createWithProvider(Ctx& x, id provider) {
    auto* data = hd<ProviderData>(x, provider);
    if (!data) return 0;
    auto face = G::TrueTypeFont::load(data->contents(x));
    if (!face) return 0;
    auto h = std::make_unique<FontData>();
    h->name = face->name();
    h->face = std::move(face);
    return newObject(x, S(x).font, std::move(h));
}
// CTFontManagerRegisterFontsForURL: a font file the app ships becomes reachable by its PostScript
// and family names (CTFontCreateWithName, CGFontCreateWithFontName). Unregistering forgets both.
bool fm_register(Ctx& x, id url, uint32_t, GuestPtr error) {
    if (error) x.mem.write<uint32_t>(error, 0);
    std::ifstream in(Foundation::urlFilePath(x, url), std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    auto face = bytes.empty() ? nullptr : G::TrueTypeFont::load(std::move(bytes));
    if (!face) return false;
    auto& fc = faceCache();
    std::lock_guard<std::mutex> lk(fc.mu);
    fc.faces[face->name()] = face;
    fc.faces[face->name(true)] = face;
    return true;
}
bool fm_unregister(Ctx& x, id url, uint32_t, GuestPtr error) {
    if (error) x.mem.write<uint32_t>(error, 0);
    std::ifstream in(Foundation::urlFilePath(x, url), std::ios::binary);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    auto face = bytes.empty() ? nullptr : G::TrueTypeFont::load(std::move(bytes));
    if (!face) return false;
    auto& fc = faceCache();
    std::lock_guard<std::mutex> lk(fc.mu);
    fc.faces.erase(face->name());
    fc.faces.erase(face->name(true));
    return true;
}
uint32_t font_copyName(Ctx& x, id f) { FontData* d = hd<FontData>(x, f); return Foundation::makeString(x, d ? d->name : "Helvetica", true); }
uint32_t font_copyTableForTag(Ctx& x, id font, uint32_t tag) {
    auto* f = hd<FontData>(x, font);
    if (!f || !f->face) return 0;
    auto bytes = f->face->table(tag);
    if (bytes.empty()) return 0;
    return Foundation::makeData(x, bytes.data(), uint32_t(bytes.size()), true);
}
uint32_t font_copyTableTags(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    if (!f || !f->face) return 0;
    auto tags = f->face->tableTags();
    std::vector<id> objs;
    objs.reserve(tags.size());
    for (uint32_t t : tags) objs.push_back(Foundation::makeNumberInt(x, int64_t(t), true));
    return Foundation::makeArray(x, objs, true);
}
int32_t font_getUnitsPerEm(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    return f && f->face ? f->face->unitsPerEm() : 1000;
}
int32_t font_getAscent(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    return f && f->face ? f->face->ascentUnits() : 800;
}
int32_t font_getDescent(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    return f && f->face ? f->face->descentUnits() : -200;
}
int32_t font_getLeading(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    return f && f->face ? f->face->leadingUnits() : 0;
}
int32_t font_getCapHeight(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    return f && f->face ? f->face->capHeight() : 700;
}
int32_t font_getXHeight(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    return f && f->face ? f->face->xHeight() : 500;
}
void font_getFontBBox(Ctx& x, GuestPtr ret, id font) {
    auto* f = hd<FontData>(x, font);
    G::Rect b = f && f->face ? f->face->fontBBox() : G::Rect{0, -200, 1000, 1000};
    writeStruct(x, ret, fromG(b));
}
uint32_t font_getNumberOfGlyphs(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    return f && f->face ? uint32_t(f->face->glyphCount()) : 0;
}
uint16_t font_getGlyphWithName(Ctx& x, id font, id name) {
    auto* f = hd<FontData>(x, font);
    if (!f || !f->face || !name) return 0;
    std::string s = Foundation::utf8(x, name);
    if (s.empty()) return 0;
    return uint16_t(f->face->glyph(uint32_t(uint8_t(s[0]))));
}
bool font_getGlyphBBoxes(Ctx& x, id font, GuestPtr glyphs, uint32_t count, GuestPtr bboxes) {
    auto* f = hd<FontData>(x, font);
    if (!f || !f->face || !glyphs || !bboxes) return false;
    for (uint32_t i = 0; i < count; ++i) {
        uint16_t g = x.mem.read<uint16_t>(glyphs + i * 2);
        G::Rect box;
        f->face->glyphBBox(int(g), box);
        writeStruct(x, bboxes + i * sizeof(CGRect), fromG(box));
    }
    return true;
}
bool font_getGlyphAdvances(Ctx& x, id font, GuestPtr glyphs, uint32_t count, GuestPtr advances) {
    auto* f = hd<FontData>(x, font);
    if (!f || !f->face || !glyphs || !advances) return false;
    for (uint32_t i = 0; i < count; ++i) {
        uint16_t g = x.mem.read<uint16_t>(glyphs + i * 2);
        int adv = 0;
        f->face->glyphAdvance(int(g), adv);
        x.mem.write<int32_t>(advances + i * 4, adv);
    }
    return true;
}

uint32_t ct_createGraphics(Ctx& x, id font, float size, GuestPtr matrix, id) {
    auto* f = hd<FontData>(x, font);
    if (!f || !std::isfinite(size) || size < 0) return 0;
    auto h = std::make_unique<FontData>(*f);
    h->size = size ? size : 12;
    if (matrix) h->matrix = toG(readStruct<CGAffineTransform>(x, matrix));
    return newObject(x, S(x).ctfont, std::move(h));
}
uint32_t ct_createName(Ctx& x, id name, float size, GuestPtr matrix) {
    const id cg = font_createWithName(x, name);
    const id ct = ct_createGraphics(x, cg, size, matrix, 0);
    rt(x).release(x.cpu, cg);
    return ct;
}
// Applies a CTFontDescriptor attribute dictionary. The name, family and symbolic bold/italic traits are
// modelled (family plus traits picks a PostScript-style "<Family>-Bold" name, which is how the system fonts
// the text backend knows are named); any other key is reported as missing rather than silently dropped.
void applyDescriptorAttributes(Ctx& x, FontData& h, id attrs) {
    if (!attrs) return;
    std::string name, family;
    uint32_t traits = 0;
    bool hasTraits = false;
    for (auto [key, value] : Foundation::dictEntries(x, attrs)) {
        const std::string k = Foundation::utf8(x, key);
        if (k == "kCTFontNameAttribute") name = Foundation::utf8(x, value);
        else if (k == "kCTFontFamilyNameAttribute") family = Foundation::utf8(x, value);
        else if (k == "kCTFontTraitsAttribute") {
            for (auto [tk, tv] : Foundation::dictEntries(x, value)) {
                if (Foundation::utf8(x, tk) == "kCTFontSymbolicTrait" && Foundation::isNumber(x, tv)) {
                    traits = uint32_t(Foundation::numberInt(x, tv)); hasTraits = true;
                }
                else x.proc.reportMissing("CTFontDescriptor trait " + Foundation::utf8(x, tk));
            }
        }
        else if (k == "kCTFontSizeAttribute" && Foundation::isNumber(x, value)) h.size = float(Foundation::numberDouble(x, value));
        else x.proc.reportMissing("CTFontDescriptor attribute " + k);
    }
    if (name.empty() && !family.empty()) {
        name = family;
        const bool bold = hasTraits && (traits & 2u), italic = hasTraits && (traits & 1u);
        if (bold || italic) name += std::string("-") + (bold ? "Bold" : "") + (italic ? "Italic" : "");
    }
    if (!name.empty()) {
        if (name != h.name) h.face.reset();   // a custom face belongs to the old name; render the new one by name
        h.name = name;
    }
}
uint32_t ct_descriptorCopyWithAttributes(Ctx& x, id desc, id attrs) {
    auto* f = hd<FontData>(x, desc);
    if (!f) return 0;
    auto h = std::make_unique<FontData>(*f);
    applyDescriptorAttributes(x, *h, attrs);
    return newObject(x, S(x).descriptor, std::move(h));
}
uint32_t ct_descriptorWithAttributes(Ctx& x, id attrs) {
    auto h = std::make_unique<FontData>();
    h->name = "Helvetica";   // same default as CGFontCreateWithFontName(nil)
    applyDescriptorAttributes(x, *h, attrs);
    return newObject(x, S(x).descriptor, std::move(h));
}
// The text backend resolves any name to a usable face, so the descriptor itself is the best match; the
// mandatory-attribute set only narrows which of several candidates is returned on Apple.
uint32_t ct_matchingDescriptor(Ctx& x, id desc, id /*mandatory*/) {
    auto* f = hd<FontData>(x, desc);
    return f ? newObject(x, S(x).descriptor, std::make_unique<FontData>(*f)) : 0;
}
uint32_t ct_descriptorCopyAttribute(Ctx& x, id desc, id attr) {
    auto* f = hd<FontData>(x, desc);
    if (!f || !attr) return 0;
    const std::string k = Foundation::utf8(x, attr);
    if (k == "kCTFontNameAttribute" || k == "kCTFontDisplayNameAttribute")
        return Foundation::makeString(x, f->face ? f->face->name(false) : f->name, true);
    if (k == "kCTFontFamilyNameAttribute") {
        if (f->face) return Foundation::makeString(x, f->face->name(true), true);
        return Foundation::makeString(x, f->name.substr(0, f->name.find('-')), true);
    }
    if (k == "kCTFontSizeAttribute") return Foundation::makeNumberDouble(x, f->size, true);
    x.proc.reportMissing("CTFontDescriptorCopyAttribute " + k);
    return 0;
}
uint32_t ct_copyDescriptor(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    return f ? newObject(x, S(x).descriptor, std::make_unique<FontData>(*f)) : 0;
}
uint32_t ct_createDescriptor(Ctx& x, id desc, float size, GuestPtr matrix) {
    auto* f = hd<FontData>(x, desc);
    return f ? ct_createGraphics(x, desc, size ? size : f->size, matrix, 0) : 0;
}
uint32_t ct_family(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    return f ? Foundation::makeString(x, f->face ? f->face->name(true) : f->name, true) : 0;
}
uint32_t ct_postScriptName(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    return f ? Foundation::makeString(x, f->face ? f->face->name() : f->name, true) : 0;
}
uint32_t ct_traits(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    return !f ? 0 : f->face ? f->face->traits() :
        (f->name.find("Bold") != std::string::npos ? 2u : 0u) | (f->name.find("Italic") != std::string::npos ? 1u : 0u);
}
float ct_underline(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    if (f && f->face) return f->face->underlineThickness(f->size);
    x.proc.reportMissing("CTFontGetUnderlineThickness system font metrics"); return 0;
}
template<int Metric> float ct_metric(Ctx& x, id font) {
    auto* f = hd<FontData>(x, font);
    if (!f) return 0;
    if (f->face) return Metric == 0 ? f->face->ascent(f->size) : Metric == 1 ? f->face->descent(f->size) : f->face->leading(f->size);
    const auto m = G::textBackend().measure("M", {f->name, f->size});
    return Metric == 0 ? m.ascent : Metric == 1 ? m.descent : m.lineHeight - m.ascent - m.descent;
}
// iPhoto's -[BLTextView setFont:] passes a UIFont here (UIFont and CTFont are bridged on iOS),
// so an object that is not a CTFont answers its own pointSize.
float ct_size(Ctx& x, id font) {
    if (auto* f = hd<FontData>(x, font)) return f->size;
    if (font && rt(x).respondsTo(font, rt(x).sel("pointSize"))) { const uint32_t b = uint32_t(rt(x).send(x.cpu, font, "pointSize")); float v; std::memcpy(&v, &b, 4); return v; }
    return 0;
}
// CTFontCreateCopyWithAttributes(font, size, matrix, descriptor): size 0 keeps the size; the
// descriptor's font (name/face) replaces the original's when it names one. A bridged UIFont is
// first turned into the CTFont of the same name and point size.
uint32_t ct_copyWithAttributes(Ctx& x, id font, float size, GuestPtr matrix, id desc) {
    auto* f = hd<FontData>(x, font);
    uint32_t temp = 0;
    if (!f && font && rt(x).respondsTo(font, rt(x).sel("fontName"))) {
        temp = ct_createName(x, id(rt(x).send(x.cpu, font, "fontName")), ct_size(x, font), 0);
        f = hd<FontData>(x, temp);
    }
    if (!f || !std::isfinite(size) || size < 0) { if (temp) rt(x).release(x.cpu, temp); return 0; }
    auto h = std::make_unique<FontData>(*f);
    if (temp) rt(x).release(x.cpu, temp);
    if (size) h->size = size;
    if (matrix) h->matrix = toG(readStruct<CGAffineTransform>(x, matrix));
    if (auto* d = hd<FontData>(x, desc); d && (d->face || !d->name.empty())) { h->name = d->name; h->face = d->face; }
    return newObject(x, S(x).ctfont, std::move(h));
}
bool ct_characters(Ctx& x, id font, GuestPtr chars, GuestPtr glyphs, int32_t count) {
    auto* f = hd<FontData>(x, font);
    if (!f || !f->face) { x.proc.reportMissing("CTFontGetGlyphsForCharacters system font mapping"); return false; }
    bool all = true;
    for (int32_t i = 0; i < count; ++i) {
        const int g = f->face->glyph(x.mem.read<uint16_t>(chars + uint32_t(i)*2));
        x.mem.write<uint16_t>(glyphs + uint32_t(i)*2, uint16_t(g)); all &= g != 0;
    }
    return all;
}
double ct_advances(Ctx& x, id font, uint32_t orientation, GuestPtr glyphs, GuestPtr advances, int32_t count) {
    auto* f = hd<FontData>(x, font);
    if (!f || !f->face || orientation == 2) { x.proc.reportMissing("CTFontGetAdvancesForGlyphs unsupported font/orientation"); return 0; }
    double total = 0;
    for (int32_t i = 0; i < count; ++i) {
        const float a = f->face->advance(x.mem.read<uint16_t>(glyphs + uint32_t(i)*2), f->size);
        const auto v = f->matrix.applyVector({a, 0});
        if (advances) writeStruct(x, advances + uint32_t(i)*8, CGSize{v.x, v.y});
        total += v.x;
    }
    return total;
}
void ct_bounds(Ctx& x, GuestPtr ret, id font, uint32_t orientation, GuestPtr glyphs, GuestPtr rects, int32_t count) {
    auto* f = hd<FontData>(x, font);
    G::Rect total{};
    if (!f || !f->face || orientation == 2) x.proc.reportMissing("CTFontGetBoundingRectsForGlyphs unsupported font/orientation");
    else for (int32_t i = 0; i < count; ++i) {
        const auto b = f->matrix.applyRect(f->face->bounds(x.mem.read<uint16_t>(glyphs + uint32_t(i)*2), f->size));
        if (rects) writeStruct(x, rects + uint32_t(i)*16, fromG(b));
        total = i == 0 ? b : total.unite(b);
    }
    writeStruct(x, ret, fromG(total));
}
void ct_draw(Ctx& x, id font, GuestPtr glyphs, GuestPtr positions, uint32_t count, id ctx) {
    auto* f = hd<FontData>(x, font);
    auto* d = cx(x, ctx);
    if (!f || !d) return;
    if (!f->face) { x.proc.reportMissing("CTFontDrawGlyphs system font outlines"); return; }
    const auto& g = d->gs();
    for (uint32_t i = 0; i < count; ++i) {
        auto p = readStruct<CGPoint>(x, positions + i*8);
        if (!d->allowsFontSubpixelPositioning || !g.subpixelPositionFonts) { p.x = std::round(p.x); p.y = std::round(p.y); }
        else if (d->allowsFontSubpixelQuantization && g.subpixelQuantizeFonts) { p.x = std::round(p.x*4)/4; p.y = std::round(p.y*4)/4; }
        const auto transform = f->matrix.then(g.textMatrix).then(G::Affine::translate(p.x, p.y)).then(g.ctm);
        const auto path = f->face->outline(x.mem.read<uint16_t>(glyphs + i*2), f->size).transformed(transform);
        if (g.textMode == 0 || g.textMode == 2) G::fillPath(d->surface, path, false, g.fill, g.clip, g.blend, g.alpha);
        else if (g.textMode != 3) x.proc.reportMissing("CTFontDrawGlyphs text drawing mode");
    }
}
void ctx_allowsFontPosition(Ctx& x, id c, bool b) { if (auto* d = cx(x, c)) d->allowsFontSubpixelPositioning = b; }
void ctx_allowsFontQuantize(Ctx& x, id c, bool b) { if (auto* d = cx(x, c)) d->allowsFontSubpixelQuantization = b; }
void ctx_fontPosition(Ctx& x, id c, bool b) { if (auto* d = cx(x, c)) d->gs().subpixelPositionFonts = b; }
void ctx_fontQuantize(Ctx& x, id c, bool b) { if (auto* d = cx(x, c)) d->gs().subpixelQuantizeFonts = b; }

// Uniform-attribute, horizontal TrueType text. Complex-script shaping and
// multi-run attributed strings remain explicit gaps rather than fake glyphs.
struct TextRange { int32_t location, length; static constexpr bool kGuestStruct = true; };
struct TextData : ObjC::HostObject {
    std::u16string string;
    id attributes = 0, runArray = 0;
    int32_t start = 0;
    std::vector<uint16_t> glyphs;
    std::vector<G::Point> positions;
    std::vector<float> advances;
    float width = 0, ascent = 0, descent = 0, leading = 0;
};
void text_dealloc(Ctx& x, id self, SEL) {
    if (auto* d = hd<TextData>(x, self)) {
        const id a = d->attributes, runs = d->runArray; d->attributes = d->runArray = 0;
        if (runs) rt(x).release(x.cpu, runs);
        if (a) rt(x).release(x.cpu, a);
    }
    rt(x).disposeInstance(x.cpu, self);
}
id text_font(Ctx& x, const TextData& d) {
    for (auto [key, value] : Foundation::dictEntries(x, d.attributes))
        if (const std::string k = Foundation::utf8(x, key); k == "NSFont" || k == "kCTFontAttributeName") return value;
    return 0;
}
uint32_t attributed_create(Ctx& x, uint32_t, id string, id attributes) {
    if (!string) return 0;
    auto h = std::make_unique<TextData>();
    h->string = Foundation::stringValue(x, string);
    h->attributes = attributes ? Foundation::makeDict(x, Foundation::dictEntries(x, attributes), true) : 0;
    return newObject(x, S(x).text, std::move(h));
}
uint32_t text_retain(Ctx& x, id text) { return hd<TextData>(x, text) ? rt(x).retain(x.cpu, text) : 0; }
uint32_t text_line(Ctx& x, id text, TextRange range) {
    auto* src = hd<TextData>(x, text);
    if (!src) return 0;
    const int32_t length = range.length ? range.length : int32_t(src->string.size()) - range.location;
    if (range.location < 0 || length < 0 || uint64_t(range.location) + length > src->string.size())
        throw std::out_of_range("CoreText line range outside attributed string");
    auto* font = hd<FontData>(x, text_font(x, *src));
    if (!font || !font->face) { x.proc.reportMissing("CoreText layout requires a custom TrueType font"); return 0; }
    auto h = std::make_unique<TextData>();
    h->start = range.location;
    h->string = src->string.substr(size_t(range.location), size_t(length));
    h->attributes = src->attributes ? rt(x).retain(x.cpu, src->attributes) : 0;
    h->ascent = font->face->ascent(font->size); h->descent = font->face->descent(font->size); h->leading = font->face->leading(font->size);
    for (char16_t ch : h->string) {
        if ((ch >= 0x590 && ch <= 0xDFF) || (ch >= 0xD800 && ch <= 0xDFFF)) {
            x.proc.reportMissing("CoreText complex-script/surrogate shaping");
            if (h->attributes) rt(x).release(x.cpu, h->attributes);
            return 0;
        }
        const int glyph = font->face->glyph(ch);
        const float advance = (ch == '\n' || ch == '\r') ? 0 : font->face->advance(glyph, font->size);
        h->glyphs.push_back(uint16_t(glyph)); h->positions.push_back({h->width, 0}); h->advances.push_back(advance); h->width += advance;
    }
    return newObject(x, S(x).text, std::move(h));
}
uint32_t text_wholeLine(Ctx& x, id text) { return text_line(x, text, {0,0}); }
int32_t text_break(Ctx& x, id text, int32_t start, double width) {
    auto* d = hd<TextData>(x, text);
    if (!d || start < 0 || size_t(start) >= d->string.size()) return 0;
    auto* f = hd<FontData>(x, text_font(x, *d));
    if (!f || !f->face) { x.proc.reportMissing("CoreText line breaking requires custom TrueType font"); return 0; }
    double used = 0; int32_t lastSpace = -1, i = start;
    for (; size_t(i) < d->string.size(); ++i) {
        const auto ch = d->string[size_t(i)];
        if (ch == '\n' || ch == '\r') return i - start + 1;
        const float a = f->face->advance(f->face->glyph(ch), f->size);
        if (used + a > width) break;
        used += a;
        if (ch == ' ' || ch == '\t') lastSpace = i;
    }
    if (size_t(i) == d->string.size()) return i - start;
    return lastSpace >= start ? lastSpace - start + 1 : std::max(i - start, 1);
}
// CGFloat is a 32-bit float for this guest, returned in r0; a double would put its low word in r0.
float text_offset(Ctx& x, id text, int32_t charIndex, GuestPtr secondaryOffset) {
    // GuestArena::write does not check guest permissions: only write through a pointer whose four bytes are writable.
    const bool writable = secondaryOffset && uint64_t(secondaryOffset) + 4 <= 0x100000000ull &&
        (x.mem.protAt(secondaryOffset) & Memory::kProtWrite) && (x.mem.protAt(secondaryOffset + 3) & Memory::kProtWrite);
    if (writable) x.mem.write<float>(secondaryOffset, 0.0f);
    auto* d = hd<TextData>(x, text);
    if (!d || charIndex < d->start) return 0.0f;
    int32_t localIndex = charIndex - d->start;
    if (localIndex > int32_t(d->string.size())) localIndex = int32_t(d->string.size());
    float offset = 0.0f;
    for (int32_t i = 0; i < localIndex && size_t(i) < d->advances.size(); ++i) {
        offset += d->advances[i];
    }
    if (writable) x.mem.write<float>(secondaryOffset, offset);
    return offset;
}
void text_range(Ctx& x, GuestPtr ret, id text) {
    auto* d = hd<TextData>(x, text);
    writeStruct(x, ret, TextRange{d ? d->start : 0, d ? int32_t(d->string.size()) : 0});
}
double text_bounds(Ctx& x, id text, GuestPtr ascent, GuestPtr descent, GuestPtr leading) {
    auto* d = hd<TextData>(x, text);
    if (ascent) x.mem.write<float>(ascent, d ? d->ascent : 0);
    if (descent) x.mem.write<float>(descent, d ? d->descent : 0);
    if (leading) x.mem.write<float>(leading, d ? d->leading : 0);
    return d ? d->width : 0;
}
uint32_t text_runs(Ctx& x, id text) {
    auto* d = hd<TextData>(x, text);
    if (!d) return 0;
    if (!d->runArray) {
        auto h = std::make_unique<TextData>(*d);
        if (h->attributes) rt(x).retain(x.cpu, h->attributes);
        h->runArray = 0;
        const id run = newObject(x, S(x).text, std::move(h));
        d->runArray = Foundation::makeArray(x, {run}, true);
        rt(x).release(x.cpu, run);
    }
    return d->runArray; // Get API: borrowed, owned by the line; no self-retain cycle.
}
int32_t run_count(Ctx& x, id run) { auto* d = hd<TextData>(x, run); return d ? int32_t(d->glyphs.size()) : 0; }
uint32_t run_attrs(Ctx& x, id run) { auto* d = hd<TextData>(x, run); return d ? d->attributes : 0; }
template<int What> void run_copy(Ctx& x, id run, TextRange range, GuestPtr out) {
    auto* d = hd<TextData>(x, run);
    if (!d) return;
    const int32_t n = range.length ? range.length : int32_t(d->glyphs.size()) - range.location;
    if (range.location < 0 || n < 0 || uint64_t(range.location) + n > d->glyphs.size()) throw std::out_of_range("CTRun range outside glyphs");
    for (int32_t i = 0; i < n; ++i) {
        const auto j = size_t(range.location + i);
        if constexpr (What == 0) x.mem.write<uint16_t>(out + uint32_t(i)*2, d->glyphs[j]);
        if constexpr (What == 1) writeStruct(x, out + uint32_t(i)*8, fromG(d->positions[j]));
        if constexpr (What == 2) writeStruct(x, out + uint32_t(i)*8, CGSize{d->advances[j],0});
        if constexpr (What == 3) x.mem.write<int32_t>(out + uint32_t(i)*4, d->start + int32_t(j));
    }
}
uint32_t run_status(Ctx&, id) { return 0; } // These runs are horizontal, monotonic, identity matrix.
double run_bounds(Ctx& x, id run, TextRange range, GuestPtr ascent, GuestPtr descent, GuestPtr leading) {
    auto* d = hd<TextData>(x, run);
    text_bounds(x, run, ascent, descent, leading);
    if (!d) return 0;
    const int32_t n = range.length ? range.length : int32_t(d->advances.size()) - range.location;
    if (range.location < 0 || n < 0 || uint64_t(range.location)+n > d->advances.size()) throw std::out_of_range("CTRun bounds range");
    double width = 0;
    for (int32_t i=0; i<n; ++i) width += d->advances[size_t(range.location+i)];
    return width;
}
void text_draw(Ctx& x, id text, id ctx) {
    auto* d = hd<TextData>(x, text); auto* c = cx(x, ctx);
    if (!d || !c || d->glyphs.empty()) return;
    const uint32_t glyphs = x.proc.heap().alloc(uint32_t(d->glyphs.size())*2);
    const uint32_t positions = x.proc.heap().alloc(uint32_t(d->positions.size())*8);
    x.mem.copyIn(glyphs, d->glyphs.data(), d->glyphs.size()*2);
    for (size_t i=0; i<d->positions.size(); ++i) writeStruct(x, positions+uint32_t(i)*8, CGPoint{d->positions[i].x+c->textPos.x, d->positions[i].y+c->textPos.y});
    // CoreText draws in kCTForegroundColorAttributeName, black when it is absent, not in the
    // context's fill colour.
    G::Color color{0, 0, 0, 1};
    for (auto [key, value] : Foundation::dictEntries(x, d->attributes))
        if (Foundation::utf8(x, key) == "CTForegroundColor" && hd<ColorData>(x, value)) color = colorOf(x, value);
    const G::Color savedFill = c->gs().fill;
    c->gs().fill = color;
    ct_draw(x, text_font(x,*d), glyphs, positions, uint32_t(d->glyphs.size()), ctx);
    if (ContextData* again = cx(x, ctx)) again->gs().fill = savedFill;
    x.proc.heap().free(glyphs); x.proc.heap().free(positions);
}
int32_t text_glyphCount(Ctx& x, id line) { auto* d = hd<TextData>(x, line); return d ? int32_t(d->glyphs.size()) : 0; }
void text_imageBounds(Ctx& x, GuestPtr ret, id line, id) {
    auto* d = hd<TextData>(x, line);
    writeStruct(x, ret, d ? CGRect{{0, -d->descent}, {d->width, d->ascent + d->descent}} : CGRect{});
}
int32_t text_indexForPosition(Ctx& x, id line, CGPoint pt) {
    auto* d = hd<TextData>(x, line);
    if (!d) return -1;   // kCFNotFound
    float used = 0;
    for (size_t i = 0; i < d->advances.size(); ++i) {
        if (pt.x < used + d->advances[i] / 2) return d->start + int32_t(i);
        used += d->advances[i];
    }
    return d->start + int32_t(d->string.size());
}
double text_trailingWhitespace(Ctx& x, id line) {
    auto* d = hd<TextData>(x, line);
    if (!d) return 0;
    double w = 0;
    for (size_t i = d->string.size(); i-- > 0;) {
        const char16_t ch = d->string[i];
        if (ch != ' ' && ch != '\t' && ch != '\n' && ch != '\r') break;
        w += d->advances[i];
    }
    return w;
}
uint32_t run_indicesPtr(Ctx&, id) { return 0; }   // allowed by the API: callers then use CTRunGetStringIndices

// ---- CTFramesetter / CTFrame: lines broken to the path's bounding-box width and stacked from the top
// edge until the next line would not fit. Origins are relative to the box, y up, as in CoreText.
struct FrameData : ObjC::HostObject {
    id lines = 0, path = 0;            // retained
    std::vector<G::Point> origins;
    G::Rect box;
    TextRange range{0, 0}, visible{0, 0};
};
void frame_dealloc(Ctx& x, id self, SEL) {
    if (auto* d = hd<FrameData>(x, self)) {
        if (d->lines) rt(x).release(x.cpu, d->lines);
        if (d->path) rt(x).release(x.cpu, d->path);
        d->lines = d->path = 0;
    }
    rt(x).disposeInstance(x.cpu, self);
}
struct LaidOut { std::vector<id> lines; std::vector<G::Point> origins; int32_t end = 0; float width = 0, height = 0; };
// Lays out [start, start+length) for a box of width w and height h; lines are new (+1) objects.
LaidOut layoutText(Ctx& x, id text, int32_t start, int32_t length, float w, float h) {
    LaidOut out;
    auto* src = hd<TextData>(x, text);
    if (!src) return out;
    const int32_t end = length > 0 ? std::min<int32_t>(start + length, int32_t(src->string.size())) : int32_t(src->string.size());
    float top = 0;   // distance used from the top edge
    int32_t pos = start;
    while (pos < end) {
        int32_t n = text_break(x, text, pos, w);
        if (n <= 0) break;
        n = std::min(n, end - pos);
        const id line = id(text_line(x, text, {pos, n}));
        if (!line) break;
        auto* ld = hd<TextData>(x, line);
        const float lineHeight = ld->ascent + ld->descent;
        if (!out.lines.empty() && top + lineHeight > h) { rt(x).release(x.cpu, line); break; }
        out.lines.push_back(line);
        out.origins.push_back({0, h - top - ld->ascent});
        // Trailing spaces and newlines do not widen the box.
        float visibleWidth = ld->width;
        for (size_t i = ld->string.size(); i-- > 0;) {
            const char16_t ch = ld->string[i];
            if (ch != ' ' && ch != '\t' && ch != '\n' && ch != '\r') break;
            visibleWidth -= ld->advances[i];
        }
        out.width = std::max(out.width, visibleWidth);
        top += lineHeight + ld->leading;
        out.height = top - ld->leading;
        pos += n;
    }
    out.end = pos;
    return out;
}
uint32_t fs_createFrame(Ctx& x, id fs, TextRange range, id path, id) {
    auto* src = hd<TextData>(x, fs);
    G::Path* gp = pathOf(x, path);
    if (!src || !gp) return 0;
    const G::Rect box = gp->bounds();
    const int32_t start = std::max(range.location, 0);
    LaidOut l = layoutText(x, fs, start, range.length, box.w, box.h);
    auto h = std::make_unique<FrameData>();
    h->lines = Foundation::makeArray(x, l.lines, true);
    for (id line : l.lines) rt(x).release(x.cpu, line);
    h->path = rt(x).retain(x.cpu, path);
    h->origins = std::move(l.origins);
    h->box = box;
    h->range = {start, range.length > 0 ? range.length : int32_t(src->string.size()) - start};
    h->visible = {start, l.end - start};
    return newObject(x, S(x).frame, std::move(h));
}
void fs_suggestSize(Ctx& x, GuestPtr ret, id fs, TextRange range, id, CGSize constraints, GuestPtr fitRange) {
    const float w = constraints.width > 0 ? constraints.width : 3.0e38f, h = constraints.height > 0 ? constraints.height : 3.0e38f;
    const int32_t start = std::max(range.location, 0);
    LaidOut l = layoutText(x, fs, start, range.length, w, h);
    for (id line : l.lines) rt(x).release(x.cpu, line);
    if (fitRange) writeStruct(x, fitRange, TextRange{start, l.end - start});
    writeStruct(x, ret, CGSize{std::ceil(l.width), std::ceil(l.height)});
}
uint32_t frame_lines(Ctx& x, id f) { auto* d = hd<FrameData>(x, f); return d ? d->lines : 0; }
uint32_t frame_path(Ctx& x, id f) { auto* d = hd<FrameData>(x, f); return d ? d->path : 0; }
void frame_range(Ctx& x, GuestPtr ret, id f) { auto* d = hd<FrameData>(x, f); writeStruct(x, ret, d ? d->range : TextRange{0, 0}); }
void frame_visible(Ctx& x, GuestPtr ret, id f) { auto* d = hd<FrameData>(x, f); writeStruct(x, ret, d ? d->visible : TextRange{0, 0}); }
void frame_origins(Ctx& x, id f, TextRange range, GuestPtr out) {
    auto* d = hd<FrameData>(x, f);
    if (!d || !out) return;
    const int32_t n = range.length ? range.length : int32_t(d->origins.size()) - range.location;
    if (range.location < 0 || n < 0 || uint64_t(range.location) + n > d->origins.size()) throw std::out_of_range("CTFrame line origin range");
    for (int32_t i = 0; i < n; ++i) writeStruct(x, out + uint32_t(i) * 8, fromG(d->origins[size_t(range.location + i)]));
}
void frame_draw(Ctx& x, id f, id ctx) {
    auto* d = hd<FrameData>(x, f);
    ContextData* c = cx(x, ctx);
    if (!d || !c) return;
    const auto saved = c->textPos;
    const std::vector<id> lines = Foundation::arrayItems(x, d->lines);
    for (size_t i = 0; i < lines.size() && i < d->origins.size(); ++i) {
        if (ContextData* cc = cx(x, ctx)) cc->textPos = {d->box.x + d->origins[i].x, d->box.y + d->origins[i].y};
        text_draw(x, lines[i], ctx);
    }
    if (ContextData* cc = cx(x, ctx)) cc->textPos = saved;
}

// ---- CTParagraphStyle: the settings are kept as given and read back by specifier.
struct ParagraphData : ObjC::HostObject { std::map<uint32_t, std::vector<uint8_t>> values; };
uint32_t ps_create(Ctx& x, GuestPtr settings, uint32_t count) {
    auto h = std::make_unique<ParagraphData>();
    for (uint32_t i = 0; settings && i < count && i < 64; ++i) {
        const GuestPtr s = settings + i * 12;
        const uint32_t spec = x.mem.read<uint32_t>(s), size = x.mem.read<uint32_t>(s + 4), value = x.mem.read<uint32_t>(s + 8);
        if (!value || size > 256) continue;
        std::vector<uint8_t> bytes(size);
        x.mem.copyOut(bytes.data(), value, size);
        h->values[spec] = std::move(bytes);
    }
    return newObject(x, S(x).paragraph, std::move(h));
}
bool ps_value(Ctx& x, id style, uint32_t spec, uint32_t size, GuestPtr out) {
    auto* d = hd<ParagraphData>(x, style);
    if (!d || !out) return false;
    auto it = d->values.find(spec);
    if (it == d->values.end() || it->second.size() != size) return false;
    x.mem.copyIn(out, it->second.data(), size);
    return true;
}


// ---- bitmap context API
uint32_t bm_create(Ctx& x, GuestPtr data, uint32_t w, uint32_t h, uint32_t bpc, uint32_t bpr, id space, uint32_t info) {
    if (bpc != 8) { x.proc.logf(LogLevel::Warning, "CGBitmapContextCreate: %u bits per component isn't supported", bpc); return 0; }
    const uint32_t alpha = info & 0x1F;
    const bool alphaOnly = alpha == 7 && !space;
    const bool gray = space && spaceModel(x, space) == 0;
    if (gray && alpha != 0) { x.proc.log(LogLevel::Warning, "CGBitmapContextCreate: gray contexts with alpha aren't supported"); }
    const id c = createBitmapContext(x, data, int(w), int(h), bpr, info, gray, alphaOnly || (alpha == 7));
    if (ContextData* d = cx(x, c)) { d->colorSpace = space ? rt(x).retain(x.cpu, space) : 0; }
    return c;
}
uint32_t bm_createWithCallback(Ctx& x, GuestPtr data, uint32_t w, uint32_t h, uint32_t bpc, uint32_t bpr, id space, uint32_t info, uint32_t, uint32_t) {
    return bm_create(x, data, w, h, bpc, bpr, space, info);
}
uint32_t bm_data(Ctx& x, id c) { ContextData* d = cx(x, c); return d ? d->guestData : 0; }
uint32_t bm_width(Ctx& x, id c) { ContextData* d = cx(x, c); return d ? uint32_t(d->surface.width) : 0; }
uint32_t bm_height(Ctx& x, id c) { ContextData* d = cx(x, c); return d ? uint32_t(d->surface.height) : 0; }
uint32_t bm_bpr(Ctx& x, id c) { ContextData* d = cx(x, c); return d ? d->bytesPerRow : 0; }
uint32_t bm_bpc(Ctx& x, id c) { ContextData* d = cx(x, c); return d ? d->bitsPerComponent : 0; }
uint32_t bm_bpp(Ctx& x, id c) { ContextData* d = cx(x, c); return d ? d->bitsPerPixel : 0; }
uint32_t bm_info(Ctx& x, id c) { ContextData* d = cx(x, c); return d ? d->bitmapInfo : 0; }
uint32_t bm_alphaInfo(Ctx& x, id c) { return bm_info(x, c) & 0x1F; }
uint32_t bm_space(Ctx& x, id c) { ContextData* d = cx(x, c); return d && d->colorSpace ? d->colorSpace : cs_rgb(x); }
uint32_t bm_createImage(Ctx& x, id c) { ContextData* d = cx(x, c); return d ? newImage(x, G::snapshot(d->surface)) : 0; }

// ---- CGLayer: an offscreen context at the resolution of the context it was made for.
struct LayerData : ObjC::HostObject {
    id context = 0;
    float width = 0, height = 0;   // in user units
};
void layer_dealloc(Ctx& x, id self, SEL) {
    if (LayerData* l = hd<LayerData>(x, self)) { const id c = l->context; l->context = 0; if (c) rt(x).release(x.cpu, c); }
    rt(x).disposeInstance(x.cpu, self);
}
uint32_t layer_create(Ctx& x, id ctx, CGSize size, id) {
    ContextData* parent = cx(x, ctx);
    if (!parent || size.width <= 0 || size.height <= 0) return 0;
    const float scale = std::max(1.0f, parent->baseScale);
    const id c = createBitmapContext(x, 0, int(std::ceil(size.width * scale)), int(std::ceil(size.height * scale)), 0,
                                     1 /* kCGImageAlphaPremultipliedLast */, false, false);
    ContextData* d = cx(x, c);
    if (!d) return 0;
    d->gs().ctm = G::Affine::scale(scale, scale).then(d->gs().ctm);
    d->baseScale = scale;
    auto h = std::make_unique<LayerData>();
    h->context = c;
    h->width = size.width;
    h->height = size.height;
    return newObject(x, S(x).layer, std::move(h));
}
uint32_t layer_context(Ctx& x, id layer) { LayerData* l = hd<LayerData>(x, layer); return l ? l->context : 0; }
void layer_size(Ctx& x, GuestPtr ret, id layer) {
    LayerData* l = hd<LayerData>(x, layer);
    writeStruct(x, ret, CGSize{l ? l->width : 0, l ? l->height : 0});
}
void drawLayer(Ctx& x, id ctx, id layer, const G::Rect& r) {
    ContextData* d = cx(x, ctx);
    LayerData* l = hd<LayerData>(x, layer);
    ContextData* src = l ? cx(x, l->context) : nullptr;
    if (!d || !src) return;
    if (auto img = G::snapshot(src->surface)) drawImageUser(*d, *img, r, false, 1, d->gs().blend);
}
void ctx_drawLayerAtPoint(Ctx& x, id ctx, CGPoint p, id layer) {
    LayerData* l = hd<LayerData>(x, layer);
    if (l) drawLayer(x, ctx, layer, {p.x, p.y, l->width, l->height});
}
void ctx_drawLayerInRect(Ctx& x, id ctx, CGRect r, id layer) { drawLayer(x, ctx, layer, toG(r)); }
void ctx_noop(Ctx&, id) {}
void ctx_dealloc(Ctx& x, id self, SEL) {
    if (ContextData* d = cx(x, self)) { const id cs = d->colorSpace; d->colorSpace = 0; if (cs) rt(x).release(x.cpu, cs); }
    rt(x).disposeInstance(x.cpu, self);
}
void ctx_convertPointToDevice(Ctx& x, GuestPtr ret, id c, CGPoint p) {
    ContextData* d = cx(x, c);
    writeStruct(x, ret, d ? fromG(d->gs().ctm.then(baseCTM(*d).inverted()).apply(toG(p))) : p);
}
void ctx_convertPointToUser(Ctx& x, GuestPtr ret, id c, CGPoint p) {
    ContextData* d = cx(x, c);
    writeStruct(x, ret, d ? fromG(d->gs().ctm.then(baseCTM(*d).inverted()).inverted().apply(toG(p))) : p);
}
void ctx_convertRectToDevice(Ctx& x, GuestPtr ret, id c, CGRect r) {
    ContextData* d = cx(x, c);
    writeStruct(x, ret, d ? fromG(d->gs().ctm.then(baseCTM(*d).inverted()).applyRect(toG(r))) : r);
}

// UIBezierPath owns a CGPath snapshot and draws through the existing CGContext.
struct Bezier : ObjC::HostObject { id path=0; GState style; bool evenOdd=false; };
Bezier& bezier(Ctx& x,id self) { auto& b=rt(x).host<Bezier>(self); if(!b.path)b.path=newPath(x); return b; }
id bezier_make(Ctx& x,Class cls,SEL) { id result=rt(x).createInstance(cls);bezier(x,result);return Foundation::autoreleased(x,result); }
id bezier_rect(Ctx& x,Class cls,SEL,CGRect rect) { id result=bezier_make(x,cls,0);path_addRect(x,bezier(x,result).path,0,rect);return result; }
id bezier_oval(Ctx& x,Class cls,SEL,CGRect rect) { id result=bezier_make(x,cls,0);path_addEllipse(x,bezier(x,result).path,0,rect);return result; }
id bezier_round(Ctx& x,Class cls,SEL,CGRect rect,float radius) { id result=bezier_make(x,cls,0);path_addRounded(x,bezier(x,result).path,0,rect,radius,radius);return result; }
id bezier_round_corners(Ctx& x,Class cls,SEL,CGRect rect,uint32_t corners,CGSize radii) { id result=bezier_make(x,cls,0);pathOf(x,bezier(x,result).path)->addRoundedRect(toG(rect),radii.width,radii.height,corners);return result; }
id bezier_from_arc(Ctx& x,Class cls,SEL,CGPoint center,float radius,float start,float end,bool clockwise) { id result=bezier_make(x,cls,0);pathOf(x,bezier(x,result).path)->arc(toG(center),radius,start,end,!clockwise);return result; }
void bezier_set_path(Ctx& x,id self,SEL,id path) { id copy=path?path_copy(x,path):newPath(x); if(!copy)throw ObjC::ObjCError("invalid UIBezierPath CGPath");auto& b=bezier(x,self);rt(x).release(x.cpu,b.path);b.path=copy; }
id bezier_from_path(Ctx& x,Class cls,SEL,id path) { id result=bezier_make(x,cls,0);bezier_set_path(x,result,0,path);return result; }
id bezier_path(Ctx& x,id self,SEL) {return bezier(x,self).path;}
void bezier_free(Ctx& x,id self,SEL) {if(auto* b=rt(x).hostIf<Bezier>(self);b&&b->path)rt(x).release(x.cpu,b->path);rt(x).disposeInstance(x.cpu,self);}
void bezier_move(Ctx& x,id self,SEL,CGPoint p) {path_moveTo(x,bezier(x,self).path,0,p.x,p.y);}
void bezier_line(Ctx& x,id self,SEL,CGPoint p) {path_lineTo(x,bezier(x,self).path,0,p.x,p.y);}
void bezier_quad(Ctx& x,id self,SEL,CGPoint p,CGPoint c) {path_quadTo(x,bezier(x,self).path,0,c.x,c.y,p.x,p.y);}
void bezier_curve(Ctx& x,id self,SEL,CGPoint p,CGPoint c1,CGPoint c2) {path_curveTo(x,bezier(x,self).path,0,c1.x,c1.y,c2.x,c2.y,p.x,p.y);}
// UIKit's y axis points down, so its clockwise is CoreGraphics' counterclockwise.
void bezier_arc(Ctx& x,id self,SEL,CGPoint center,float radius,float start,float end,bool clockwise) {pathOf(x,bezier(x,self).path)->arc(toG(center),radius,start,end,!clockwise);}
void bezier_close(Ctx& x,id self,SEL) {path_close(x,bezier(x,self).path);}
void bezier_clear(Ctx& x,id self,SEL) {*pathOf(x,bezier(x,self).path)=G::Path{};}
void bezier_append(Ctx& x,id self,SEL,id other) {path_addPath(x,bezier(x,self).path,0,bezier(x,other).path);}
void bezier_transform(Ctx& x,id self,SEL,CGAffineTransform t) {auto* path=pathOf(x,bezier(x,self).path);*path=path->transformed(toG(t));}
bool bezier_empty(Ctx& x,id self,SEL) {return path_isEmpty(x,bezier(x,self).path);}
bool bezier_contains(Ctx& x,id self,SEL,CGPoint p) {auto& b=bezier(x,self);return path_contains(x,b.path,0,p,b.evenOdd);}
void bezier_bounds(Ctx& x,GuestPtr out,id self,SEL) {path_bbox(x,out,bezier(x,self).path);}
void bezier_current(Ctx& x,GuestPtr out,id self,SEL) {path_current(x,out,bezier(x,self).path);}
bool bezier_eo(Ctx& x,id self,SEL) {return bezier(x,self).evenOdd;}
void bezier_set_eo(Ctx& x,id self,SEL,bool v) {bezier(x,self).evenOdd=v;}
float bezier_float(Ctx& x,id self,SEL sel) {auto& s=bezier(x,self).style;auto name=rt(x).selName(sel);return name=="lineWidth"?s.lineWidth:name=="miterLimit"?s.miterLimit:s.flatness;}
void bezier_set_float(Ctx& x,id self,SEL sel,float v) {auto& s=bezier(x,self).style;auto name=rt(x).selName(sel);if(name=="setLineWidth:")s.lineWidth=v;else if(name=="setMiterLimit:")s.miterLimit=v;else s.flatness=v;}
int32_t bezier_int(Ctx& x,id self,SEL sel) {auto& s=bezier(x,self).style;return rt(x).selName(sel)=="lineCapStyle"?s.lineCap:s.lineJoin;}
void bezier_set_int(Ctx& x,id self,SEL sel,int32_t v) {auto& s=bezier(x,self).style;if(rt(x).selName(sel)=="setLineCapStyle:")s.lineCap=v;else s.lineJoin=v;}
void bezier_dash(Ctx& x,id self,SEL,GuestPtr pattern,int32_t count,float phase) {if(count<0 || count>65536 || (count&&!pattern))throw ObjC::ObjCError("invalid UIBezierPath dash");auto& s=bezier(x,self).style;s.dash.clear();for(int32_t i=0;i<count;++i)s.dash.push_back(x.mem.read<float>(pattern+4*i));s.dashPhase=phase;}
void bezier_get_dash(Ctx& x,id self,SEL,GuestPtr pattern,GuestPtr count,GuestPtr phase) {auto& s=bezier(x,self).style;if(pattern)for(size_t i=0;i<s.dash.size();++i)x.mem.write<float>(pattern+4*i,s.dash[i]);if(count)x.mem.write<uint32_t>(count,uint32_t(s.dash.size()));if(phase)x.mem.write<float>(phase,s.dashPhase);}
void bezier_draw(Ctx& x,id self,SEL sel) {
    auto& b=bezier(x,self);auto* d=context(x,currentContext(x));if(!d)return;
    auto path=pathOf(x,b.path)->transformed(d->gs().ctm);auto name=rt(x).selName(sel);
    if(name=="addClip") {d->gs().clip=G::intersectClip(d->gs().clip,path,b.evenOdd);return;}
    if(name=="fill") {doFill(*d,path,b.evenOdd);return;}
    ctx_save(x,currentContext(x));auto& s=d->gs();s.lineWidth=b.style.lineWidth;s.lineCap=b.style.lineCap;s.lineJoin=b.style.lineJoin;s.miterLimit=b.style.miterLimit;s.flatness=b.style.flatness;s.dash=b.style.dash;s.dashPhase=b.style.dashPhase;
    doStroke(*d,path);ctx_restore(x,currentContext(x));
}
id bezier_copy(Ctx& x,id self,SEL,uint32_t) {id result=rt(x).createInstance(rt(x).classOf(self));auto& a=bezier(x,self);auto& b=bezier(x,result);bezier_set_path(x,result,0,a.path);b.style=a.style;b.evenOdd=a.evenOdd;return result;}
void bezier_draw_blend(Ctx& x,id self,SEL sel,int32_t mode,float alpha) {
    const id ctx=currentContext(x);auto* d=context(x,ctx);if(!d)return;
    ctx_save(x,ctx);d->gs().blend=blendMode(mode);d->gs().alpha*=std::clamp(alpha,0.0f,1.0f);
    bezier_draw(x,self,rt(x).sel(rt(x).selName(sel)=="fillWithBlendMode:alpha:"?"fill":"stroke"));ctx_restore(x,ctx);
}
id bezier_reversed(Ctx& x,id self,SEL) {id result=bezier_copy(x,self,0,0);auto* path=pathOf(x,bezier(x,result).path);*path=path->reversed();return Foundation::autoreleased(x,result);}
void registerBezier(ObjC::Runtime& r) {
    auto b=r.defineClass("UIBezierPath","NSObject");
    b.cm<&bezier_make>("bezierPath").cm<&bezier_rect>("bezierPathWithRect:").cm<&bezier_oval>("bezierPathWithOvalInRect:")
     .cm<&bezier_round>("bezierPathWithRoundedRect:cornerRadius:").cm<&bezier_from_path>("bezierPathWithCGPath:")
     .cm<&bezier_round_corners>("bezierPathWithRoundedRect:byRoundingCorners:cornerRadii:")
     .cm<&bezier_from_arc>("bezierPathWithArcCenter:radius:startAngle:endAngle:clockwise:").m<&bezier_reversed>("bezierPathByReversingPath")
     .m<&bezier_draw_blend>("fillWithBlendMode:alpha:").m<&bezier_draw_blend>("strokeWithBlendMode:alpha:")
     .m<&bezier_path>("CGPath").m<&bezier_set_path>("setCGPath:").m<&bezier_move>("moveToPoint:").m<&bezier_line>("addLineToPoint:")
     .m<&bezier_quad>("addQuadCurveToPoint:controlPoint:").m<&bezier_curve>("addCurveToPoint:controlPoint1:controlPoint2:")
     .m<&bezier_arc>("addArcWithCenter:radius:startAngle:endAngle:clockwise:").m<&bezier_close>("closePath").m<&bezier_clear>("removeAllPoints")
     .m<&bezier_append>("appendPath:").m<&bezier_transform>("applyTransform:").m<&bezier_empty>("isEmpty").m<&bezier_contains>("containsPoint:")
     .m<&bezier_bounds>("bounds").m<&bezier_current>("currentPoint").m<&bezier_eo>("usesEvenOddFillRule").m<&bezier_set_eo>("setUsesEvenOddFillRule:")
     .m<&bezier_draw>("fill").m<&bezier_draw>("stroke").m<&bezier_draw>("addClip").m<&bezier_dash>("setLineDash:count:phase:")
     .m<&bezier_get_dash>("getLineDash:count:phase:").m<&bezier_copy>("copyWithZone:").m<&bezier_copy>("copy").m<&bezier_free>("dealloc");
    for(const char* key:{"lineWidth","miterLimit","flatness"}) {b.m<&bezier_float>(key);std::string setter="set"+std::string(key);setter[3]=char(std::toupper(uint8_t(setter[3])));setter+=':';b.m<&bezier_set_float>(setter);}
    for(const char* key:{"lineCapStyle","lineJoinStyle"}) {b.m<&bezier_int>(key);std::string setter="set"+std::string(key);setter[3]=char(std::toupper(uint8_t(setter[3])));setter+=':';b.m<&bezier_set_int>(setter);}
}

} // namespace

// ================================================================ exports ===

const G::Path* pathData(Ctx& x, id path) { return path ? pathOf(x, path) : nullptr; }
id copyPath(Ctx& x, id path) { return path ? path_copy(x, path) : 0; }

ContextData::~ContextData() { if (ownsData && guestData && proc) proc->heap().free(guestData); }

ContextData* context(Ctx& x, id ctx) { return ctx ? rt(x).hostIf<ContextData>(ctx) : nullptr; }

id createBitmapContext(Ctx& x, uint32_t data, int w, int h, uint32_t bpr, uint32_t info, bool gray, bool alphaOnly) {
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return 0;
    auto d = std::make_unique<ContextData>();
    d->proc = &x.proc;
    const int bppBytes = gray || alphaOnly ? 1 : 4;
    if (!bpr) bpr = uint32_t(w * bppBytes);
    if (bpr < uint32_t(w * bppBytes)) return 0;
    if (!data) {
        data = x.proc.heap().allocZeroed(bpr * uint32_t(h));
        if (!data) return 0;
        d->ownsData = true;
    }
    d->guestData = data;
    d->bytesPerRow = bpr;
    d->bitsPerComponent = 8;
    d->bitsPerPixel = uint32_t(bppBytes * 8);
    d->bitmapInfo = info;
    G::Surface& s = d->surface;
    s.data = x.mem.host(data);
    s.width = w; s.height = h; s.stride = int(bpr);
    const uint32_t alpha = info & 0x1F, order = info & 0x7000;
    if (alphaOnly) s.format = G::PixelFormat::A8;
    else if (gray) { s.format = G::PixelFormat::Gray8; s.hasAlpha = false; }
    else {
        const bool first = alpha == 2 || alpha == 4 || alpha == 6;
        const bool little = order == 0x2000;
        s.format = first ? (little ? G::PixelFormat::BGRA : G::PixelFormat::ARGB) : (little ? G::PixelFormat::ABGR : G::PixelFormat::RGBA);
        s.hasAlpha = alpha >= 1 && alpha <= 4;
    }
    d->gs().ctm = baseCTM(*d);
    d->gs().clip = fullClip(s);
    return newObject(x, S(x).context, std::move(d));
}

G::ImagePtr imageOf(Ctx& x, id img) { ImageData* d = img ? rt(x).hostIf<ImageData>(img) : nullptr; return d ? d->image : nullptr; }
id createImage(Ctx& x, G::ImagePtr img) { return img ? newImage(x, std::move(img)) : 0; }
G::Color colorOf(Ctx& x, id c) {
    if (!c) return {0, 0, 0, 0};
    if (ColorData* d = rt(x).hostIf<ColorData>(c)) return d->c;
    // A UIColor passed where a CGColor is expected (or vice versa): ask it.
    if (rt(x).respondsTo(c, rt(x).sel("CGColor"))) {
        const id cg = id(rt(x).send(x.cpu, c, "CGColor"));
        if (ColorData* d = cg ? rt(x).hostIf<ColorData>(cg) : nullptr) return d->c;
    }
    return {0, 0, 0, 1};
}
id createColor(Ctx& x, G::Color c) { return makeColor(x, c, cs_rgb(x)); }
G::ImagePtr contextImage(Ctx& x, id c) { ContextData* d = context(x, c); return d ? G::snapshot(d->surface) : nullptr; }

void pushContext(Ctx& x, id c) { t_contextStack.push_back(rt(x).retain(x.cpu, c)); }
void popContext(Ctx& x) {
    if (t_contextStack.empty()) return;
    const id c = t_contextStack.back();
    t_contextStack.pop_back();
    rt(x).release(x.cpu, c);
}
id currentContext(Ctx&) { return t_contextStack.empty() ? 0 : t_contextStack.back(); }

void fillRect(Ctx& x, id ctx, const G::Rect& r, G::Color c, G::BlendMode m) {
    ContextData* d = context(x, ctx);
    if (!d) return;
    G::Path p;
    p.addRect(r);
    const G::Path dev = p.transformed(d->gs().ctm);
    shadowed(*d, [&] {
        if (d->gs().ctm.axisAligned()) G::fillRect(d->surface, dev.bounds(), c, d->gs().clip, m, d->gs().alpha);
        else G::fillPath(d->surface, dev, false, c, d->gs().clip, m, d->gs().alpha);
    });
}
void drawImageInRect(Ctx& x, id ctx, const G::Image& img, const G::Rect& r, bool yDown, float alpha, G::BlendMode m) {
    if (ContextData* d = context(x, ctx)) drawImageUser(*d, img, r, yDown, alpha, m);
}
G::Size drawTextUIKit(Ctx& x, id ctx, const std::string& s, const G::FontDesc& f, G::Point p, G::Color c) {
    ContextData* d = context(x, ctx);
    G::TextLayout lay = G::textBackend().measure(s, f);
    if (!d || s.empty()) return {lay.width, lay.height};
    const G::Affine toDevice = G::Affine::translate(p.x, p.y).then(d->gs().ctm);
    const float scale = std::max(ctmScale(toDevice), 0.01f);
    auto mask = G::textBackend().render(s, f, scale, &lay);
    if (mask) shadowed(*d, [&] { G::drawImage(d->surface, *mask, G::Affine::scale(1 / scale, 1 / scale).then(toDevice), d->gs().clip, d->gs().alpha, true, d->gs().blend, &c); });
    return {lay.width, lay.height};
}
void setUIKitCTM(Ctx& x, id ctx, float pointHeight, float scale) {
    ContextData* d = context(x, ctx);
    if (!d) return;
    (void)pointHeight;
    d->gs().ctm = G::Affine::scale(scale, scale);   // y down, origin top-left: device space scaled
    d->baseScale = scale;
    d->baseYDown = true;
}

void registerCoreGraphics(Process& p, ObjC::Runtime& r) {
    auto& s = p.service<CGState>();
    auto cls = [&](const char* name, void (*dealloc)(Ctx&, id, SEL)) {
        ObjC::ClassBuilder b = r.defineClass(name, "NSObject");
        if (dealloc) b.method("dealloc", [dealloc](Ctx& x) { dealloc(x, x.cpu.r[0], x.cpu.r[1]); }, "v@:");
        return b.cls();
    };
    s.context = cls("__HVMCGContext", &ctx_dealloc);
    s.image = cls("__HVMCGImage", nullptr);
    s.colorSpace = cls("__HVMCGColorSpace", nullptr);
    s.color = cls("__HVMCGColor", nullptr);
    s.provider = cls("__HVMCGDataProvider", &dp_dealloc);
    s.path = cls("__HVMCGPath", nullptr);
    s.gradient = cls("__HVMCGGradient", nullptr);
    s.function = cls("__HVMCGFunction", &function_dealloc);
    s.shading = cls("__HVMCGShading", nullptr);
    s.layer = cls("__HVMCGLayer", &layer_dealloc);
    s.font = cls("__HVMCGFont", nullptr);
    s.ctfont = cls("__HVMCTFont", nullptr);
    s.descriptor = cls("__HVMCTFontDescriptor", nullptr);
    s.text = cls("__HVMCTText", &text_dealloc);
    s.frame = cls("__HVMCTFrame", &frame_dealloc);
    s.paragraph = cls("__HVMCTParagraphStyle", nullptr);
    registerBezier(r);

    // geometry
    p.def<&r_minX>("_CGRectGetMinX"); p.def<&r_minY>("_CGRectGetMinY"); p.def<&r_maxX>("_CGRectGetMaxX"); p.def<&r_maxY>("_CGRectGetMaxY");
    p.def<&r_midX>("_CGRectGetMidX"); p.def<&r_midY>("_CGRectGetMidY"); p.def<&r_width>("_CGRectGetWidth"); p.def<&r_height>("_CGRectGetHeight");
    p.def<&r_isEmpty>("_CGRectIsEmpty"); p.def<&r_isNull>("_CGRectIsNull"); p.def<&r_isInfinite>("_CGRectIsInfinite");
    p.def<&r_createDictionary>("_CGRectCreateDictionaryRepresentation");
    p.def<&r_makeWithDictionary>("_CGRectMakeWithDictionaryRepresentation");
    p.def<&p_createDictionary>("_CGPointCreateDictionaryRepresentation");
    p.def<&p_makeWithDictionary>("_CGPointMakeWithDictionaryRepresentation");
    p.def<&s_createDictionary>("_CGSizeCreateDictionaryRepresentation");
    p.def<&s_makeWithDictionary>("_CGSizeMakeWithDictionaryRepresentation");
    p.def<&r_containsPoint>("_CGRectContainsPoint"); p.def<&r_containsRect>("_CGRectContainsRect"); p.def<&r_intersects>("_CGRectIntersectsRect");
    p.def<&r_equal>("_CGRectEqualToRect"); p.def<&p_equal>("_CGPointEqualToPoint"); p.def<&s_equal>("_CGSizeEqualToSize");
    p.def<&r_intersection>("_CGRectIntersection"); p.def<&r_union>("_CGRectUnion"); p.def<&r_inset>("_CGRectInset");
    p.def<&r_offset>("_CGRectOffset"); p.def<&r_integral>("_CGRectIntegral"); p.def<&r_standardize>("_CGRectStandardize");
    p.def<&r_divide>("_CGRectDivide"); p.def<&p_apply>("_CGPointApplyAffineTransform"); p.def<&s_apply>("_CGSizeApplyAffineTransform");
    p.def<&r_apply>("_CGRectApplyAffineTransform");
    p.def<&t_make>("_CGAffineTransformMake"); p.def<&t_makeTranslation>("_CGAffineTransformMakeTranslation");
    p.def<&t_makeScale>("_CGAffineTransformMakeScale"); p.def<&t_makeRotation>("_CGAffineTransformMakeRotation");
    p.def<&t_translate>("_CGAffineTransformTranslate"); p.def<&t_scale>("_CGAffineTransformScale"); p.def<&t_rotate>("_CGAffineTransformRotate");
    p.def<&t_concat>("_CGAffineTransformConcat"); p.def<&t_invert>("_CGAffineTransformInvert"); p.def<&t_isIdentity>("_CGAffineTransformIsIdentity");
    p.def<&t_equal>("_CGAffineTransformEqualToTransform");
    {
        const uint32_t id_ = p.defineDataBlock("_CGAffineTransformIdentity", 24);
        p.mem().write<float>(id_, 1); p.mem().write<float>(id_ + 12, 1);
        p.defineDataBlock("_CGRectZero", 16);
        p.defineDataBlock("_CGPointZero", 8);
        p.defineDataBlock("_CGSizeZero", 8);
        const uint32_t nul = p.defineDataBlock("_CGRectNull", 16);
        p.mem().write<float>(nul, kInf); p.mem().write<float>(nul + 4, kInf);
        const uint32_t inf = p.defineDataBlock("_CGRectInfinite", 16);
        p.mem().write<float>(inf, -8.5e37f); p.mem().write<float>(inf + 4, -8.5e37f);
        p.mem().write<float>(inf + 8, 1.7e38f); p.mem().write<float>(inf + 12, 1.7e38f);
    }

    // colour spaces & colours
    p.def<&cs_rgb>("_CGColorSpaceCreateDeviceRGB");
    p.def<&cs_gray>("_CGColorSpaceCreateDeviceGray");
    p.def<&cs_createWithName>("_CGColorSpaceCreateWithName");
    p.def<&cs_components>("_CGColorSpaceGetNumberOfComponents");
    p.def<&cs_model>("_CGColorSpaceGetModel");
    for (const char* n : {"_CGColorSpaceRelease", "_CGColorRelease", "_CGImageRelease", "_CGDataProviderRelease", "_CGPathRelease",
                          "_CGGradientRelease", "_CGFontRelease", "_CGContextRelease", "_CGFunctionRelease", "_CGShadingRelease",
                          "_CGLayerRelease"})
        p.def<&cf_release>(n);
    for (const char* n : {"_CGFunctionRetain", "_CGShadingRetain", "_CGLayerRetain"}) p.def<&cf_retain>(n);
    p.def<&fn_create>("_CGFunctionCreate");
    p.def<&shading_createAxial>("_CGShadingCreateAxial");
    supportDef<&ctx_drawShading>(p, "_CGContextDrawShading", SupportStatus::Approx,
                                 "Axial shadings: the CGFunction is sampled at 65 points when the shading is made");
    p.def<&layer_create>("_CGLayerCreateWithContext");
    p.def<&layer_context>("_CGLayerGetContext");
    p.def<&layer_size>("_CGLayerGetSize");
    p.def<&ctx_drawLayerAtPoint>("_CGContextDrawLayerAtPoint");
    p.def<&ctx_drawLayerInRect>("_CGContextDrawLayerInRect");
    for (const char* n : {"_CGColorSpaceRetain", "_CGColorRetain", "_CGImageRetain", "_CGDataProviderRetain", "_CGPathRetain",
                          "_CGGradientRetain", "_CGFontRetain", "_CGContextRetain"})
        p.def<&cf_retain>(n);
    for (const char* n : {"_kCGColorSpaceGenericRGB", "_kCGColorSpaceGenericGray", "_kCGColorSpaceSRGB", "_kCGColorSpaceDeviceRGB",
                          "_kCGColorWhite", "_kCGColorBlack", "_kCGColorClear"}) {
        const uint32_t cell = p.defineDataBlock(n, 4);
        p.mem().write<uint32_t>(cell, Foundation::constString(p, n + 1));
    }
    p.def<&col_create>("_CGColorCreate");
    p.def<&col_createGenericRGB>("_CGColorCreateGenericRGB");
    p.def<&col_createGenericGray>("_CGColorCreateGenericGray");
    p.def<&col_copyWithAlpha>("_CGColorCreateCopyWithAlpha");
    p.def<&col_copy>("_CGColorCreateCopy");
    p.def<&col_components>("_CGColorGetComponents");
    p.def<&col_numComponents>("_CGColorGetNumberOfComponents");
    p.def<&col_alpha>("_CGColorGetAlpha");
    p.def<&col_space>("_CGColorGetColorSpace");
    p.def<&col_equal>("_CGColorEqualToColor");
    p.def<&col_getConstant>("_CGColorGetConstantColor");

    // data providers & images
    p.def<&dp_createSequential>("_CGDataProviderCreateSequential");
    p.def<&dp_createWithData>("_CGDataProviderCreateWithData");
    p.def<&dp_createWithCFData>("_CGDataProviderCreateWithCFData");
    p.def<&dp_createWithFilename>("_CGDataProviderCreateWithFilename");
    p.def<&dp_createWithURL>("_CGDataProviderCreateWithURL");
    p.def<&dp_copyData>("_CGDataProviderCopyData");
    p.def<&img_create>("_CGImageCreate");
    p.def<&img_maskCreate>("_CGImageMaskCreate");
    p.def<&img_fromProvider>("_CGImageCreateWithPNGDataProvider");
    p.def<&img_fromProvider>("_CGImageCreateWithJPEGDataProvider");
    p.def<&img_copy>("_CGImageCreateCopy");
    p.def<&img_inRect>("_CGImageCreateWithImageInRect");
    p.def<&img_withMask>("_CGImageCreateWithMask");
    p.def<&img_width>("_CGImageGetWidth");
    p.def<&img_height>("_CGImageGetHeight");
    p.def<&img_bpc>("_CGImageGetBitsPerComponent");
    p.def<&img_bpp>("_CGImageGetBitsPerPixel");
    p.def<&img_bpr>("_CGImageGetBytesPerRow");
    p.def<&img_bitmapInfo>("_CGImageGetBitmapInfo");
    p.def<&img_alphaInfo>("_CGImageGetAlphaInfo");
    p.def<&img_space>("_CGImageGetColorSpace");
    p.def<&img_isMask>("_CGImageIsMask");
    p.def<&img_provider>("_CGImageGetDataProvider");

    // paths
    p.def<&path_create>("_CGPathCreateMutable");
    p.def<&path_copy>("_CGPathCreateCopy");
    p.def<&path_copy>("_CGPathCreateMutableCopy");
    p.def<&path_copyTransform>("_CGPathCreateCopyByTransformingPath");
    p.def<&path_copyTransform>("_CGPathCreateMutableCopyByTransformingPath");
    p.def<&path_withRect>("_CGPathCreateWithRect");
    p.def<&path_withEllipse>("_CGPathCreateWithEllipseInRect");
    p.def<&path_withRounded>("_CGPathCreateWithRoundedRect");
    p.def<&path_moveTo>("_CGPathMoveToPoint");
    p.def<&path_lineTo>("_CGPathAddLineToPoint");
    p.def<&path_curveTo>("_CGPathAddCurveToPoint");
    p.def<&path_quadTo>("_CGPathAddQuadCurveToPoint");
    p.def<&path_arc>("_CGPathAddArc");
    p.def<&path_relativeArc>("_CGPathAddRelativeArc");
    p.def<&path_arcTo>("_CGPathAddArcToPoint");
    p.def<&path_addRect>("_CGPathAddRect");
    p.def<&path_addRects>("_CGPathAddRects");
    p.def<&path_addEllipse>("_CGPathAddEllipseInRect");
    p.def<&path_addRounded>("_CGPathAddRoundedRect");
    p.def<&path_addLines>("_CGPathAddLines");
    p.def<&path_addPath>("_CGPathAddPath");
    p.def<&path_close>("_CGPathCloseSubpath");
    p.def<&path_isEmpty>("_CGPathIsEmpty");
    p.def<&path_isRect>("_CGPathIsRect");
    p.def<&path_bbox>("_CGPathGetBoundingBox");
    p.def<&path_bbox>("_CGPathGetPathBoundingBox");
    p.def<&path_current>("_CGPathGetCurrentPoint");
    p.def<&path_contains>("_CGPathContainsPoint");
    p.def<&path_equal>("_CGPathEqualToPath");
    p.def<&path_strokeCopy>("_CGPathCreateCopyByStrokingPath");
    p.def<&path_apply>("_CGPathApply");

    // gradients
    p.def<&grad_withComponents>("_CGGradientCreateWithColorComponents");
    p.def<&grad_withColors>("_CGGradientCreateWithColors");

    // contexts
    p.def<&ctx_save>("_CGContextSaveGState");
    p.def<&ctx_restore>("_CGContextRestoreGState");
    p.def<&ctx_translate>("_CGContextTranslateCTM");
    p.def<&ctx_scale>("_CGContextScaleCTM");
    p.def<&ctx_rotate>("_CGContextRotateCTM");
    p.def<&ctx_concat>("_CGContextConcatCTM");
    p.def<&ctx_getCTM>("_CGContextGetCTM");
    p.def<&ctx_getUserToDevice>("_CGContextGetUserSpaceToDeviceSpaceTransform");
    p.def<&ctx_setRGBFill>("_CGContextSetRGBFillColor");
    p.def<&ctx_setRGBStroke>("_CGContextSetRGBStrokeColor");
    p.def<&ctx_setGrayFill>("_CGContextSetGrayFillColor");
    p.def<&ctx_setGrayStroke>("_CGContextSetGrayStrokeColor");
    p.def<&ctx_setFillColorWithColor>("_CGContextSetFillColorWithColor");
    p.def<&ctx_setStrokeColorWithColor>("_CGContextSetStrokeColorWithColor");
    p.def<&ctx_setFillColor>("_CGContextSetFillColor");
    p.def<&ctx_setStrokeColor>("_CGContextSetStrokeColor");
    p.def<&ctx_setCMYKFill>("_CGContextSetCMYKFillColor");
    p.def<&ctx_ignore1>("_CGContextSetFillColorSpace");
    p.def<&ctx_ignore1>("_CGContextSetStrokeColorSpace");
    p.def<&ctx_ignore1>("_CGContextSetRenderingIntent");
    p.def<&ctx_ignore1>("_CGContextSetShouldSmoothFonts");
    p.def<&ctx_ignore1>("_CGContextSetAllowsFontSmoothing");
    p.def<&ctx_fontPosition>("_CGContextSetShouldSubpixelPositionFonts");
    p.def<&ctx_fontQuantize>("_CGContextSetShouldSubpixelQuantizeFonts");
    p.def<&ctx_allowsFontPosition>("_CGContextSetAllowsFontSubpixelPositioning");
    p.def<&ctx_allowsFontQuantize>("_CGContextSetAllowsFontSubpixelQuantization");
    p.def<&ctx_setAlpha>("_CGContextSetAlpha");
    p.def<&ctx_setLineWidth>("_CGContextSetLineWidth");
    p.def<&ctx_setLineCap>("_CGContextSetLineCap");
    p.def<&ctx_setLineJoin>("_CGContextSetLineJoin");
    p.def<&ctx_setMiter>("_CGContextSetMiterLimit");
    p.def<&ctx_setFlatness>("_CGContextSetFlatness");
    p.def<&ctx_setLineDash>("_CGContextSetLineDash");
    p.def<&ctx_setBlend>("_CGContextSetBlendMode");
    p.def<&ctx_setAA>("_CGContextSetShouldAntialias");
    p.def<&ctx_setAA>("_CGContextSetAllowsAntialiasing");
    p.def<&ctx_setInterp>("_CGContextSetInterpolationQuality");
    p.def<&ctx_getInterp>("_CGContextGetInterpolationQuality");
    p.def<&ctx_setShadow>("_CGContextSetShadow");
    p.def<&ctx_setShadowColor>("_CGContextSetShadowWithColor");
    p.def<&ctx_beginPath>("_CGContextBeginPath");
    p.def<&ctx_moveTo>("_CGContextMoveToPoint");
    p.def<&ctx_lineTo>("_CGContextAddLineToPoint");
    p.def<&ctx_curveTo>("_CGContextAddCurveToPoint");
    p.def<&ctx_quadTo>("_CGContextAddQuadCurveToPoint");
    p.def<&ctx_arc>("_CGContextAddArc");
    p.def<&ctx_arcTo>("_CGContextAddArcToPoint");
    p.def<&ctx_addRect>("_CGContextAddRect");
    p.def<&ctx_addRects>("_CGContextAddRects");
    p.def<&ctx_addEllipse>("_CGContextAddEllipseInRect");
    p.def<&ctx_addLines>("_CGContextAddLines");
    p.def<&ctx_addPath>("_CGContextAddPath");
    p.def<&ctx_closePath>("_CGContextClosePath");
    p.def<&ctx_isPathEmpty>("_CGContextIsPathEmpty");
    p.def<&ctx_pathCurrent>("_CGContextGetPathCurrentPoint");
    p.def<&ctx_pathBBox>("_CGContextGetPathBoundingBox");
    p.def<&ctx_pathContains>("_CGContextPathContainsPoint");
    p.def<&ctx_fillPath>("_CGContextFillPath");
    p.def<&ctx_eoFillPath>("_CGContextEOFillPath");
    p.def<&ctx_strokePath>("_CGContextStrokePath");
    p.def<&ctx_drawPath>("_CGContextDrawPath");
    p.def<&ctx_replaceWithStroked>("_CGContextReplacePathWithStrokedPath");
    p.def<&ctx_fillRect>("_CGContextFillRect");
    p.def<&ctx_fillRects>("_CGContextFillRects");
    p.def<&ctx_strokeRect>("_CGContextStrokeRect");
    p.def<&ctx_strokeRectWidth>("_CGContextStrokeRectWithWidth");
    p.def<&ctx_clearRect>("_CGContextClearRect");
    p.def<&ctx_fillEllipse>("_CGContextFillEllipseInRect");
    p.def<&ctx_strokeEllipse>("_CGContextStrokeEllipseInRect");
    p.def<&ctx_strokeSegments>("_CGContextStrokeLineSegments");
    p.def<&ctx_clip>("_CGContextClip");
    p.def<&ctx_eoClip>("_CGContextEOClip");
    p.def<&ctx_clipToRect>("_CGContextClipToRect");
    p.def<&ctx_clipToRects>("_CGContextClipToRects");
    p.def<&ctx_clipToMask>("_CGContextClipToMask");
    p.def<&ctx_clipBBox>("_CGContextGetClipBoundingBox");
    p.def<&ctx_drawImage>("_CGContextDrawImage");
    p.def<&ctx_drawTiled>("_CGContextDrawTiledImage");
    p.def<&ctx_linearGradient>("_CGContextDrawLinearGradient");
    p.def<&ctx_radialGradient>("_CGContextDrawRadialGradient");
    supportDef<&ctx_selectFont>(p, "_CGContextSelectFont", SupportStatus::Approx, "Selects a named font for legacy text; glyph-ID drawing requires an explicit outline font");
    p.def<&ctx_setFontSize>("_CGContextSetFontSize");
    supportDef<&ctx_setFont>(p, "_CGContextSetFont", SupportStatus::Approx, "Retains available CGFont outlines in saved graphics state; absent system outlines remain unsupported");
    p.def<&ctx_setCharSpacing>("_CGContextSetCharacterSpacing");
    p.def<&ctx_setTextMode>("_CGContextSetTextDrawingMode");
    p.def<&ctx_setTextMatrix>("_CGContextSetTextMatrix");
    p.def<&ctx_getTextMatrix>("_CGContextGetTextMatrix");
    p.def<&ctx_setTextPos>("_CGContextSetTextPosition");
    p.def<&ctx_getTextPos>("_CGContextGetTextPosition");
    p.def<&ctx_showTextAt>("_CGContextShowTextAtPoint");
    p.def<&ctx_showText>("_CGContextShowText");
    supportDef<&ctx_showGlyphs>(p, "_CGContextShowGlyphs", SupportStatus::Approx, "Draws selected outline-font glyphs with text state and clipping; system font names use the host's outlines (CoreText, or Liberation/DejaVu on desktop)");
    supportDef<&ctx_showGlyphsAt>(p, "_CGContextShowGlyphsAtPoint", SupportStatus::Approx, "Positions and draws selected outline-font glyphs with the legacy ABI; unavailable outlines report missing");
    p.def<&font_createWithName>("_CGFontCreateWithFontName");
    p.def<&font_createWithProvider>("_CGFontCreateWithDataProvider");
    p.def<&font_copyName>("_CGFontCopyFullName");
    p.def<&font_copyName>("_CGFontCopyPostScriptName");
    p.def<&font_copyTableForTag>("_CGFontCopyTableForTag");
    p.def<&font_copyTableTags>("_CGFontCopyTableTags");
    p.def<&font_getUnitsPerEm>("_CGFontGetUnitsPerEm");
    p.def<&font_getAscent>("_CGFontGetAscent");
    p.def<&font_getDescent>("_CGFontGetDescent");
    p.def<&font_getLeading>("_CGFontGetLeading");
    p.def<&font_getCapHeight>("_CGFontGetCapHeight");
    p.def<&font_getXHeight>("_CGFontGetXHeight");
    p.def<&font_getFontBBox>("_CGFontGetFontBBox");
    p.def<&font_getNumberOfGlyphs>("_CGFontGetNumberOfGlyphs");
    p.def<&font_getGlyphWithName>("_CGFontGetGlyphWithGlyphName");
    p.def<&font_getGlyphBBoxes>("_CGFontGetGlyphBBoxes");
    p.def<&font_getGlyphAdvances>("_CGFontGetGlyphAdvances");
    p.def<&ct_createGraphics>("_CTFontCreateWithGraphicsFont");
    p.def<&ct_createName>("_CTFontCreateWithName");
    p.def<&ct_copyDescriptor>("_CTFontCopyFontDescriptor");
    p.def<&ct_descriptorCopyWithAttributes>("_CTFontDescriptorCreateCopyWithAttributes");
    p.def<&ct_descriptorWithAttributes>("_CTFontDescriptorCreateWithAttributes");
    p.def<&ct_descriptorCopyAttribute>("_CTFontDescriptorCopyAttribute");
    supportDef<&ct_matchingDescriptor>(p, "_CTFontDescriptorCreateMatchingFontDescriptor", SupportStatus::Approx,
        "returns a copy of the descriptor; the text backend resolves every name to a face");
    p.def<&ct_createDescriptor>("_CTFontCreateWithFontDescriptor");
    p.def<&ct_family>("_CTFontCopyFamilyName");
    p.def<&ct_postScriptName>("_CTFontCopyPostScriptName");
    supportDef<&ct_postScriptName>(p, "_CTFontCopyDisplayName", SupportStatus::Approx, "Answers the PostScript name; the localized full name is not read from the font");
    p.def<&fm_register>("_CTFontManagerRegisterFontsForURL");
    p.def<&fm_unregister>("_CTFontManagerUnregisterFontsForURL");
    p.def<&ct_traits>("_CTFontGetSymbolicTraits");
    p.def<&ct_underline>("_CTFontGetUnderlineThickness");
    p.def<&ct_size>("_CTFontGetSize");
    p.def<&ct_copyWithAttributes>("_CTFontCreateCopyWithAttributes");
    p.def<&ct_metric<0>>("_CTFontGetAscent");
    p.def<&ct_metric<1>>("_CTFontGetDescent");
    p.def<&ct_metric<2>>("_CTFontGetLeading");
    p.def<&ct_characters>("_CTFontGetGlyphsForCharacters");
    p.def<&ct_advances>("_CTFontGetAdvancesForGlyphs");
    p.def<&ct_bounds>("_CTFontGetBoundingRectsForGlyphs");
    p.def<&ct_draw>("_CTFontDrawGlyphs");
    p.def<&attributed_create>("_CFAttributedStringCreate");
    p.def<&text_retain>("_CTTypesetterCreateWithAttributedString");
    p.def<&text_break>("_CTTypesetterSuggestLineBreak");
    p.def<&text_line>("_CTTypesetterCreateLine");
    p.def<&text_wholeLine>("_CTLineCreateWithAttributedString");
    p.def<&text_bounds>("_CTLineGetTypographicBounds");
    p.def<&text_range>("_CTLineGetStringRange");
    p.def<&text_offset>("_CTLineGetOffsetForStringIndex");
    p.def<&text_runs>("_CTLineGetGlyphRuns");
    p.def<&text_draw>("_CTLineDraw");
    p.def<&text_glyphCount>("_CTLineGetGlyphCount");
    p.def<&text_imageBounds>("_CTLineGetImageBounds");
    p.def<&text_indexForPosition>("_CTLineGetStringIndexForPosition");
    p.def<&text_trailingWhitespace>("_CTLineGetTrailingWhitespaceWidth");
    supportDef<&run_indicesPtr>(p, "_CTRunGetStringIndicesPtr", SupportStatus::Approx, "Returns NULL, which the API allows; callers then copy with CTRunGetStringIndices");
    p.def<&text_retain>("_CTFramesetterCreateWithAttributedString");
    p.def<&fs_createFrame>("_CTFramesetterCreateFrame");
    p.def<&fs_suggestSize>("_CTFramesetterSuggestFrameSizeWithConstraints");
    p.def<&frame_lines>("_CTFrameGetLines");
    p.def<&frame_path>("_CTFrameGetPath");
    p.def<&frame_range>("_CTFrameGetStringRange");
    p.def<&frame_visible>("_CTFrameGetVisibleStringRange");
    p.def<&frame_origins>("_CTFrameGetLineOrigins");
    p.def<&frame_draw>("_CTFrameDraw");
    p.def<&ps_create>("_CTParagraphStyleCreate");
    p.def<&ps_value>("_CTParagraphStyleGetValueForSpecifier");
    // Attribute names, with their iOS values (UIKit's NSFontAttributeName is "NSFont" too).
    for (auto [sym, value] : {std::pair<const char*, const char*>{"_kCTFontAttributeName", "NSFont"},
                              {"_kCTForegroundColorAttributeName", "CTForegroundColor"},
                              {"_kCTForegroundColorFromContextAttributeName", "CTForegroundColorFromContext"},
                              {"_kCTKernAttributeName", "NSKern"}, {"_kCTLigatureAttributeName", "NSLigature"},
                              {"_kCTParagraphStyleAttributeName", "NSParagraphStyle"},
                              {"_kCTStrokeColorAttributeName", "NSStrokeColor"}, {"_kCTStrokeWidthAttributeName", "NSStrokeWidth"},
                              {"_kCTSuperscriptAttributeName", "NSSuperScript"},
                              {"_kCTUnderlineColorAttributeName", "NSUnderlineColor"},
                              {"_kCTUnderlineStyleAttributeName", "NSUnderline"}}) {
        if (p.lookupSymbol(sym)) continue;
        const uint32_t cell = p.defineDataBlock(sym, 4);
        p.mem().write<uint32_t>(cell, Foundation::constString(p, value));
    }
    p.def<&run_count>("_CTRunGetGlyphCount");
    p.def<&run_attrs>("_CTRunGetAttributes");
    p.def<&run_copy<0>>("_CTRunGetGlyphs");
    p.def<&run_copy<1>>("_CTRunGetPositions");
    p.def<&run_copy<2>>("_CTRunGetAdvances");
    p.def<&run_copy<3>>("_CTRunGetStringIndices");
    p.def<&run_status>("_CTRunGetStatus");
    p.def<&text_range>("_CTRunGetStringRange");
    p.def<&run_bounds>("_CTRunGetTypographicBounds");
    p.def<&ctx_noop>("_CGContextFlush");
    p.def<&ctx_noop>("_CGContextSynchronize");
    p.def<&ctx_noop>("_CGContextBeginTransparencyLayer");
    p.def<&ctx_noop>("_CGContextEndTransparencyLayer");
    p.def<&ctx_convertPointToDevice>("_CGContextConvertPointToDeviceSpace");
    p.def<&ctx_convertPointToUser>("_CGContextConvertPointToUserSpace");
    p.def<&ctx_convertRectToDevice>("_CGContextConvertRectToDeviceSpace");
    p.def<&bm_create>("_CGBitmapContextCreate");
    p.def<&bm_createWithCallback>("_CGBitmapContextCreateWithData");
    p.def<&bm_data>("_CGBitmapContextGetData");
    p.def<&bm_width>("_CGBitmapContextGetWidth");
    p.def<&bm_height>("_CGBitmapContextGetHeight");
    p.def<&bm_bpr>("_CGBitmapContextGetBytesPerRow");
    p.def<&bm_bpc>("_CGBitmapContextGetBitsPerComponent");
    p.def<&bm_bpp>("_CGBitmapContextGetBitsPerPixel");
    p.def<&bm_info>("_CGBitmapContextGetBitmapInfo");
    p.def<&bm_alphaInfo>("_CGBitmapContextGetAlphaInfo");
    p.def<&bm_space>("_CGBitmapContextGetColorSpace");
    p.def<&bm_createImage>("_CGBitmapContextCreateImage");
}

} // namespace Hydrogen::Runtime::CG
