// HydrogenVM — android.view: how views draw. View.draw, ViewGroup.dispatchDraw and the widgets' own onDraw follow Android 4's;
// the pictures themselves come from Android's own classes (boot/drawing).
#include "runtime/android/JavaResources.hpp"
#include "runtime/android/JavaViews.hpp"
#include "runtime/android/dex/JavaText.hpp"
#include "runtime/android/dex/Drawing.hpp"
#include "runtime/android/dex/Heap.hpp"
#include "runtime/graphics/Graphics.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace Hydrogen::Runtime::Android {
namespace {
using namespace Tree;

const std::string kView = "android/view/View", kGroup = "android/view/ViewGroup", kText = "android/widget/TextView", kImage = "android/widget/ImageView",
                  kBar = "android/widget/ProgressBar", kCanvas = "android/graphics/Canvas", kPaint = "android/graphics/Paint", kDrawable = "android/graphics/drawable/Drawable",
                  kRect = "android/graphics/Rect", kTextPaint = "android/text/TextPaint";
constexpr uint32_t kHolo = 0xFF33B5E5;   // the blue of Android 4

JValue real(float v) { return jfloat(v); }
float length(Jni& j, jobject self, const char* name, float otherwise) { return get(j, self, (std::string(name) + "Set").c_str()) ? asFloat(get(j, self, name)) : otherwise; }
int32_t widthOf(Jni& j, jobject v) { return number(j, v, "hvm.right") - number(j, v, "hvm.left"); }
int32_t heightOf(Jni& j, jobject v) { return number(j, v, "hvm.bottom") - number(j, v, "hvm.top"); }

struct Pen {   // a Canvas and what is asked of it
    Jni& j;
    Ctx& x;
    jobject canvas;
    JValue operator()(const char* name, const char* sig, const std::vector<JValue>& args) const { return run(j, x, canvas, kCanvas, name, sig, args); }
    int32_t save() const { return int32_t((*this)("save", "()I", {})); }
    void restore(int32_t to) const { (*this)("restoreToCount", "(I)V", {uint32_t(to)}); }
    void translate(float dx, float dy) const { if (dx || dy) (*this)("translate", "(FF)V", {real(dx), real(dy)}); }
    bool clip(float l, float t, float r, float b) const { return 1 & (*this)("clipRect", "(FFFF)Z", {real(l), real(t), real(r), real(b)}); }
    void rect(float l, float t, float r, float b, jobject paint) const { (*this)("drawRect", "(FFFFLandroid/graphics/Paint;)V", {real(l), real(t), real(r), real(b), paint}); }
    void line(float ax, float ay, float bx, float by, jobject paint) const { (*this)("drawLine", "(FFFFLandroid/graphics/Paint;)V", {real(ax), real(ay), real(bx), real(by), paint}); }
    void circle(float cx, float cy, float r, jobject paint) const { (*this)("drawCircle", "(FFFLandroid/graphics/Paint;)V", {real(cx), real(cy), real(r), paint}); }
};

jobject made(Jni& j, Ctx& x, const std::string& cls, const char* sig, const std::vector<JValue>& args) {
    jobject out = 0;
    if (!Dex::instantiateFromJni(j, x, cls, sig, args, out)) return 0;
    if (Dex::pendingException(x.proc)) throw Thrown{};
    return out;
}
// The one paint for what widgets draw of their own.
jobject brush(Jni& j, Ctx& x, uint32_t color, float stroke = 0) {
    struct Brush { explicit Brush(Process&) {} jobject paint = 0; };
    auto& own = x.proc.service<Brush>();
    if (!own.paint) own.paint = made(j, x, kPaint, "(I)V", {1}), keep(j, own.paint);
    run(j, x, own.paint, kPaint, "setColor", "(I)V", {color});
    // Whoever strokes asks for lines only, and fills with a width of 0.
    run(j, x, own.paint, kPaint, "setStrokeWidth", "(F)V", {real(stroke)});
    return own.paint;
}

// ---------------------------------------------------------------------------------------------- drawables ---

jobject stateOf(Jni& j, jobject view) {   // as StateSet wants it: what holds, in android.R.attr's numbers
    std::vector<int32_t> all;
    if (number(j, view, "hvm.pressed")) all.push_back(0x010100a7);
    if (!number(j, view, "hvm.disabled")) all.push_back(0x0101009e);
    if (number(j, view, "hvm.checked")) all.push_back(0x010100a0);
    if (number(j, view, "hvm.selected")) all.push_back(0x010100a1);
    all.push_back(0x0101009d);   // its window has the focus
    const jobject array = j.newArray('I', uint32_t(all.size()));
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    std::memcpy(j.get(array)->data.data(), all.data(), all.size() * 4);
    return array;
}
void paintDrawable(const Pen& pen, jobject view, jobject drawable, int32_t l, int32_t t, int32_t r, int32_t b) {
    Jni& j = pen.j;
    Ctx& x = pen.x;
    if (run(j, x, drawable, kDrawable, "isStateful", "()Z") & 1) run(j, x, drawable, kDrawable, "setState", "([I)Z", {stateOf(j, view)});
    run(j, x, drawable, kDrawable, "setBounds", "(IIII)V", {uint32_t(l), uint32_t(t), uint32_t(r), uint32_t(b)});
    run(j, x, drawable, kDrawable, "draw", "(Landroid/graphics/Canvas;)V", {pen.canvas});
}

// --------------------------------------------------------------------------------------------------- texts ---

// Themes of Android's own with dark letters on a light ground.
bool lightTheme(Jni& j, Ctx& x, jobject view) {
    const auto theme = themeValues(j, themeOf(j, x, jobject(get(j, view, "hvm.context"))));
    const auto at = theme->find(0);
    const uint32_t from = at == theme->end() ? 0 : at->second.data;
    return (from >= 0x0103000c && from <= 0x0103000e) || from == 0x0103006e || (from >= 0x01030073 && from <= 0x01030076) || from == 0x010300f0 || from == 0x010300f1 || from == 0x01030119 ||
           (from >= 0x0103012b && from <= 0x0103012d) || (from >= 0x01030132 && from <= 0x01030135) || from == 0x0103013f || (from >= 0x01030237 && from <= 0x01030241);
}
uint32_t textColor(Jni& j, Ctx& x, jobject view, const char* name = "hvm.textColors") {
    const jobject list = jobject(get(j, view, name));
    if (list) return uint32_t(run(j, x, list, "android/content/res/ColorStateList", "getColorForState", "([II)I", {stateOf(j, view), 0xFF000000u}));
    const uint32_t own = lightTheme(j, x, view) ? 0xFF000000 : 0xFFFFFFFF;
    return std::string(name) == "hvm.hintColors" || number(j, view, "hvm.disabled") ? (own & 0xFFFFFF) | 0x80000000 : own;
}
jobject paintOf(Jni& j, Ctx& x, jobject view) {   // TextView.getPaint: the game may change it
    if (const jobject own = jobject(get(j, view, "hvm.paint"))) return own;
    const jobject paint = made(j, x, kTextPaint, "(I)V", {1});
    if (!paint) return 0;
    put(j, view, "hvm.paint", paint, true);
    run(j, x, paint, kPaint, "setTextSize", "(F)V", {real(float(number(j, view, "hvm.textSize", 28)))});   // 14sp
    if (const int32_t style = number(j, view, "hvm.textStyle") & 3; style || get(j, view, "hvm.typeface")) {
        static constexpr const char* kFamilies[] = {"", "sans", "serif", "monospace"};
        const jobject face = jobject(j.invoke(x, j.methodId("android/graphics/Typeface", "create", "(Ljava/lang/String;I)Landroid/graphics/Typeface;", true), 0,
                                              {j.newString(kFamilies[number(j, view, "hvm.typeface") & 3]), uint32_t(style)}));
        if (Dex::pendingException(x.proc)) throw Thrown{};
        run(j, x, paint, kPaint, "setTypeface", "(Landroid/graphics/Typeface;)Landroid/graphics/Typeface;", {face});
    }
    return paint;
}
struct Words {
    struct Line { jobject text; float width; };
    std::vector<Line> lines;
    float ascent = 0, descent = 0, top = 0, bottom = 0, step = 0, width = 0;
    bool hint = false;
    float height() const { return lines.empty() ? 0 : float(lines.size() - 1) * step + (bottom - top); }
};
std::u16string wide(const std::string& s) {
    std::u16string out;
    for (size_t i = 0; i < s.size();) {
        const auto c = uint8_t(s[i]);
        const size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        uint32_t code = n == 1 ? c : c & (0xFF >> (n + 1));
        for (size_t k = 1; k < n && i + k < s.size(); ++k) code = code << 6 | (uint8_t(s[i + k]) & 63);
        if (code > 0xFFFF) out += char16_t(0xD7C0 + (code >> 10)), out += char16_t(0xDC00 + (code & 1023));
        else out += char16_t(code);
        i += n;
    }
    return out;
}
std::string narrow(std::u16string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        uint32_t c = s[i];
        if ((c & 0xFC00) == 0xD800 && i + 1 < s.size()) c = 0x10000 + ((c & 1023) << 10) + (s[++i] & 1023);
        if (c < 0x80) out += char(c);
        else if (c < 0x800) out += char(0xC0 | c >> 6), out += char(0x80 | (c & 63));
        else if (c < 0x10000) out += char(0xE0 | c >> 12), out += char(0x80 | (c >> 6 & 63)), out += char(0x80 | (c & 63));
        else out += char(0xF0 | c >> 18), out += char(0x80 | (c >> 12 & 63)), out += char(0x80 | (c >> 6 & 63)), out += char(0x80 | (c & 63));
    }
    return out;
}
std::string said(Jni& j, Ctx& x, jobject words) {
    if (!words) return "";
    if (classOf(j, words) != "java/lang/String") words = jobject(run(j, x, words, "java/lang/CharSequence", "toString", "()Ljava/lang/String;"));
    return j.string(words);
}
Words wordsOf(Jni& j, Ctx& x, jobject view, int32_t room) {
    Words out;
    const jobject paint = paintOf(j, x, view);
    if (!paint) return out;
    std::string text = said(j, x, jobject(get(j, view, "hvm.text")));
    if (text.empty()) text = said(j, x, jobject(get(j, view, "hvm.hint"))), out.hint = true;
    const auto metrics = jobject(run(j, x, paint, kPaint, "getFontMetrics", "()Landroid/graphics/Paint$FontMetrics;"));
    for (const auto& [name, to] : {std::pair{"ascent", &out.ascent}, {"descent", &out.descent}, {"top", &out.top}, {"bottom", &out.bottom}}) {
        JValue value = 0;
        if (Dex::readFieldFromJni(j, x, kPaint + "$FontMetrics", name, metrics, value)) *to = std::round(asFloat(value));
    }
    out.step = std::round((out.descent - out.ascent) * length(j, view, "hvm.lineTimes", 1) + length(j, view, "hvm.lineAdd", 0));
    const std::u16string all = number(j, view, "hvm.capitals") ? Dex::JavaText::upper(wide(text)) : wide(text);
    const bool single = number(j, view, "hvm.single") == 1;
    const size_t most = size_t(number(j, view, "hvm.maxLines", single ? 1 : INT32_MAX));
    for (size_t from = 0; from <= all.size() && out.lines.size() < most;) {
        const size_t end = single ? all.size() : std::min(all.find(u'\n', from), all.size());
        size_t stop = end;
        jobject line = j.newString(narrow(std::u16string_view(all).substr(from, end - from)));
        if (!single && room > 0 && end > from) {
            const size_t fits = size_t(run(j, x, paint, kPaint, "breakText", "(Ljava/lang/String;ZF[F)I", {line, 1, real(float(room)), 0}));
            if (fits < end - from) {
                stop = from + std::max<size_t>(1, fits);
                if (all[stop] != u' ')
                    if (const size_t space = all.rfind(u' ', stop - 1); space != std::u16string::npos && space > from) stop = space;   // a word goes whole to the next line
                line = j.newString(narrow(std::u16string_view(all).substr(from, stop - from)));
            }
        }
        const float w = asFloat(run(j, x, paint, kPaint, "measureText", "(Ljava/lang/String;)F", {line}));
        out.lines.push_back({line, w}), out.width = std::max(out.width, w);
        if (stop == end) from = end + 1;
        else from = all[stop] == u' ' ? stop + 1 : stop;
    }
    return out;
}

// What a game sees without a background of its own (Android's are pictures of its own theme).
void plainButton(const Pen& pen, jobject view, float w, float h) {
    const bool pressed = number(pen.j, view, "hvm.pressed");
    pen.rect(8, 8, w - 8, h - 8, brush(pen.j, pen.x, pressed ? (kHolo & 0xFFFFFF) | 0x99000000 : number(pen.j, view, "hvm.disabled") ? 0x26CCCCCC : 0x4DCCCCCC));
    pen.rect(8, h - 10, w - 8, h - 8, brush(pen.j, pen.x, pressed ? kHolo : 0x66000000));
}
void plainBox(const Pen& pen, jobject view, float h) {
    const bool on = number(pen.j, view, "hvm.checked"), round = isA(pen.j, classOf(pen.j, view), "android/widget/RadioButton");
    const float top = h / 2 - 16;
    const uint32_t ink = lightTheme(pen.j, pen.x, view) ? 0xB3000000 : 0xB3FFFFFF;
    if (round) {
        pen.circle(32, h / 2, 16, brush(pen.j, pen.x, ink));
        pen.circle(32, h / 2, 13, brush(pen.j, pen.x, 0xFF202020));
        if (on) pen.circle(32, h / 2, 8, brush(pen.j, pen.x, kHolo));
        return;
    }
    const jobject edge = brush(pen.j, pen.x, ink, 2);
    pen.line(16, top, 48, top, edge), pen.line(48, top, 48, top + 32, edge), pen.line(48, top + 32, 16, top + 32, edge), pen.line(16, top + 32, 16, top, edge);
    if (!on) return;
    const jobject tick = brush(pen.j, pen.x, kHolo, 6);
    pen.line(22, top + 16, 31, top + 25, tick), pen.line(30, top + 25, 48, top + 2, tick);
}

JValue drawText(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const Pen pen{j, x, jobject(a[0])};
    const std::string cls = classOf(j, self);
    const bool button = isA(j, cls, "android/widget/Button"), box = isA(j, cls, "android/widget/CompoundButton"), field = isA(j, cls, "android/widget/EditText");
    const int32_t w = widthOf(j, self), h = heightOf(j, self);
    const bool own = get(j, self, "hvm.background") || number(j, self, "hvm.noBackground");
    if (button && !box && !own) plainButton(pen, self, float(w), float(h));
    if (box) {
        if (const jobject mark = jobject(get(j, self, "hvm.button"))) {
            const int32_t mw = int32_t(run(j, x, mark, kDrawable, "getIntrinsicWidth", "()I")), mh = int32_t(run(j, x, mark, kDrawable, "getIntrinsicHeight", "()I"));
            paintDrawable(pen, self, mark, 0, (h - mh) / 2, mw, (h - mh) / 2 + mh);
        } else if (!number(j, self, "hvm.noButton")) plainBox(pen, self, float(h));
    }
    if (field && !own) pen.rect(8, float(h) - 12, float(w) - 8, float(h) - 10, brush(j, x, lightTheme(j, x, self) ? 0x66000000 : 0x66FFFFFF));
    int32_t left = number(j, self, "hvm.padLeft"), right = number(j, self, "hvm.padRight");
    int32_t top = number(j, self, "hvm.padTop"), bottom = number(j, self, "hvm.padBottom");
    if (button && !box && !own && !left) left = right = 24;
    if (box) left += 64;
    if (const Beside beside = besideWords(j, x, self); beside.any) {
        const auto& r = beside.room;
        const int32_t across = w - left - right - r[0] - r[2], upright = h - top - bottom - r[1] - r[3];
        const int32_t places[4][2] = {{left, top + r[1] + (upright - beside.h[0]) / 2}, {left + r[0] + (across - beside.w[1]) / 2, top},
                                      {w - right - beside.w[2], top + r[1] + (upright - beside.h[2]) / 2}, {left + r[0] + (across - beside.w[3]) / 2, h - bottom - beside.h[3]}};
        for (int i = 0; i < 4; ++i)
            if (beside.picture[i]) paintDrawable(pen, self, beside.picture[i], places[i][0], places[i][1], places[i][0] + beside.w[i], places[i][1] + beside.h[i]);
        left += r[0], top += r[1], right += r[2], bottom += r[3];
    }
    const Words words = wordsOf(j, x, self, w - left - right);
    if (words.lines.empty()) return 0;
    const jobject paint = paintOf(j, x, self);
    run(j, x, paint, kPaint, "setColor", "(I)V", {textColor(j, x, self, words.hint ? "hvm.hintColors" : "hvm.textColors")});
    const int32_t gravity = number(j, self, "hvm.gravity", button && !box ? 0x11 : box || field ? 0x13 : 0x33);
    const float room = float(h - top - bottom) - words.height();
    float y = float(top) + (((gravity >> 4) & 7) == 1 ? room / 2 : ((gravity >> 4) & 7) == 5 ? room : 0) - words.top;
    const int32_t count = pen.save();
    pen.clip(float(left), 0, float(w - right), float(h));
    for (const auto& line : words.lines) {
        const float space = float(w - left - right) - line.width;
        const float at = float(left) + ((gravity & 7) == 1 ? std::max(0.f, space) / 2 : (gravity & 7) == 5 ? space : 0);
        pen("drawText", "(Ljava/lang/String;FFLandroid/graphics/Paint;)V", {line.text, real(std::floor(at)), real(std::floor(y)), paint});
        y += words.step;
    }
    pen.restore(count);
    return 0;
}

// ------------------------------------------------------------------------------------------------ pictures ---

JValue drawImage(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const jobject picture = jobject(get(j, self, "hvm.drawable"));
    if (!picture) return 0;
    const Pen pen{j, x, jobject(a[0])};
    const int32_t left = number(j, self, "hvm.padLeft"), top = number(j, self, "hvm.padTop"), w = widthOf(j, self) - left - number(j, self, "hvm.padRight"), h = heightOf(j, self) - top - number(j, self, "hvm.padBottom");
    const int32_t dw = int32_t(run(j, x, picture, kDrawable, "getIntrinsicWidth", "()I")), dh = int32_t(run(j, x, picture, kDrawable, "getIntrinsicHeight", "()I"));
    if (w <= 0 || h <= 0) return 0;
    const int32_t kind = number(j, self, "hvm.scaleType", 3);   // FIT_CENTER
    const int32_t count = pen.save();
    pen.translate(float(left), float(top));
    if (dw <= 0 || dh <= 0 || kind == 1) {
        paintDrawable(pen, self, picture, 0, 0, w, h);
    } else {
        pen.clip(0, 0, float(w), float(h));
        const float sx = float(w) / float(dw), sy = float(h) / float(dh);
        if (kind == 0) {
            if (const jobject m = jobject(get(j, self, "hvm.matrix"))) pen("concat", "(Landroid/graphics/Matrix;)V", {m});
        } else {
            const float s = kind == 5 ? 1 : kind == 6 ? std::max(sx, sy) : kind == 7 ? std::min({1.f, sx, sy}) : std::min(sx, sy);
            const float spareX = float(w) - float(dw) * s, spareY = float(h) - float(dh) * s, part = kind == 2 ? 0 : kind == 4 ? 1 : .5f;
            pen.translate(s == 1 ? std::round(spareX * part) : spareX * part, s == 1 ? std::round(spareY * part) : spareY * part);
            if (s != 1) pen("scale", "(FF)V", {real(s), real(s)});
        }
        paintDrawable(pen, self, picture, 0, 0, dw, dh);
    }
    pen.restore(count);
    return 0;
}
JValue drawBar(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const Pen pen{j, x, jobject(a[0])};
    const float edge = get(j, self, "hvm.bar") && !number(j, self, "hvm.plainBar") ? 0 : 4, left = float(number(j, self, "hvm.padLeft")) + edge, w = float(widthOf(j, self) - number(j, self, "hvm.padRight")) - edge - left, h = float(heightOf(j, self)), middle = h / 2;
    const float most = float(number(j, self, "hvm.max", 100)), part = most > 0 ? std::clamp(float(number(j, self, "hvm.progress")) / most, 0.f, 1.f) : 0;
    const bool slides = isA(j, classOf(j, self), "android/widget/AbsSeekBar");
    if (!slides && w < h * 2 && !get(j, self, "hvm.bar")) {   // the one that turns
        const float r = std::min(w, h) / 2 - 2;
        for (int i = 0; i < 12; ++i) {
            const float angle = float(i) * 0.5235988f;
            pen.circle(left + w / 2 + std::cos(angle) * r * .8f, middle + std::sin(angle) * r * .8f, r * .1f, brush(j, x, (uint32_t(40 + i * 18) << 24) | (kHolo & 0xFFFFFF)));
        }
        return 0;
    }
    if (const jobject picture = jobject(get(j, self, "hvm.bar"))) {   // the progress layer shows as much as there is
        jobject layer = picture;
        if (isA(j, classOf(j, picture), "android/graphics/drawable/LayerDrawable"))
            if (const jobject found = jobject(run(j, x, picture, "android/graphics/drawable/LayerDrawable", "findDrawableByLayerId", "(I)Landroid/graphics/drawable/Drawable;", {0x0102000d}))) layer = found;
        run(j, x, layer, kDrawable, "setLevel", "(I)Z", {uint32_t(std::lround(part * 10000))});
        const bool plain = number(j, self, "hvm.plainBar");
        const int32_t top = plain ? int32_t(middle) - 2 : number(j, self, "hvm.padTop"), bottom = plain ? int32_t(middle) + 2 : heightOf(j, self) - number(j, self, "hvm.padBottom");
        paintDrawable(pen, self, picture, int32_t(left), top, int32_t(left + w), bottom);
    } else {
        pen.rect(left, middle - 2, left + w, middle + 2, brush(j, x, 0x55888888));
        pen.rect(left, middle - 2, left + w * part, middle + 2, brush(j, x, kHolo));
    }
    if (slides) pen.circle(left + w * part, middle, 11, brush(j, x, kHolo));
    return 0;
}

// --------------------------------------------------------------------------------------------------- views ---

// The place of a surface in the window's picture: what lies behind shows through.
void hole(Jni& j, Ctx& x, jobject view, jobject bitmap) {
    const auto picture = Dex::pictureFromJni(x.proc, j, bitmap);
    if (!picture) return;
    const auto [left, top] = positionInWindow(j, view);
    auto& image = *picture->image;
    for (int y = std::max(top, 0); y < std::min(top + heightOf(j, view), image.height); ++y) {
        const int from = std::clamp(left, 0, image.width), to = std::clamp(left + widthOf(j, view), from, image.width);
        std::memset(image.rgba.data() + (size_t(y) * size_t(image.width) + size_t(from)) * 4, 0, size_t(to - from) * 4);
    }
}
// Behind everything: the window's own background, the theme's, or what Android's theme has.
void groundOf(const Pen& pen, jobject decor, int width, int height) {
    Jni& j = pen.j;
    jobject ground = jobject(get(j, decor, "hvm.ground"));
    if (!ground && !get(j, decor, "hvm.groundRead")) {
        put(j, decor, "hvm.groundRead", 1);
        const auto theme = themeValues(j, themeOf(j, pen.x, jobject(get(j, decor, "hvm.context"))));
        if (const auto at = theme->find(0x01010054); at != theme->end()) ground = drawableFrom(j, pen.x, pen.x.proc.service<GameResources>().resolve(theme.get(), at->second));
        put(j, decor, "hvm.ground", ground, true);
    }
    if (ground) paintDrawable(pen, decor, ground, 0, 0, width, height);
    else if (lightTheme(j, pen.x, decor)) pen.rect(0, 0, float(width), float(height), brush(j, pen.x, 0xFFF3F3F3));
}
struct Window {
    explicit Window(Process&) {}
    jobject bitmap = 0, canvas = 0;
    int width = 0, height = 0;
    bool drawing = false;
};

JValue drawView(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const Pen pen{j, x, jobject(a[0])};
    const int32_t w = widthOf(j, self), h = heightOf(j, self), sx = number(j, self, "hvm.scrollX"), sy = number(j, self, "hvm.scrollY");
    const jobject ground = jobject(get(j, self, "hvm.background"));
    if (ground) {
        pen.translate(float(sx), float(sy));
        paintDrawable(pen, self, ground, 0, 0, w, h);
        pen.translate(float(-sx), float(-sy));
    }
    // A group draws nothing of its own unless it says so or has a background.
    if (ground || number(j, self, "hvm.draws") || !isA(j, classOf(j, self), kGroup)) run(j, x, self, kView, "onDraw", "(Landroid/graphics/Canvas;)V", {a[0]});
    run(j, x, self, kView, "dispatchDraw", "(Landroid/graphics/Canvas;)V", {a[0]});
    if (const jobject over = jobject(get(j, self, "hvm.foreground"))) paintDrawable(pen, self, over, sx, sy, sx + w, sy + h);
    return 0;
}
JValue drawChild(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const jobject child = jobject(a[1]);
    const float alpha = length(j, child, "hvm.alpha", 1);
    if (number(j, child, "vis") || alpha <= 0) return 0;
    const Pen pen{j, x, jobject(a[0])};
    const float w = float(widthOf(j, child)), h = float(heightOf(j, child));
    if (w <= 0 || h <= 0) return 0;
    const int32_t count = pen.save();
    pen.translate(float(number(j, child, "hvm.left")) + length(j, child, "hvm.moveX", 0), float(number(j, child, "hvm.top")) + length(j, child, "hvm.moveY", 0));
    const float turn = length(j, child, "hvm.rotation", 0), scaleX = length(j, child, "hvm.scaleX", 1), scaleY = length(j, child, "hvm.scaleY", 1);
    if (turn || scaleX != 1 || scaleY != 1) {
        const float px = length(j, child, "hvm.pivotX", w / 2), py = length(j, child, "hvm.pivotY", h / 2);
        pen.translate(px, py);
        if (turn) pen("rotate", "(F)V", {real(turn)});
        pen("scale", "(FF)V", {real(scaleX), real(scaleY)});
        pen.translate(-px, -py);
    }
    if (!pen.clip(0, 0, w, h)) return pen.restore(count), 0;   // nothing of it is seen
    if (alpha < 1) pen("saveLayerAlpha", "(FFFFII)I", {real(0), real(0), real(w), real(h), uint32_t(std::lround(alpha * 255)), 0x1F});
    const auto& window = x.proc.service<Window>();
    if (window.drawing && a[0] == window.canvas && isA(j, classOf(j, child), "android/view/SurfaceView")) hole(j, x, child, window.bitmap);
    pen.translate(float(-number(j, child, "hvm.scrollX")), float(-number(j, child, "hvm.scrollY")));
    run(j, x, child, kView, "draw", "(Landroid/graphics/Canvas;)V", {a[0]});
    pen.restore(count);
    return 0;
}

jobject canvasOver(Jni& j, Ctx& x, int w, int h, jobject& bitmap) {
    auto picture = std::make_shared<Dex::Picture>();
    picture->image = std::make_shared<Graphics::Image>();
    picture->image->width = w, picture->image->height = h;
    picture->image->rgba.resize(size_t(w) * size_t(h) * 4);
    bitmap = Dex::bitmapFromJni(x.proc, j, std::move(picture));
    return bitmap ? made(j, x, kCanvas, "(Landroid/graphics/Bitmap;)V", {bitmap}) : 0;
}

} // namespace

void setLength(Jni& j, jobject self, const char* name, JValue v) { put(j, self, name, v), put(j, self, (std::string(name) + "Set").c_str(), 1); }
void setBackground(Jni& j, Ctx& x, jobject view, jobject drawable) {
    put(j, view, "hvm.background", drawable, true);
    views(j).draw = true;
    if (!drawable) return;
    run(j, x, drawable, kDrawable, "setCallback", "(Landroid/graphics/drawable/Drawable$Callback;)V", {view});
    const jobject pad = newRect(j, x, 0, 0, 0, 0);
    if (!(run(j, x, drawable, kDrawable, "getPadding", "(Landroid/graphics/Rect;)Z", {pad}) & 1)) return;
    for (const auto& [side, name] : {std::pair{"left", "hvm.padLeft"}, {"top", "hvm.padTop"}, {"right", "hvm.padRight"}, {"bottom", "hvm.padBottom"}}) {
        JValue value = 0;
        if (Dex::readFieldFromJni(j, x, kRect, side, pad, value)) put(j, view, name, uint32_t(value));
    }
    views(j).layout = true;
}
std::pair<int32_t, int32_t> measureWords(Jni& j, Ctx& x, jobject view, int32_t room) {
    const Words words = wordsOf(j, x, view, room);
    return {int32_t(std::ceil(words.width)), int32_t(std::ceil(words.height()))};
}

void drawViews(Jni& j, Ctx& x, jobject decor, int width, int height) {
    auto& window = x.proc.service<Window>();
    if (!window.canvas || window.width != width || window.height != height) {
        window.canvas = canvasOver(j, x, width, height, window.bitmap), window.width = width, window.height = height;
        if (!window.canvas) return;   // no Java code that could draw
        keep(j, window.bitmap), keep(j, window.canvas);
    }
    const auto picture = Dex::pictureFromJni(x.proc, j, window.bitmap);
    if (!picture) return;
    std::fill(picture->image->rgba.begin(), picture->image->rgba.end(), uint8_t(0));
    const Pen pen{j, x, window.canvas};
    struct Busy { bool& on; explicit Busy(bool& b) : on(b) { on = true; } ~Busy() { on = false; } } busy(window.drawing);
    const int32_t count = pen.save();
    if (!overGl(x.proc)) groundOf(pen, decor, width, height);
    run(j, x, decor, kView, "draw", "(Landroid/graphics/Canvas;)V", {window.canvas});
    pen.restore(count);
    const auto& rgba = picture->image->rgba;
    bool seen = false;
    for (size_t i = 3; i < rgba.size() && !seen; i += 4) seen = rgba[i] != 0;
    showWindow(x.proc, seen ? std::make_shared<const Graphics::Image>(*picture->image) : nullptr);
}

void registerViewDrawing(Jni& j) {
    const auto nothing = [](Jni&, Ctx&, jobject, const std::vector<JValue>&) { return JValue(0); };
    const std::string on = "(Landroid/graphics/Canvas;)V", kColors = "Landroid/content/res/ColorStateList;", kD = "Landroid/graphics/drawable/Drawable;";
    method(j, kView, "draw", on.c_str(), drawView);
    method(j, kView, "onDraw", on.c_str(), nothing);
    method(j, kView, "dispatchDraw", on.c_str(), nothing);
    method(j, kGroup, "dispatchDraw", on.c_str(), [](Jni& j, Ctx& x, jobject self, const auto& a) {
        for (const jobject child : childrenOf(j, self)) run(j, x, self, kGroup, "drawChild", "(Landroid/graphics/Canvas;Landroid/view/View;J)Z", {a[0], child, 0});
        return JValue(0);
    });
    method(j, kGroup, "drawChild", "(Landroid/graphics/Canvas;Landroid/view/View;J)Z", drawChild);
    method(j, kText, "onDraw", on.c_str(), drawText);
    method(j, kImage, "onDraw", on.c_str(), drawImage);
    method(j, kBar, "onDraw", on.c_str(), drawBar);

    const auto redraw = [](Jni& j, Ctx&, jobject, const std::vector<JValue>&) { return views(j).draw = true, JValue(0); };
    method(j, kView, "invalidate", "(Landroid/graphics/Rect;)V", redraw);
    for (const char* name : {"invalidate", "postInvalidate"}) method(j, kView, name, "(IIII)V", redraw);
    method(j, kView, "postInvalidateOnAnimation", "()V", redraw);
    method(j, kView, "invalidateDrawable", ("(" + kD + ")V").c_str(), redraw);
    method(j, kView, "postInvalidateDelayed", "(J)V", redraw);   // sooner than asked does no harm
    method(j, kView, "scheduleDrawable", ("(" + kD + "Ljava/lang/Runnable;J)V").c_str(), [](Jni& j, Ctx& x, jobject self, const auto& a) {   // a frame of an AnimationDrawable
        const int64_t now = int64_t(j.invoke(x, j.methodId("android/os/SystemClock", "uptimeMillis", "()J", true), 0, {}));
        run(j, x, self, kView, "postDelayed", "(Ljava/lang/Runnable;J)Z", {a[1], JValue(std::max<int64_t>(0, int64_t(a[2]) - now))});
        return JValue(0);
    });
    method(j, kView, "setWillNotDraw", "(Z)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.draws", !(a[0] & 1)); return JValue(0); });
    method(j, kView, "setSelected", "(Z)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.selected", a[0] & 1), views(j).draw = true; return JValue(0); });
    method(j, kView, "isSelected", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.selected"); });
    method(j, kView, "getDrawableState", "()[I", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(stateOf(j, self)); });

    for (const char* name : {"setBackgroundDrawable", "setBackground"}) method(j, kView, name, ("(" + kD + ")V").c_str(), [](Jni& j, Ctx& x, jobject self, const auto& a) {
        put(j, self, "hvm.noBackground", a[0] == 0), setBackground(j, x, self, jobject(a[0]));
        return JValue(0);
    });
    method(j, kView, "getBackground", ("()" + kD).c_str(), [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.background"); });
    const auto colored = [](Jni& j, Ctx& x, uint32_t color) { return made(j, x, "android/graphics/drawable/ColorDrawable", "(I)V", {color}); };
    method(j, kView, "setBackgroundColor", "(I)V", [colored](Jni& j, Ctx& x, jobject self, const auto& a) { setBackground(j, x, self, colored(j, x, uint32_t(a[0]))); return JValue(0); });
    const auto named = [](Jni& j, Ctx& x, JValue id) { return id ? jobject(run(j, x, singleton(j, "android/content/res/Resources"), "android/content/res/Resources", "getDrawable", "(I)Landroid/graphics/drawable/Drawable;", {id})) : 0; };
    method(j, kView, "setBackgroundResource", "(I)V", [named](Jni& j, Ctx& x, jobject self, const auto& a) { put(j, self, "hvm.noBackground", a[0] == 0), setBackground(j, x, self, named(j, x, a[0])); return JValue(0); });
    method(j, "android/widget/FrameLayout", "setForeground", ("(" + kD + ")V").c_str(), [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.foreground", a[0], true), views(j).draw = true; return JValue(0); });
    method(j, "android/view/Window", "setBackgroundDrawable", ("(" + kD + ")V").c_str(), [](Jni& j, Ctx& x, jobject self, const auto& a) {
        if (const jobject decor = jobject(run(j, x, self, "android/view/Window", "getDecorView", "()Landroid/view/View;"))) put(j, decor, "hvm.ground", a[0], true), views(j).draw = true;
        return JValue(0);
    });
    method(j, "android/view/Window", "setBackgroundDrawableResource", "(I)V", [named](Jni& j, Ctx& x, jobject self, const auto& a) {
        return run(j, x, self, "android/view/Window", "setBackgroundDrawable", "(Landroid/graphics/drawable/Drawable;)V", {named(j, x, a[0])});
    });

    // Where a view is moved, turned and sized to without a new layout (what ObjectAnimator changes).
    for (const auto& [name, field, otherwise] : std::initializer_list<std::tuple<std::string, const char*, float>>{
             {"TranslationX", "hvm.moveX", 0}, {"TranslationY", "hvm.moveY", 0}, {"Rotation", "hvm.rotation", 0}, {"ScaleX", "hvm.scaleX", 1}, {"ScaleY", "hvm.scaleY", 1}}) {
        j.method(kView, "set" + name, "(F)V", [field](Jni& j, Ctx&, jobject self, const auto& a) { setLength(j, self, field, a[0]), views(j).draw = true; return JValue(0); });
        j.method(kView, "get" + name, "()F", [field, otherwise](Jni& j, Ctx&, jobject self, const auto&) { return real(length(j, self, field, otherwise)); });
    }
    for (const auto& [axis, field, move, near, side] : std::initializer_list<std::tuple<std::string, const char*, const char*, const char*, int32_t (*)(Jni&, jobject)>>{
             {"X", "hvm.pivotX", "hvm.moveX", "hvm.left", widthOf}, {"Y", "hvm.pivotY", "hvm.moveY", "hvm.top", heightOf}}) {
        j.method(kView, "setPivot" + axis, "(F)V", [field](Jni& j, Ctx&, jobject self, const auto& a) { setLength(j, self, field, a[0]), views(j).draw = true; return JValue(0); });
        j.method(kView, "getPivot" + axis, "()F", [field, side](Jni& j, Ctx&, jobject self, const auto&) { return real(length(j, self, field, float(side(j, self)) / 2)); });
        j.method(kView, "get" + axis, "()F", [move, near](Jni& j, Ctx&, jobject self, const auto&) { return real(float(number(j, self, near)) + length(j, self, move, 0)); });
        j.method(kView, "set" + axis, "(F)V", [move, near](Jni& j, Ctx&, jobject self, const auto& a) { setLength(j, self, move, real(asFloat(a[0]) - float(number(j, self, near)))), views(j).draw = true; return JValue(0); });
    }

    // A view as a picture.
    const auto pictured = [](Jni& j, Ctx& x, jobject self) -> JValue {
        const int w = widthOf(j, self), h = heightOf(j, self);
        if (w <= 0 || h <= 0) return 0;
        jobject bitmap = 0;
        const jobject canvas = canvasOver(j, x, w, h, bitmap);
        if (canvas) run(j, x, self, kView, "draw", "(Landroid/graphics/Canvas;)V", {canvas});
        return bitmap;
    };
    method(j, kView, "getDrawingCache", "()Landroid/graphics/Bitmap;", [pictured](Jni& j, Ctx& x, jobject self, const auto&) { return pictured(j, x, self); });
    method(j, kView, "getDrawingCache", "(Z)Landroid/graphics/Bitmap;", [pictured](Jni& j, Ctx& x, jobject self, const auto&) { return pictured(j, x, self); });
    for (const char* name : {"buildDrawingCache", "destroyDrawingCache"}) method(j, kView, name, "()V", nothing);   // made anew each time
    method(j, kView, "buildDrawingCache", "(Z)V", nothing);

    // Texts.
    method(j, kText, "getPaint", "()Landroid/text/TextPaint;", [](Jni& j, Ctx& x, jobject self, const auto&) { return JValue(paintOf(j, x, self)); });
    const auto again = [](Jni& j) { views(j).layout = true; return JValue(0); };
    const auto sized = [again](Jni& j, Ctx& x, jobject self, float size) {
        put(j, self, "hvm.textSize", uint32_t(std::lround(size)));
        if (const jobject paint = paintOf(j, x, self)) run(j, x, paint, kPaint, "setTextSize", "(F)V", {real(size)});
        return again(j);
    };
    method(j, kText, "setTextSize", "(F)V", [sized](Jni& j, Ctx& x, jobject self, const auto& a) { return sized(j, x, self, asFloat(a[0]) * 2); });   // sp
    method(j, kText, "setTextSize", "(IF)V", [sized](Jni& j, Ctx& x, jobject self, const auto& a) {
        static constexpr float kUnits[] = {1, 2, 2, 320 / 72.f, 320, 320 / 25.4f};   // px, dip, sp, pt, in, mm
        return sized(j, x, self, asFloat(a[1]) * (a[0] < 6 ? kUnits[a[0]] : 1));
    });
    method(j, kText, "getTextSize", "()F", [](Jni& j, Ctx& x, jobject self, const auto&) { const jobject paint = paintOf(j, x, self); return paint ? run(j, x, paint, kPaint, "getTextSize", "()F") : real(28); });
    const auto colors = [&j, kColors](const char* set, const char* get_, const char* field) {
        method(j, kText, set, ("(" + kColors + ")V").c_str(), [field](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, field, a[0], true), views(j).draw = true; return JValue(0); });
        method(j, kText, set, "(I)V", [field](Jni& j, Ctx& x, jobject self, const auto& a) {
            put(j, self, field, j.invoke(x, j.methodId("android/content/res/ColorStateList", "valueOf", "(I)Landroid/content/res/ColorStateList;", true), 0, {a[0]}), true), views(j).draw = true;
            return JValue(0);
        });
        method(j, kText, get_, ("()" + kColors).c_str(), [field](Jni& j, Ctx& x, jobject self, const auto&) {
            if (const JValue own = get(j, self, field)) return own;
            return j.invoke(x, j.methodId("android/content/res/ColorStateList", "valueOf", "(I)Landroid/content/res/ColorStateList;", true), 0, {textColor(j, x, self, field)});
        });
    };
    colors("setTextColor", "getTextColors", "hvm.textColors"), colors("setHintTextColor", "getHintTextColors", "hvm.hintColors");
    method(j, kText, "getCurrentTextColor", "()I", [](Jni& j, Ctx& x, jobject self, const auto&) { return JValue(textColor(j, x, self)); });
    const auto faced = [again](Jni& j, Ctx& x, jobject self, const auto& a) {
        jobject face = jobject(a[0]);
        if (a.size() > 1) {
            const std::string typeface = "android/graphics/Typeface";
            face = jobject(j.invoke(x, j.methodId(typeface, "create", "(Landroid/graphics/Typeface;I)Landroid/graphics/Typeface;", true), 0, {face, a[1]}));
            if (Dex::pendingException(x.proc)) throw Thrown{};
        }
        if (const jobject paint = paintOf(j, x, self)) run(j, x, paint, kPaint, "setTypeface", "(Landroid/graphics/Typeface;)Landroid/graphics/Typeface;", {face});
        return again(j);
    };
    method(j, kText, "setTypeface", "(Landroid/graphics/Typeface;)V", faced);
    method(j, kText, "setTypeface", "(Landroid/graphics/Typeface;I)V", faced);
    method(j, kText, "getTypeface", "()Landroid/graphics/Typeface;", [](Jni& j, Ctx& x, jobject self, const auto&) { const jobject paint = paintOf(j, x, self); return paint ? run(j, x, paint, kPaint, "getTypeface", "()Landroid/graphics/Typeface;") : JValue(0); });
    method(j, kText, "setShadowLayer", "(FFFI)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        views(j).draw = true;
        const jobject paint = paintOf(j, x, self);
        return paint ? run(j, x, paint, kPaint, "setShadowLayer", "(FFFI)V", a) : JValue(0);
    });
    method(j, kText, "setSingleLine", "()V", [again](Jni& j, Ctx&, jobject self, const auto&) { put(j, self, "hvm.single", 1); return again(j); });
    method(j, kText, "setSingleLine", "(Z)V", [again](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.single", a[0] & 1); return again(j); });
    for (const char* name : {"setMaxLines", "setLines"}) method(j, kText, name, "(I)V", [again](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.maxLines", std::max(0, int32_t(a[0]))); return again(j); });
    method(j, kText, "setLineSpacing", "(FF)V", [again](Jni& j, Ctx&, jobject self, const auto& a) { setLength(j, self, "hvm.lineAdd", a[0]), setLength(j, self, "hvm.lineTimes", a[1]); return again(j); });
    method(j, kText, "getGravity", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(uint32_t(number(j, self, "hvm.gravity", 0x33))); });
    method(j, kText, "setText", "(Ljava/lang/CharSequence;Landroid/widget/TextView$BufferType;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) { return run(j, x, self, kText, "setText", "(Ljava/lang/CharSequence;)V", {a[0]}); });
    method(j, "android/widget/CompoundButton", "setButtonDrawable", ("(" + kD + ")V").c_str(), [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.button", a[0], true), put(j, self, "hvm.noButton", a[0] == 0), views(j).draw = true; return JValue(0); });
    method(j, "android/widget/CompoundButton", "setButtonDrawable", "(I)V", [named](Jni& j, Ctx& x, jobject self, const auto& a) { put(j, self, "hvm.button", named(j, x, a[0]), true), put(j, self, "hvm.noButton", a[0] == 0), views(j).draw = true; return JValue(0); });

    // Pictures.
    method(j, kImage, "setImageDrawable", ("(" + kD + ")V").c_str(), [again](Jni& j, Ctx& x, jobject self, const auto& a) {
        put(j, self, "hvm.drawable", a[0], true);
        if (a[0]) run(j, x, jobject(a[0]), kDrawable, "setCallback", "(Landroid/graphics/drawable/Drawable$Callback;)V", {self});
        return again(j);
    });
    method(j, kImage, "setImageResource", "(I)V", [named](Jni& j, Ctx& x, jobject self, const auto& a) { return run(j, x, self, kImage, "setImageDrawable", "(Landroid/graphics/drawable/Drawable;)V", {named(j, x, a[0])}); });
    method(j, kImage, "setImageBitmap", "(Landroid/graphics/Bitmap;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        const jobject shown = a[0] ? made(j, x, "android/graphics/drawable/BitmapDrawable", "(Landroid/content/res/Resources;Landroid/graphics/Bitmap;)V", {singleton(j, "android/content/res/Resources"), a[0]}) : 0;
        return run(j, x, self, kImage, "setImageDrawable", "(Landroid/graphics/drawable/Drawable;)V", {shown});
    });
    const std::string type = "Landroid/widget/ImageView$ScaleType;";
    method(j, kImage, "setScaleType", ("(" + type + ")V").c_str(), [again](Jni& j, Ctx& x, jobject self, const auto& a) {
        JValue kind = 3;
        if (a[0]) Dex::readFieldFromJni(j, x, "android/widget/ImageView$ScaleType", "nativeInt", jobject(a[0]), kind);
        put(j, self, "hvm.scaleType", kind);
        return again(j);
    });
    method(j, kImage, "setImageMatrix", "(Landroid/graphics/Matrix;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        put(j, self, "hvm.matrix", a[0] ? made(j, x, "android/graphics/Matrix", "(Landroid/graphics/Matrix;)V", {a[0]}) : 0, true), views(j).draw = true;
        return JValue(0);
    });
    method(j, kImage, "getImageMatrix", "()Landroid/graphics/Matrix;", [](Jni& j, Ctx& x, jobject self, const auto&) { const JValue own = get(j, self, "hvm.matrix"); return own ? own : JValue(made(j, x, "android/graphics/Matrix", "()V", {})); });
    method(j, kImage, "setAdjustViewBounds", "(Z)V", [again](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.adjust", a[0] & 1); return again(j); });
    for (const char* name : {"setMaxWidth", "setMaxHeight"}) method(j, kImage, name, "(I)V", [again, field = name[6] == 'W' ? "hvm.maxWidth" : "hvm.maxHeight"](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, field, a[0]); return again(j); });
    const auto onPicture = [](const char* to, const char* sig) {
        return [to, sig](Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) -> JValue {
            views(j).draw = true;
            const jobject picture = jobject(get(j, self, "hvm.drawable"));
            if (!picture) return 0;
            const jobject own = jobject(run(j, x, picture, kDrawable, "mutate", "()Landroid/graphics/drawable/Drawable;"));
            return run(j, x, own, kDrawable, to, sig, a);
        };
    };
    for (const char* name : {"setAlpha", "setImageAlpha"}) method(j, kImage, name, "(I)V", onPicture("setAlpha", "(I)V"));
    method(j, kImage, "setColorFilter", "(Landroid/graphics/ColorFilter;)V", onPicture("setColorFilter", "(Landroid/graphics/ColorFilter;)V"));
    method(j, kImage, "setColorFilter", "(ILandroid/graphics/PorterDuff$Mode;)V", onPicture("setColorFilter", "(ILandroid/graphics/PorterDuff$Mode;)V"));
    method(j, kImage, "clearColorFilter", "()V", onPicture("clearColorFilter", "()V"));
}

} // namespace Hydrogen::Runtime::Android
