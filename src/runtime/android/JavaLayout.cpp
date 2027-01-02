// HydrogenVM — android.view: sizes and places of views, surfaces that come and go, touches to the view under the finger.
// The rules are those of Android 4's View, ViewGroup, FrameLayout, LinearLayout, RelativeLayout and ScrollView.
#include "runtime/android/BionicInternal.hpp"
#include "runtime/android/JavaResources.hpp"
#include "runtime/android/JavaViews.hpp"
#include "runtime/android/dex/Heap.hpp"
#include "runtime/android/dex/Drawing.hpp"
#include "runtime/android/dex/JniBridge.hpp"
#include "runtime/uikit/UIKit.hpp"
#include "runtime/GuestClock.hpp"
#include <algorithm>
#include <cmath>

namespace Hydrogen::Runtime::Android {
namespace Tree {
std::pair<int32_t, int32_t> positionInWindow(Jni& j, jobject view) {
    int32_t left = 0, top = 0;
    for (int depth = 0; view && depth < 200; ++depth) {
        left += number(j, view, "hvm.left"), top += number(j, view, "hvm.top");
        view = jobject(get(j, view, "hvm.parent"));
        if (view) left -= number(j, view, "hvm.scrollX"), top -= number(j, view, "hvm.scrollY");
    }
    return {left, top};
}
} // namespace Tree
namespace {
using namespace Tree;

const std::string kView = "android/view/View", kGroup = "android/view/ViewGroup", kEvent = "android/view/MotionEvent", kHolder = "android/view/SurfaceHolder",
                  kSurfaceView = "android/view/SurfaceView", kObserver = "android/view/ViewTreeObserver";
constexpr int32_t kMatch = -1, kWrap = -2;
constexpr uint32_t kExactly = 0x40000000, kAtMost = 0x80000000, kUnspecified = 0;

bool gone(Jni& j, jobject view) { return number(j, view, "vis") == 8; }

// ------------------------------------------------------------------------------------------------ measuring ---

uint32_t spec(int32_t size, uint32_t mode) { return mode | (uint32_t(std::max(size, 0)) & 0x3FFFFFFF); }
int32_t sizeOf(uint32_t s) { return int32_t(s & 0x3FFFFFFF); }
uint32_t modeOf(uint32_t s) { return s & 0xC0000000; }
int32_t resolved(int32_t size, uint32_t s) { return modeOf(s) == kExactly ? sizeOf(s) : modeOf(s) == kAtMost ? std::min(size, sizeOf(s)) : size; }

struct Padding { int32_t left, top, right, bottom; };
Padding paddingOf(Jni& j, jobject v) { return {number(j, v, "hvm.padLeft"), number(j, v, "hvm.padTop"), number(j, v, "hvm.padRight"), number(j, v, "hvm.padBottom")}; }
struct Params { int32_t width, height, left, top, right, bottom, gravity; float weight; };
Params paramsOf(Jni& j, jobject view) {
    const jobject p = jobject(get(j, view, "hvm.params"));
    if (!p) return {kMatch, kMatch, 0, 0, 0, 0, -1, 0};   // the window's own
    return {number(j, p, "width", kWrap), number(j, p, "height", kWrap), number(j, p, "leftMargin"), number(j, p, "topMargin"), number(j, p, "rightMargin"),
            number(j, p, "bottomMargin"), number(j, p, "gravity", -1), asFloat(get(j, p, "weight"))};
}
int32_t wide(Jni& j, jobject v) { return number(j, v, "hvm.measuredW"); }
int32_t tall(Jni& j, jobject v) { return number(j, v, "hvm.measuredH"); }
void measured(Jni& j, Ctx& x, jobject v, int32_t w, int32_t h) { run(j, x, v, kView, "setMeasuredDimension", "(II)V", {uint32_t(w), uint32_t(h)}); }

struct Pass { explicit Pass(Process&) {} uint32_t number = 1; int inside = 0; };
void measure(Jni& j, Ctx& x, jobject v, uint32_t w, uint32_t h) {
    auto& all = x.proc.service<Pass>();
    if (!all.inside) ++all.number;   // a game that measures by itself: things may have changed
    struct Inside { int& depth; explicit Inside(int& d) : depth(d) { ++depth; } ~Inside() { --depth; } } inside(all.inside);
    const uint32_t pass = all.number;
    const JValue asked = JValue(w) << 32 | h;
    if (uint32_t(get(j, v, "hvm.pass")) == pass && get(j, v, "hvm.spec") == asked) return;   // parents ask twice and more
    run(j, x, v, kView, "onMeasure", "(II)V", {w, h});
    put(j, v, "hvm.pass", pass), put(j, v, "hvm.spec", asked);
}
uint32_t childSpec(uint32_t parent, int32_t used, int32_t wanted) {
    const int32_t room = std::max(0, sizeOf(parent) - used);
    if (wanted >= 0) return spec(wanted, kExactly);
    if (modeOf(parent) == kUnspecified) return spec(0, kUnspecified);
    return spec(room, wanted == kMatch ? modeOf(parent) : kAtMost);
}
void measureChild(Jni& j, Ctx& x, jobject child, uint32_t w, int32_t usedW, uint32_t h, int32_t usedH) {
    const auto p = paramsOf(j, child);
    run(j, x, child, kView, "measure", "(II)V", {childSpec(w, usedW + p.left + p.right, p.width), childSpec(h, usedH + p.top + p.bottom, p.height)});
}
int32_t atLeast(Jni& j, jobject v, const char* name, int32_t size) { return std::max(size, number(j, v, name)); }

JValue measureFrame(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const uint32_t w = uint32_t(a[0]), h = uint32_t(a[1]);
    const auto pad = paddingOf(j, self);
    const bool open = modeOf(w) != kExactly || modeOf(h) != kExactly;
    int32_t most = 0, high = 0;
    std::vector<jobject> again;
    for (const jobject child : childrenOf(j, self)) {
        if (gone(j, child)) continue;
        measureChild(j, x, child, w, pad.left + pad.right, h, pad.top + pad.bottom);
        const auto p = paramsOf(j, child);
        most = std::max(most, wide(j, child) + p.left + p.right), high = std::max(high, tall(j, child) + p.top + p.bottom);
        if (open && (p.width == kMatch || p.height == kMatch)) again.push_back(child);
    }
    measured(j, x, self, resolved(atLeast(j, self, "hvm.minWidth", most + pad.left + pad.right), w), resolved(atLeast(j, self, "hvm.minHeight", high + pad.top + pad.bottom), h));
    if (again.size() > 1)   // as large as the largest of them
        for (const jobject child : again) {
            const auto p = paramsOf(j, child);
            const auto one = [&](uint32_t own, int32_t size, int32_t used, int32_t wanted) { return wanted == kMatch ? spec(size - used, kExactly) : childSpec(own, used, wanted); };
            run(j, x, child, kView, "measure", "(II)V", {one(w, wide(j, self), pad.left + pad.right + p.left + p.right, p.width), one(h, tall(j, self), pad.top + pad.bottom + p.top + p.bottom, p.height)});
        }
    return 0;
}

JValue measureLinear(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const bool down = number(j, self, "hvm.orientation") == 2;   // 1 is HORIZONTAL, as is nothing
    const uint32_t along = uint32_t(a[down ? 1 : 0]), across = uint32_t(a[down ? 0 : 1]);
    const auto pad = paddingOf(j, self);
    const int32_t padAlong = down ? pad.top + pad.bottom : pad.left + pad.right, padAcross = down ? pad.left + pad.right : pad.top + pad.bottom;
    struct One { jobject view; int32_t size, other, before, sides; float weight; int32_t wanted, wantedAcross; };
    std::vector<One> all;
    for (const jobject child : childrenOf(j, self)) {
        if (gone(j, child)) continue;
        const auto p = paramsOf(j, child);
        all.push_back({child, 0, 0, down ? p.top + p.bottom : p.left + p.right, down ? p.left + p.right : p.top + p.bottom, p.weight, down ? p.height : p.width, down ? p.width : p.height});
    }
    const auto ask = [&](One& one, uint32_t own, uint32_t other) {
        run(j, x, one.view, kView, "measure", "(II)V", down ? std::vector<JValue>{other, own} : std::vector<JValue>{own, other});
        one.size = down ? tall(j, one.view) : wide(j, one.view), one.other = down ? wide(j, one.view) : tall(j, one.view);
    };
    int32_t total = padAlong, most = 0;
    float weights = 0;
    for (auto& one : all) {
        weights += one.weight;
        if (one.weight > 0 && one.wanted == 0 && modeOf(along) == kExactly) { total += one.before; continue; }   // gets its part below
        ask(one, childSpec(along, (weights == 0 ? total : padAlong) + one.before, one.wanted == 0 && one.weight > 0 ? kWrap : one.wanted), childSpec(across, padAcross + one.sides, one.wantedAcross));
        total += one.size + one.before;
    }
    const int32_t size = resolved(atLeast(j, self, down ? "hvm.minHeight" : "hvm.minWidth", total), along);
    if (weights > 0 && modeOf(along) != kUnspecified) {
        int32_t left = size - total;
        float sum = asFloat(get(j, self, "hvm.weightSum"));
        if (sum <= 0) sum = weights;
        for (auto& one : all) {
            if (one.weight <= 0 || sum <= 0) continue;
            const int32_t share = int32_t(one.weight * float(left) / sum);
            sum -= one.weight, left -= share;
            ask(one, spec(one.size + share, kExactly), childSpec(across, padAcross + one.sides, one.wantedAcross));
        }
    }
    for (const auto& one : all) most = std::max(most, one.other + one.sides);
    const int32_t other = resolved(atLeast(j, self, down ? "hvm.minWidth" : "hvm.minHeight", most + padAcross), across);
    measured(j, x, self, down ? other : size, down ? size : other);
    if (modeOf(across) != kExactly)   // who wants to be as wide as its parent can only now be told
        for (auto& one : all)
            if (one.wantedAcross == kMatch) ask(one, spec(one.size, kExactly), spec(other - padAcross - one.sides, kExactly));
    return 0;
}

// RelativeLayout: each side that a rule gives, in the order in which the views depend on each other.
constexpr int32_t kNone = INT32_MIN;
int32_t ruleOf(Jni& j, jobject view, int rule) { return number(j, jobject(get(j, view, "hvm.params")), ("hvm.rule" + std::to_string(rule)).c_str()); }
JValue measureRelative(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const auto pad = paddingOf(j, self);
    const auto children = childrenOf(j, self);
    struct Axis { int32_t from = kNone, to = kNone; };
    std::unordered_map<int32_t, size_t> ids;
    for (size_t i = 0; i < children.size(); ++i) if (const int32_t id = number(j, children[i], "id"); id && !gone(j, children[i])) ids[id] = i;
    std::vector<Axis> places[2] = {std::vector<Axis>(children.size()), std::vector<Axis>(children.size())};
    int32_t own[2] = {0, 0};
    const int32_t before[2] = {pad.left, pad.top}, after[2] = {pad.right, pad.bottom};
    for (int axis = 0; axis < 2; ++axis) {   // across first: how wide a text is says how high it gets
        const uint32_t mine = uint32_t(a[size_t(axis)]);
        const bool bounded = modeOf(mine) != kUnspecified;
        const int32_t end = sizeOf(mine) - after[axis];
        // LEFT_OF/RIGHT_OF/ALIGN_LEFT/ALIGN_RIGHT/PARENT_LEFT/PARENT_RIGHT/CENTER, and the same up and down
        static constexpr int kRulesOf[2][7] = {{0, 1, 5, 7, 9, 11, 14}, {2, 3, 6, 8, 10, 12, 15}};
        const auto& rules = kRulesOf[axis];
        std::vector<char> state(children.size(), 0);
        int32_t furthest = 0;
        std::function<void(size_t)> place = [&](size_t i) {
            if (state[i]) return;   // done, or in a circle
            state[i] = 1;
            const jobject child = children[i];
            if (gone(j, child)) return;
            const auto p = paramsOf(j, child);
            const int32_t near = axis ? p.top : p.left, far = axis ? p.bottom : p.right, wanted = axis ? p.height : p.width;
            const auto other = [&](int rule) -> const Axis* {
                const auto at = ids.find(ruleOf(j, child, rule));
                if (at == ids.end() || at->second == i) return nullptr;
                place(at->second);
                return &places[axis][at->second];
            };
            const auto marginOf = [&](int rule, bool start) { const auto q = paramsOf(j, children[ids.at(ruleOf(j, child, rule))]); return start ? (axis ? q.top : q.left) : (axis ? q.bottom : q.right); };
            Axis at;
            if (const auto* o = other(rules[0])) at.to = o->from - marginOf(rules[0], true) - far;
            if (const auto* o = other(rules[1])) at.from = o->to + marginOf(rules[1], false) + near;
            if (const auto* o = other(rules[2])) at.from = o->from + near;
            if (const auto* o = other(rules[3])) at.to = o->to - far;
            if (ruleOf(j, child, rules[4])) at.from = before[axis] + near;
            if (ruleOf(j, child, rules[5]) && bounded) at.to = end - far;
            uint32_t ask;
            const int32_t start = at.from != kNone ? at.from : before[axis] + near, stop = at.to != kNone ? at.to : end - far;
            if (at.from != kNone && at.to != kNone) ask = spec(at.to - at.from, kExactly);
            else if (wanted >= 0) ask = spec(wanted, kExactly);
            else ask = !bounded ? spec(0, kUnspecified) : spec(stop - start, wanted == kMatch ? kExactly : kAtMost);
            const uint32_t upright = axis ? ask : childSpec(uint32_t(a[1]), pad.top + pad.bottom + p.top + p.bottom, p.height);
            const uint32_t level = axis ? spec(places[0][i].to - places[0][i].from, kExactly) : ask;
            run(j, x, child, kView, "measure", "(II)V", {level, upright});
            const int32_t size = axis ? tall(j, child) : wide(j, child);
            if (at.from == kNone && at.to == kNone && (ruleOf(j, child, 13) || ruleOf(j, child, rules[6]))) {
                at.from = bounded ? before[axis] + (end - before[axis] - size) / 2 : before[axis] + near;
            } else if (at.from == kNone) {
                at.from = at.to != kNone ? at.to - size : before[axis] + near;
            }
            at.to = at.from + size;
            places[axis][i] = at;
            furthest = std::max(furthest, at.to + far);
        };
        for (size_t i = 0; i < children.size(); ++i) place(i);
        own[axis] = resolved(atLeast(j, self, axis ? "hvm.minHeight" : "hvm.minWidth", furthest + after[axis]), mine);
        if (modeOf(mine) != kExactly) {   // the parent's far side and middle were not known yet
            for (size_t i = 0; i < children.size(); ++i) {
                auto& at = places[axis][i];
                if (gone(j, children[i]) || at.from == kNone) continue;
                const int32_t size = at.to - at.from, far = axis ? paramsOf(j, children[i]).bottom : paramsOf(j, children[i]).right;
                if (ruleOf(j, children[i], rules[5]) && !ruleOf(j, children[i], rules[4])) at.from = own[axis] - after[axis] - far - size;
                else if (ruleOf(j, children[i], 13) || ruleOf(j, children[i], rules[6])) at.from = before[axis] + (own[axis] - before[axis] - after[axis] - size) / 2;
                at.to = at.from + size;
            }
        }
    }
    for (size_t i = 0; i < children.size(); ++i) {
        if (gone(j, children[i])) continue;
        setNumber(j, children[i], "hvm.relLeft", places[0][i].from), setNumber(j, children[i], "hvm.relTop", places[1][i].from);
    }
    measured(j, x, self, own[0], own[1]);
    return 0;
}

JValue measureScroll(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const bool down = !isA(j, classOf(j, self), "android/widget/HorizontalScrollView");
    std::vector<JValue> open = a;   // as long as it likes
    open[down ? 1 : 0] = spec(sizeOf(uint32_t(a[down ? 1 : 0])), kUnspecified);
    measureFrame(j, x, self, open);
    measured(j, x, self, resolved(wide(j, self), uint32_t(a[0])), resolved(tall(j, self), uint32_t(a[1])));
    return 0;
}

JValue measureText(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const uint32_t w = uint32_t(a[0]), h = uint32_t(a[1]);
    auto pad = paddingOf(j, self);
    const bool button = isA(j, classOf(j, self), "android/widget/Button"), box = isA(j, classOf(j, self), "android/widget/CompoundButton");
    if (button && !box && !pad.left) pad.left = pad.right = 24;   // what its picture brings along
    if (box) pad.left += 64;
    const Beside beside = besideWords(j, x, self);
    pad.left += beside.room[0], pad.top += beside.room[1], pad.right += beside.room[2], pad.bottom += beside.room[3];
    const auto text = measureWords(j, x, self, modeOf(w) == kUnspecified ? 0 : std::max(1, sizeOf(w) - pad.left - pad.right));
    const int32_t high = std::max({text.second + pad.top + pad.bottom, button ? 96 : 0, std::max(beside.h[0], beside.h[2]) + pad.top + pad.bottom});   // 48dp, for a finger
    measured(j, x, self, resolved(atLeast(j, self, "hvm.minWidth", std::max({text.first + pad.left + pad.right, button && !box ? 128 : 0, std::max(beside.w[1], beside.w[3]) + pad.left + pad.right})), w), resolved(atLeast(j, self, "hvm.minHeight", high), h));
    return 0;
}
JValue measureImage(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const auto pad = paddingOf(j, self);
    int32_t w = 0, h = 0;
    if (const jobject picture = jobject(get(j, self, "hvm.drawable"))) {
        w = std::max(0, int32_t(run(j, x, picture, "android/graphics/drawable/Drawable", "getIntrinsicWidth", "()I")));
        h = std::max(0, int32_t(run(j, x, picture, "android/graphics/drawable/Drawable", "getIntrinsicHeight", "()I")));
    }
    const int32_t sideways = pad.left + pad.right, upright = pad.top + pad.bottom, pictureW = w, pictureH = h;
    w = std::min(w, number(j, self, "hvm.maxWidth", INT32_MAX)), h = std::min(h, number(j, self, "hvm.maxHeight", INT32_MAX));
    int32_t ownW = resolved(atLeast(j, self, "hvm.minWidth", w + sideways), uint32_t(a[0])), ownH = resolved(atLeast(j, self, "hvm.minHeight", h + upright), uint32_t(a[1]));
    if (number(j, self, "hvm.adjust") && pictureW > 0 && pictureH > 0) {   // android:adjustViewBounds: no room beside the picture
        const float ratio = float(pictureW) / float(pictureH);
        if (const int32_t fits = int32_t(std::lround(float(ownH - upright) * ratio)) + sideways; modeOf(uint32_t(a[0])) != kExactly && fits <= ownW) ownW = fits;
        else if (modeOf(uint32_t(a[1])) != kExactly) ownH = std::min(ownH, int32_t(std::lround(float(ownW - sideways) / ratio)) + upright);
    }
    measured(j, x, self, ownW, ownH);
    return 0;
}

// Something a view's place depends on: the same value again asks for nothing.
void change(Jni& j, jobject self, const char* name, JValue value) {
    if (get(j, self, name) == value) return;
    put(j, self, name, value);
    views(j).layout = true;
}

// -------------------------------------------------------------------------------------------------- placing ---

void layout(Jni& j, Ctx& x, jobject v, int32_t left, int32_t top, int32_t w, int32_t h) {
    run(j, x, v, kView, "layout", "(IIII)V", {uint32_t(left), uint32_t(top), uint32_t(left + w), uint32_t(top + h)});
}
int32_t aligned(int32_t bits, int32_t from, int32_t room, int32_t size, int32_t before, int32_t after) {   // bits: an axis of Gravity
    switch (bits & 7) {
        case 1: return from + (room - size) / 2 + before - after;
        case 5: return from + room - size - after;
        default: return from + before;
    }
}
JValue layoutFrame(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const auto pad = paddingOf(j, self);
    const int32_t w = int32_t(a[3]) - int32_t(a[1]), h = int32_t(a[4]) - int32_t(a[2]);
    for (const jobject child : childrenOf(j, self)) {
        if (gone(j, child)) continue;
        const auto p = paramsOf(j, child);
        const int32_t g = p.gravity == -1 ? 0 : p.gravity;
        layout(j, x, child, aligned(g, pad.left, w - pad.left - pad.right, wide(j, child), p.left, p.right),
               aligned(g >> 4, pad.top, h - pad.top - pad.bottom, tall(j, child), p.top, p.bottom), wide(j, child), tall(j, child));
    }
    return 0;
}
JValue layoutLinear(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const bool down = number(j, self, "hvm.orientation") == 2;
    const auto pad = paddingOf(j, self);
    const int32_t w = int32_t(a[3]) - int32_t(a[1]), h = int32_t(a[4]) - int32_t(a[2]), g = number(j, self, "hvm.gravity");
    int32_t total = 0;
    for (const jobject child : childrenOf(j, self)) {
        if (gone(j, child)) continue;
        const auto p = paramsOf(j, child);
        total += down ? tall(j, child) + p.top + p.bottom : wide(j, child) + p.left + p.right;
    }
    int32_t at = down ? aligned(g >> 4, pad.top, h - pad.top - pad.bottom, total, 0, 0) : aligned(g, pad.left, w - pad.left - pad.right, total, 0, 0);
    for (const jobject child : childrenOf(j, self)) {
        if (gone(j, child)) continue;
        const auto p = paramsOf(j, child);
        const int32_t own = p.gravity == -1 ? g : p.gravity, cw = wide(j, child), ch = tall(j, child);
        if (down) layout(j, x, child, aligned(own, pad.left, w - pad.left - pad.right, cw, p.left, p.right), at + p.top, cw, ch), at += ch + p.top + p.bottom;
        else layout(j, x, child, at + p.left, aligned(own >> 4, pad.top, h - pad.top - pad.bottom, ch, p.top, p.bottom), cw, ch), at += cw + p.left + p.right;
    }
    return 0;
}
JValue layoutRelative(Jni& j, Ctx& x, jobject self, const std::vector<JValue>&) {
    for (const jobject child : childrenOf(j, self))
        if (!gone(j, child)) layout(j, x, child, number(j, child, "hvm.relLeft"), number(j, child, "hvm.relTop"), wide(j, child), tall(j, child));
    return 0;
}
JValue place(Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
    const int32_t was[4] = {number(j, self, "hvm.left"), number(j, self, "hvm.top"), number(j, self, "hvm.right"), number(j, self, "hvm.bottom")};
    const int32_t now[4] = {int32_t(a[0]), int32_t(a[1]), int32_t(a[2]), int32_t(a[3])};
    static constexpr const char* kSides[] = {"hvm.left", "hvm.top", "hvm.right", "hvm.bottom"};
    for (size_t i = 0; i < 4; ++i) setNumber(j, self, kSides[i], now[i]);
    const int32_t w = now[2] - now[0], h = now[3] - now[1], oldW = was[2] - was[0], oldH = was[3] - was[1];
    if (w != oldW || h != oldH) run(j, x, self, kView, "onSizeChanged", "(IIII)V", {uint32_t(w), uint32_t(h), uint32_t(oldW), uint32_t(oldH)});
    run(j, x, self, kView, "onLayout", "(ZIIII)V", {JValue(!std::equal(was, was + 4, now)), a[0], a[1], a[2], a[3]});
    put(j, self, "hvm.laidOut", 1);
    return 0;
}

// ------------------------------------------------------------------------------------------------- surfaces ---

struct Surfaces {
    explicit Surfaces(Process&) {}
    struct One { jobject view, holder, surface; std::vector<jobject> callbacks; bool there = false, scaled = false; int32_t w = 0, h = 0, fixedW = 0, fixedH = 0, format = 4, told = 0;
                 jobject bitmap = 0, canvas = 0; int32_t saves = 0; };   // for a game that draws without OpenGL
    std::vector<One> all;                       // under Jni's lock
    std::vector<std::pair<jobject, jobject>> attaching;   // a view and its OnAttachStateChangeListener
    std::vector<jobject> placed, drawing;       // ViewTreeObserver's listeners: after a layout, before a picture
};
Surfaces& surfaces(Jni& j) { return j.proc.service<Surfaces>(); }
Surfaces::One* surfaceBy(Jni& j, jobject handle) {   // the view's, its holder's or its surface's
    for (auto& one : surfaces(j).all) if (one.view == handle || one.holder == handle || one.surface == handle) return &one;
    return nullptr;
}
jobject holderOf(Jni& j, jobject view) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (const auto* one = surfaceBy(j, view)) return one->holder;
    Surfaces::One made{view, j.newObject(kHolder), j.newObject("android/view/Surface"), {}};
    for (const jobject o : {made.view, made.holder, made.surface}) keep(j, o);
    surfaces(j).all.push_back(made);
    return made.holder;
}
void tell(Jni& j, Ctx& x, const Surfaces::One& one, const char* name, const char* sig, std::vector<JValue> args) {
    args.insert(args.begin(), one.holder);
    for (const jobject callback : one.callbacks) run(j, x, callback, "android/view/SurfaceHolder$Callback", name, sig, args);
}
void updateSurfaces(Jni& j, Ctx& x, jobject decor, bool shown) {
    std::vector<Surfaces::One> all;
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        all = surfaces(j).all;
    }
    for (auto& one : all) {
        bool visible = shown && number(j, one.view, "hvm.laidOut");
        jobject top = one.view;
        for (int depth = 0; visible && depth < 200; ++depth) {
            visible = number(j, top, "vis") == 0;
            const jobject above = jobject(get(j, top, "hvm.parent"));
            if (!above) break;
            top = above;
        }
        visible = visible && top == decor;
        const int32_t w = one.fixedW > 0 ? one.fixedW : number(j, one.view, "hvm.right") - number(j, one.view, "hvm.left");
        const int32_t h = one.fixedH > 0 ? one.fixedH : number(j, one.view, "hvm.bottom") - number(j, one.view, "hvm.top");
        visible = visible && w > 0 && h > 0;
        const bool comes = visible && !one.there, goes = !visible && one.there, changes = visible && (comes || w != one.w || h != one.h || one.told != one.format);
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (auto* kept = surfaceBy(j, one.view)) {
                if (!goes) kept->there = visible;
                if (changes) kept->w = w, kept->h = h, kept->told = one.format;
                if (const bool fixed = one.fixedW > 0 && one.fixedH > 0; changes && (fixed || kept->scaled)) kept->scaled = fixed, fixScreenWindow(x.proc, one.fixedW, one.fixedH);
            }
        }
        if (comes) tell(j, x, one, "surfaceCreated", "(Landroid/view/SurfaceHolder;)V", {});
        if (changes) tell(j, x, one, "surfaceChanged", "(Landroid/view/SurfaceHolder;III)V", {uint32_t(one.format), uint32_t(w), uint32_t(h)});
        if (goes) {
            tell(j, x, one, "surfaceDestroyed", "(Landroid/view/SurfaceHolder;)V", {});
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (auto* kept = surfaceBy(j, one.view)) kept->there = false;
            dropSurface(x.proc, one.view);
        }
    }
}
// A Canvas over the surface's picture, which stays from one time to the next. Null while there's no surface.
JValue lockCanvas(Jni& j, Ctx& x, jobject handle, jobject dirty) {
    const std::string kCanvas = "android/graphics/Canvas", kBitmap = "android/graphics/Bitmap";
    Surfaces::One one{};
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (const auto* found = surfaceBy(j, handle)) one = *found;
    }
    if (!one.there || one.saves) return 0;
    auto picture = Dex::pictureFromJni(x.proc, j, one.bitmap);
    if (!picture || picture->image->width != one.w || picture->image->height != one.h) {
        picture = std::make_shared<Dex::Picture>();
        picture->image = std::make_shared<Graphics::Image>();
        picture->image->width = one.w, picture->image->height = one.h;
        picture->image->rgba.resize(size_t(one.w) * size_t(one.h) * 4);
        for (size_t i = 3; i < picture->image->rgba.size(); i += 4) picture->image->rgba[i] = 255;
        picture->alpha = false;
        one.bitmap = Dex::bitmapFromJni(x.proc, j, std::move(picture));
        if (!one.bitmap || !Dex::instantiateFromJni(j, x, kCanvas, "(Landroid/graphics/Bitmap;)V", {one.bitmap}, one.canvas)) return 0;
        if (Dex::pendingException(x.proc)) throw Thrown{};
        keep(j, one.bitmap), keep(j, one.canvas);
    }
    one.saves = int32_t(run(j, x, one.canvas, kCanvas, "save", "()I"));
    if (dirty) run(j, x, one.canvas, kCanvas, "clipRect", "(Landroid/graphics/Rect;)Z", {dirty});
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (auto* kept = surfaceBy(j, handle)) kept->bitmap = one.bitmap, kept->canvas = one.canvas, kept->saves = one.saves;
    return one.canvas;
}
Place placeOf(Jni& j, jobject view) {
    const auto [left, top] = positionInWindow(j, view);
    return {left, top, number(j, view, "hvm.right") - number(j, view, "hvm.left"), number(j, view, "hvm.bottom") - number(j, view, "hvm.top")};
}
JValue postCanvas(Jni& j, Ctx& x, jobject handle) {
    Surfaces::One one{};
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (auto* found = surfaceBy(j, handle)) one = *found, found->saves = 0;
    }
    if (!one.saves) throw Dex::JavaException{u"Ljava/lang/IllegalStateException;", 0, u"Surface was not locked"};
    run(j, x, one.canvas, "android/graphics/Canvas", "restoreToCount", "(I)V", {uint32_t(one.saves)});
    const Place place = placeOf(j, one.view);
    if (const auto picture = Dex::pictureFromJni(x.proc, j, one.bitmap); picture && one.there && place.w > 0 && place.h > 0) showSurface(x.proc, one.view, *picture->image, place);
    return 0;
}
void attach(Jni& j, Ctx& x, jobject view) {   // new in the window: parents first
    if (!get(j, view, "hvm.attached")) {
        put(j, view, "hvm.attached", 1);
        run(j, x, view, kView, "onAttachedToWindow", "()V");
        std::vector<std::pair<jobject, jobject>> all;
        { std::lock_guard<std::recursive_mutex> lk(j.mu); all = surfaces(j).attaching; }
        for (const auto& [of, listener] : all)
            if (of == view) run(j, x, listener, "android/view/View$OnAttachStateChangeListener", "onViewAttachedToWindow", "(Landroid/view/View;)V", {view});
    }
    for (const jobject child : childrenOf(j, view)) attach(j, x, child);
}

// -------------------------------------------------------------------------------------------------- touches ---

struct Motion {
    uint32_t action = 0;                                  // without the finger's place in the list
    size_t index = 0;                                     // of the finger that came or went
    struct Finger { uint32_t id; float x, y; };
    std::vector<Finger> fingers;
    float dx = 0, dy = 0;                                 // from the view to the screen
    uint64_t time = 0, down = 0;
};
Motion read(Jni& j, jobject event) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    Motion m;
    JObject* o = j.get(event);
    if (!o) return m;
    auto& f = o->fields;
    m.action = uint32_t(f["action"]) & 0xFF, m.index = uint32_t(f["action"]) >> 8 & 0xFF;
    const size_t count = std::max<size_t>(1, size_t(f["count"]));
    for (size_t i = 0; i < count; ++i) {
        const std::string n = i ? std::to_string(i) : "";
        m.fingers.push_back({uint32_t(f["id" + n]), asFloat(f["x" + n]), asFloat(f["y" + n])});
    }
    m.dx = asFloat(f["hvm.dx"]), m.dy = asFloat(f["hvm.dy"]), m.time = f["time"], m.down = f["hvm.down"];
    return m;
}
jobject write(Jni& j, const Motion& m) {
    const jobject made = j.newObject(kEvent);
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    auto& f = j.get(made)->fields;
    f["action"] = m.action | (m.action == 5 || m.action == 6 ? uint32_t(m.index) << 8 : 0), f["count"] = m.fingers.size();
    for (size_t i = 0; i < m.fingers.size(); ++i) {
        const std::string n = i ? std::to_string(i) : "";
        f["id" + n] = m.fingers[i].id, f["x" + n] = jfloat(m.fingers[i].x), f["y" + n] = jfloat(m.fingers[i].y);
    }
    f["hvm.dx"] = jfloat(m.dx), f["hvm.dy"] = jfloat(m.dy), f["time"] = m.time, f["hvm.down"] = m.down;
    return made;
}
// What a child sees of it: its own fingers only, from its own corner.
Motion partOf(Jni& j, jobject parent, jobject child, const Motion& all, uint32_t ids) {
    Motion m = all;
    m.fingers.clear(), m.index = 0;
    const float dx = float(number(j, child, "hvm.left") - number(j, parent, "hvm.scrollX")), dy = float(number(j, child, "hvm.top") - number(j, parent, "hvm.scrollY"));
    bool acts = false;
    for (size_t i = 0; i < all.fingers.size(); ++i) {
        const auto& one = all.fingers[i];
        if (!(ids >> (one.id & 31) & 1)) continue;
        if (i == all.index) acts = true, m.index = m.fingers.size();
        m.fingers.push_back({one.id, one.x - dx, one.y - dy});
    }
    m.dx += dx, m.dy += dy;
    if (all.action == 5 || all.action == 6) m.action = !acts ? 2 : m.fingers.size() == 1 ? all.action - 5 : all.action;
    return m;
}
bool send(Jni& j, Ctx& x, jobject to, const Motion& m, const char* name = "dispatchTouchEvent") {
    const jobject event = write(j, m);
    const JValue taken = run(j, x, to, kView, name, "(Landroid/view/MotionEvent;)Z", {event});
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (const JObject* o = j.get(event); o && !o->permanent) j.remove(event);
    }
    return taken & 1;
}
bool touchSelf(Jni& j, Ctx& x, jobject self, jobject event) {
    const jobject listener = jobject(get(j, self, "hvm.touchListener"));
    if (listener && !get(j, self, "hvm.disabled") &&
        run(j, x, listener, "android/view/View$OnTouchListener", "onTouch", "(Landroid/view/View;Landroid/view/MotionEvent;)Z", {self, event}) & 1) return true;
    return run(j, x, self, kView, "onTouchEvent", "(Landroid/view/MotionEvent;)Z", {event}) & 1;
}
struct Targets {
    explicit Targets(Process&) {}
    struct One { jobject view; uint32_t ids; };
    std::unordered_map<jobject, std::vector<One>> of;   // the main thread's only
    std::set<jobject> leaveAlone;                       // requestDisallowInterceptTouchEvent
};
bool touchGroup(Jni& j, Ctx& x, jobject self, jobject event) {
    auto& state = x.proc.service<Targets>();
    const Motion m = read(j, event);
    const bool starts = m.action == 0, comes = starts || m.action == 5, ends = m.action == 1 || m.action == 3;
    if (starts) state.of.erase(self), state.leaveAlone.erase(self);
    auto targets = state.of[self];
    bool takes = targets.empty() && !starts;
    if (!takes && !state.leaveAlone.contains(self))
        takes = run(j, x, self, kGroup, "onInterceptTouchEvent", "(Landroid/view/MotionEvent;)Z", {event}) & 1;
    if (takes && !targets.empty()) {
        for (const auto& one : targets) {
            Motion cancel = partOf(j, self, one.view, m, one.ids);
            cancel.action = 3;
            if (!cancel.fingers.empty()) send(j, x, one.view, cancel);
        }
        state.of[self].clear();
        return true;
    }
    bool taken = false, sent = false;
    if (comes && !takes && m.index < m.fingers.size()) {
        const auto finger = m.fingers[m.index];
        const auto children = childrenOf(j, self);
        for (size_t i = children.size(); i-- && !sent;) {
            const jobject child = children[i];
            const float px = finger.x + float(number(j, self, "hvm.scrollX")), py = finger.y + float(number(j, self, "hvm.scrollY"));
            if (number(j, child, "vis") || px < float(number(j, child, "hvm.left")) || px >= float(number(j, child, "hvm.right")) || py < float(number(j, child, "hvm.top")) || py >= float(number(j, child, "hvm.bottom"))) continue;
            const auto old = std::find_if(targets.begin(), targets.end(), [&](const auto& one) { return one.view == child; });
            if (old != targets.end()) { old->ids |= 1u << (finger.id & 31); break; }   // its second finger goes with the rest below
            if (send(j, x, child, partOf(j, self, child, m, 1u << (finger.id & 31)))) {
                targets.push_back({child, 1u << (finger.id & 31)});
                taken = sent = true;
            }
        }
        if (!sent && !targets.empty() && std::none_of(targets.begin(), targets.end(), [&](const auto& one) { return one.ids >> (finger.id & 31) & 1; }))
            targets.back().ids |= 1u << (finger.id & 31);   // nobody's: to who was touched last
    }
    if (targets.empty()) {
        taken = touchSelf(j, x, self, event);
    } else {
        for (const auto& one : targets) {
            if (sent && one.view == targets.back().view) continue;   // has it already
            const Motion part = partOf(j, self, one.view, m, one.ids);
            if (!part.fingers.empty() && !get(j, one.view, "hvm.gone")) taken = send(j, x, one.view, part) || taken;
        }
    }
    if (m.action == 6 && m.index < m.fingers.size()) {
        for (auto& one : targets) one.ids &= ~(1u << (m.fingers[m.index].id & 31));
        std::erase_if(targets, [](const auto& one) { return !one.ids; });
    }
    if (ends) state.of.erase(self), state.leaveAlone.erase(self);
    else state.of[self] = targets;
    return taken;
}
bool clickable(Jni& j, jobject self) {
    const int32_t said = number(j, self, "hvm.clickable");
    if (said) return said == 1;
    const std::string cls = classOf(j, self);
    for (const char* kind : {"android/widget/Button", "android/widget/ImageButton", "android/widget/EditText", "android/widget/AbsSeekBar"}) if (isA(j, cls, kind)) return true;
    return get(j, self, "hvm.onClick") != 0;
}
bool click(Jni& j, Ctx& x, jobject self) {
    if (const jobject listener = jobject(get(j, self, "hvm.clickListener"))) {
        run(j, x, listener, "android/view/View$OnClickListener", "onClick", "(Landroid/view/View;)V", {self});
        return true;
    }
    if (const jobject name = jobject(get(j, self, "hvm.onClick"))) {   // android:onClick="play": the activity's own method
        const jobject context = jobject(get(j, self, "hvm.context"));
        run(j, x, context, classOf(j, context), j.string(name).c_str(), "(Landroid/view/View;)V", {self});
        return true;
    }
    return false;
}

void setChecked(Jni& j, Ctx& x, jobject self, bool on) {
    if ((get(j, self, "hvm.checked") != 0) == on) return;
    put(j, self, "hvm.checked", on), views(j).draw = true;
    if (const jobject listener = jobject(get(j, self, "hvm.checkListener")))
        run(j, x, listener, "android/widget/CompoundButton$OnCheckedChangeListener", "onCheckedChanged", "(Landroid/widget/CompoundButton;Z)V", {self, on});
}

void registerTouches(Jni& j) {
    const std::string activity = "android/app/Activity", window = "android/view/Window";
    method(j, activity, "dispatchTouchEvent", "(Landroid/view/MotionEvent;)Z", [activity](Jni& j, Ctx& x, jobject self, const auto& a) {
        if (read(j, jobject(a[0])).action == 0) run(j, x, self, activity, "onUserInteraction", "()V");
        const jobject decor = currentDecor(j);
        if (decor && run(j, x, decor, kView, "dispatchTouchEvent", "(Landroid/view/MotionEvent;)Z", {a[0]}) & 1) return JValue(1);
        return run(j, x, self, activity, "onTouchEvent", "(Landroid/view/MotionEvent;)Z", {a[0]});
    });
    method(j, window, "superDispatchTouchEvent", "(Landroid/view/MotionEvent;)Z", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const jobject decor = currentDecor(j);
        return decor ? run(j, x, decor, kView, "dispatchTouchEvent", "(Landroid/view/MotionEvent;)Z", {a[0]}) : JValue(0);
    });
    method(j, activity, "onUserInteraction", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    method(j, activity, "onTouchEvent", "(Landroid/view/MotionEvent;)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    method(j, kView, "dispatchTouchEvent", "(Landroid/view/MotionEvent;)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) { return JValue(touchSelf(j, x, self, jobject(a[0]))); });
    method(j, kGroup, "dispatchTouchEvent", "(Landroid/view/MotionEvent;)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) { return JValue(touchGroup(j, x, self, jobject(a[0]))); });
    method(j, kGroup, "onInterceptTouchEvent", "(Landroid/view/MotionEvent;)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    method(j, kGroup, "requestDisallowInterceptTouchEvent", "(Z)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        auto& alone = x.proc.service<Targets>().leaveAlone;
        for (int depth = 0; self && depth < 200; ++depth, self = jobject(get(j, self, "hvm.parent"))) a[0] & 1 ? void(alone.insert(self)) : void(alone.erase(self));
        return JValue(0);
    });
    method(j, kView, "onTouchEvent", "(Landroid/view/MotionEvent;)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        if (!clickable(j, self)) return JValue(0);
        if (get(j, self, "hvm.disabled")) return JValue(1);
        const Motion m = read(j, jobject(a[0]));
        const auto& at = m.fingers.front();
        const bool inside = at.x >= -16 && at.y >= -16 && at.x < float(number(j, self, "hvm.right") - number(j, self, "hvm.left") + 16) && at.y < float(number(j, self, "hvm.bottom") - number(j, self, "hvm.top") + 16);
        if (m.action == 1 && get(j, self, "hvm.pressed")) run(j, x, self, kView, "performClick", "()Z");
        const bool pressed = m.action == 0 || (m.action == 2 && inside && get(j, self, "hvm.pressed"));
        if (pressed != (get(j, self, "hvm.pressed") != 0)) put(j, self, "hvm.pressed", pressed), views(j).draw = true;
        return JValue(1);
    });
    method(j, kView, "performClick", "()Z", [](Jni& j, Ctx& x, jobject self, const auto&) { return JValue(click(j, x, self)); });
    method(j, kView, "callOnClick", "()Z", [](Jni& j, Ctx& x, jobject self, const auto&) { return JValue(click(j, x, self)); });
    method(j, kView, "isPressed", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.pressed"); });
    method(j, kView, "setPressed", "(Z)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.pressed", a[0]), views(j).draw = true; return JValue(0); });
    method(j, kView, "setClickable", "(Z)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.clickable", a[0] & 1 ? 1 : 2); return JValue(0); });
    method(j, kView, "isClickable", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(clickable(j, self)); });
    method(j, kView, "hasOnClickListeners", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(get(j, self, "hvm.clickListener") != 0); });
    method(j, kView, "setOnClickListener", "(Landroid/view/View$OnClickListener;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        if (!clickable(j, self)) put(j, self, "hvm.clickable", 1);
        put(j, self, "hvm.clickListener", a[0], true);
        return JValue(0);
    });
    method(j, kView, "setOnTouchListener", "(Landroid/view/View$OnTouchListener;)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.touchListener", a[0], true); return JValue(0); });
    const std::string box = "android/widget/CompoundButton";
    method(j, box, "setChecked", "(Z)V", [](Jni& j, Ctx& x, jobject self, const auto& a) { setChecked(j, x, self, a[0] & 1); return JValue(0); });
    method(j, box, "toggle", "()V", [box](Jni& j, Ctx& x, jobject self, const auto&) { run(j, x, self, box, "setChecked", "(Z)V", {get(j, self, "hvm.checked") == 0}); return JValue(0); });
    method(j, box, "performClick", "()Z", [box](Jni& j, Ctx& x, jobject self, const auto&) { run(j, x, self, box, "toggle", "()V"); return JValue(click(j, x, self)); });
    method(j, "android/widget/RadioButton", "toggle", "()V", [box](Jni& j, Ctx& x, jobject self, const auto&) {   // only on; the others of its group go off
        if (get(j, self, "hvm.checked")) return JValue(0);
        for (const jobject other : childrenOf(j, jobject(get(j, self, "hvm.parent")))) if (other != self && isA(j, classOf(j, other), "android/widget/RadioButton")) run(j, x, other, box, "setChecked", "(Z)V", {0});
        run(j, x, self, box, "setChecked", "(Z)V", {1});
        return JValue(0);
    });
    method(j, box, "setOnCheckedChangeListener", "(Landroid/widget/CompoundButton$OnCheckedChangeListener;)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.checkListener", a[0], true); return JValue(0); });

    // Events of several fingers.
    const auto finger = [](const std::vector<JValue>& a, const Motion& m) -> const Motion::Finger& {
        const size_t i = a.empty() ? 0 : uint32_t(a[0]);
        if (i >= m.fingers.size()) throw Dex::JavaException{u"Ljava/lang/IllegalArgumentException;", 0, u"pointerIndex out of range"};
        return m.fingers[i];
    };
    method(j, kEvent, "getPointerCount", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(read(j, self).fingers.size()); });
    method(j, kEvent, "getActionIndex", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(read(j, self).index); });
    method(j, kEvent, "getPointerId", "(I)I", [finger](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(finger(a, read(j, self)).id); });
    method(j, kEvent, "findPointerIndex", "(I)I", [](Jni& j, Ctx&, jobject self, const auto& a) {
        const Motion m = read(j, self);
        for (size_t i = 0; i < m.fingers.size(); ++i) if (m.fingers[i].id == uint32_t(a[0])) return JValue(i);
        return JValue(uint32_t(-1));
    });
    for (const char* sig : {"()F", "(I)F"}) {
        method(j, kEvent, "getX", sig, [finger](Jni& j, Ctx&, jobject self, const auto& a) { return jfloat(finger(a, read(j, self)).x); });
        method(j, kEvent, "getY", sig, [finger](Jni& j, Ctx&, jobject self, const auto& a) { return jfloat(finger(a, read(j, self)).y); });
        method(j, kEvent, "getRawX", sig, [finger](Jni& j, Ctx&, jobject self, const auto& a) { const Motion m = read(j, self); return jfloat(finger(a, m).x + m.dx); });
        method(j, kEvent, "getRawY", sig, [finger](Jni& j, Ctx&, jobject self, const auto& a) { const Motion m = read(j, self); return jfloat(finger(a, m).y + m.dy); });
    }
    method(j, kEvent, "actionToString", "(I)Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto& a) {
        static constexpr const char* kNames[] = {"ACTION_DOWN", "ACTION_UP", "ACTION_MOVE", "ACTION_CANCEL", "ACTION_OUTSIDE", "ACTION_POINTER_DOWN", "ACTION_POINTER_UP"};
        const uint32_t action = uint32_t(a[0]) & 0xFF, index = uint32_t(a[0]) >> 8 & 0xFF;
        return JValue(j.newString(action > 6 ? std::to_string(uint32_t(a[0])) : std::string(kNames[action]) + (action > 4 ? "(" + std::to_string(index) + ")" : "")));
    });
    method(j, kEvent, "getDownTime", "()J", [](Jni& j, Ctx&, jobject self, const auto&) { const Motion m = read(j, self); return JValue(m.down ? m.down : m.time); });
    const auto moved = [](Jni& j, jobject self, float dx, float dy) {
        const Motion m = read(j, self);
        for (size_t i = 0; i < m.fingers.size(); ++i) {
            const std::string n = i ? std::to_string(i) : "";
            put(j, self, ("x" + n).c_str(), jfloat(m.fingers[i].x + dx)), put(j, self, ("y" + n).c_str(), jfloat(m.fingers[i].y + dy));
        }
        put(j, self, "hvm.dx", jfloat(m.dx - dx)), put(j, self, "hvm.dy", jfloat(m.dy - dy));
    };
    method(j, kEvent, "offsetLocation", "(FF)V", [moved](Jni& j, Ctx&, jobject self, const auto& a) { moved(j, self, asFloat(a[0]), asFloat(a[1])); return JValue(0); });
    method(j, kEvent, "setLocation", "(FF)V", [moved](Jni& j, Ctx&, jobject self, const auto& a) {
        const Motion m = read(j, self);
        moved(j, self, asFloat(a[0]) - m.fingers.front().x, asFloat(a[1]) - m.fingers.front().y);
        return JValue(0);
    });
    method(j, kEvent, "setAction", "(I)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "action", a[0]); return JValue(0); });
    method(j, kEvent, "obtain", "(JJIFFI)Landroid/view/MotionEvent;", [](Jni& j, Ctx&, jobject, const auto& a) {
        Motion m;
        m.down = a[0], m.time = a[1], m.action = uint32_t(a[2]) & 0xFF, m.index = uint32_t(a[2]) >> 8 & 0xFF, m.fingers = {{0, asFloat(a[3]), asFloat(a[4])}};
        return JValue(write(j, m));
    });
    j.method(kEvent, "obtainNoHistory", "(Landroid/view/MotionEvent;)Landroid/view/MotionEvent;", j.impls.at(kEvent + ".obtain(Landroid/view/MotionEvent;)Landroid/view/MotionEvent;"));
}

// VelocityTracker and ViewConfiguration (160 dots for an inch: 2 pixels for each of Android's units).
struct Speeds {
    explicit Speeds(Process&) {}
    struct Sample { uint64_t time; std::vector<Motion::Finger> fingers; };
    struct One { std::vector<Sample> samples; std::map<uint32_t, std::pair<float, float>> found; uint32_t active = 0; };
    std::map<jobject, One> of;   // under Jni's lock
};
void registerSpeeds(Jni& j) {
    const std::string tracker = "android/view/VelocityTracker", config = "android/view/ViewConfiguration";
    j.superclasses[tracker] = j.superclasses[config] = "java/lang/Object";
    const auto add = [&](const char* name, const std::string& sig, auto work) {
        j.method(tracker, name, sig, [work](Jni& j, Ctx& x, jobject self, const std::vector<JValue>& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            return JValue(work(j, x.proc.service<Speeds>().of[self], a));
        });
    };
    using One = Speeds::One;
    using Args = std::vector<JValue>;
    j.method(tracker, "obtain", "()Landroid/view/VelocityTracker;", [tracker](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newObject(tracker)); });
    add("clear", "()V", [](Jni&, One& one, const Args&) { return one = {}, 0; });
    j.method(tracker, "recycle", "()V", [](Jni& j, Ctx& x, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        x.proc.service<Speeds>().of.erase(self);
        return JValue(0);
    });
    add("addMovement", "(Landroid/view/MotionEvent;)V", [](Jni& j, One& one, const Args& a) {
        const Motion m = read(j, jobject(a[0]));
        if (m.action == 0) one = {};
        if (m.fingers.empty() || m.action == 1 || m.action == 6) return 0;   // where a finger leaves says nothing new
        one.active = m.fingers[m.index < m.fingers.size() ? m.index : 0].id;
        one.samples.push_back({m.time, m.fingers});
        if (one.samples.size() > 20) one.samples.erase(one.samples.begin());
        return 0;
    });
    const auto compute = [](Jni&, One& one, const Args& a) {   // the line through the last 100 ms, by least squares
        one.found.clear();
        if (one.samples.empty()) return 0;
        const float units = float(int32_t(a[0])), most = a.size() > 1 ? asFloat(a[1]) : 1e9f;
        const uint64_t last = one.samples.back().time;
        for (const auto& finger : one.samples.back().fingers) {
            double n = 0, t = 0, tt = 0, x = 0, y = 0, tx = 0, ty = 0;
            for (const auto& sample : one.samples) {
                if (last - sample.time > 100) continue;
                for (const auto& at : sample.fingers) {
                    if (at.id != finger.id) continue;
                    const double when = double(sample.time) - double(last);
                    ++n, t += when, tt += when * when, x += at.x, y += at.y, tx += when * at.x, ty += when * at.y;
                }
            }
            const double under = n * tt - t * t;
            const auto speed = [&](double sum, double product) { return under > 0 ? std::clamp(float((n * product - t * sum) / under) * units, -most, most) : 0.0f; };
            one.found[finger.id] = {speed(x, tx), speed(y, ty)};
        }
        return 0;
    };
    add("computeCurrentVelocity", "(I)V", compute);
    add("computeCurrentVelocity", "(IF)V", compute);
    for (const char* sig : {"()F", "(I)F"}) {
        const auto of = [](const One& one, const Args& a) {
            const auto at = one.found.find(a.empty() ? one.active : uint32_t(a[0]));
            return at == one.found.end() ? std::pair{0.0f, 0.0f} : at->second;
        };
        add("getXVelocity", sig, [of](Jni&, One& one, const Args& a) { return jfloat(of(one, a).first); });
        add("getYVelocity", sig, [of](Jni&, One& one, const Args& a) { return jfloat(of(one, a).second); });
    }
    j.method(config, "get", "(Landroid/content/Context;)Landroid/view/ViewConfiguration;", [config](Jni& j, Ctx&, jobject, const auto&) { return JValue(singleton(j, config)); });
    for (const auto& [name, value] : std::initializer_list<std::pair<const char*, uint32_t>>{   // the scaled ones in pixels, the old static ones as they were
             {"getScaledTouchSlop", 16}, {"getScaledPagingTouchSlop", 32}, {"getScaledDoubleTapSlop", 200}, {"getScaledDoubleTapTouchSlop", 16}, {"getScaledEdgeSlop", 24}, {"getScaledWindowTouchSlop", 32},
             {"getScaledMinimumFlingVelocity", 100}, {"getScaledMaximumFlingVelocity", 8000}, {"getScaledScrollBarSize", 20}, {"getScaledFadingEdgeLength", 24}, {"getScaledOverscrollDistance", 0},
             {"getScaledOverflingDistance", 12}, {"getScaledMaximumDrawingCacheSize", 1136 * 640 * 4},
             {"getTouchSlop", 8}, {"getDoubleTapSlop", 100}, {"getEdgeSlop", 12}, {"getWindowTouchSlop", 16}, {"getMinimumFlingVelocity", 50}, {"getMaximumFlingVelocity", 4000},
             {"getTapTimeout", 180}, {"getJumpTapTimeout", 500}, {"getDoubleTapTimeout", 300}, {"getLongPressTimeout", 500}, {"getPressedStateDuration", 125}, {"getKeyRepeatTimeout", 500},
             {"getKeyRepeatDelay", 50}, {"getScrollBarSize", 10}, {"getScrollBarFadeDuration", 250}, {"getScrollDefaultDelay", 300}, {"getFadingEdgeLength", 12}})
        j.method(config, name, "()I", [value = value](Jni&, Ctx&, jobject, const auto&) { return JValue(value); });
    j.method(config, "getScrollFriction", "()F", [](Jni&, Ctx&, jobject, const auto&) { return jfloat(0.015f); });
    j.method(config, "hasPermanentMenuKey", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
}

void registerPlacing(Jni& j) {
    const auto nothing = [](Jni&, Ctx&, jobject, const std::vector<JValue>&) { return JValue(0); };
    method(j, kView, "measure", "(II)V", [](Jni& j, Ctx& x, jobject self, const auto& a) { measure(j, x, self, uint32_t(a[0]), uint32_t(a[1])); return JValue(0); });
    method(j, kView, "onMeasure", "(II)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {   // as much as it may have
        const auto own = [&](uint32_t s, const char* least) { return modeOf(s) == kUnspecified ? number(j, self, least) : sizeOf(s); };
        measured(j, x, self, own(uint32_t(a[0]), "hvm.minWidth"), own(uint32_t(a[1]), "hvm.minHeight"));
        return JValue(0);
    });
    method(j, kView, "layout", "(IIII)V", place);
    method(j, kView, "onLayout", "(ZIIII)V", nothing);
    method(j, kView, "onSizeChanged", "(IIII)V", nothing);
    method(j, kView, "onAttachedToWindow", "()V", nothing);
    method(j, kView, "onDetachedFromWindow", "()V", nothing);
    method(j, "android/widget/FrameLayout", "onMeasure", "(II)V", measureFrame);
    method(j, "android/widget/FrameLayout", "onLayout", "(ZIIII)V", layoutFrame);
    method(j, "android/widget/LinearLayout", "onMeasure", "(II)V", measureLinear);
    method(j, "android/widget/LinearLayout", "onLayout", "(ZIIII)V", layoutLinear);
    method(j, "android/widget/RelativeLayout", "onMeasure", "(II)V", measureRelative);
    method(j, "android/widget/RelativeLayout", "onLayout", "(ZIIII)V", layoutRelative);
    for (const char* cls : {"android/widget/ScrollView", "android/widget/HorizontalScrollView"}) method(j, cls, "onMeasure", "(II)V", measureScroll);
    method(j, "android/widget/TextView", "onMeasure", "(II)V", measureText);
    method(j, "android/widget/ImageView", "onMeasure", "(II)V", measureImage);

    for (const auto& [name, field] : std::initializer_list<std::pair<const char*, const char*>>{
             {"getLeft", "hvm.left"}, {"getTop", "hvm.top"}, {"getRight", "hvm.right"}, {"getBottom", "hvm.bottom"}, {"getMeasuredWidth", "hvm.measuredW"}, {"getMeasuredHeight", "hvm.measuredH"},
             {"getPaddingLeft", "hvm.padLeft"}, {"getPaddingTop", "hvm.padTop"}, {"getPaddingRight", "hvm.padRight"}, {"getPaddingBottom", "hvm.padBottom"},
             {"getScrollX", "hvm.scrollX"}, {"getScrollY", "hvm.scrollY"}, {"getSuggestedMinimumWidth", "hvm.minWidth"}, {"getSuggestedMinimumHeight", "hvm.minHeight"}})
        j.method(kView, name, "()I", [field = field](Jni& j, Ctx&, jobject self, const auto&) { return JValue(uint32_t(number(j, self, field))); });
    j.method(kView, "getWidth", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(uint32_t(number(j, self, "hvm.right") - number(j, self, "hvm.left"))); });
    j.method(kView, "getHeight", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(uint32_t(number(j, self, "hvm.bottom") - number(j, self, "hvm.top"))); });
    j.method(kView, "getAlpha", "()F", [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.alphaSet") ? get(j, self, "hvm.alpha") : jfloat(1); });
    j.method(kView, "setAlpha", "(F)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.alphaSet", 1), put(j, self, "hvm.alpha", a[0]), views(j).draw = true; return JValue(0); });
    const std::string attachSig = "(Landroid/view/View$OnAttachStateChangeListener;)V";
    j.method(kView, "addOnAttachStateChangeListener", attachSig, [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        keep(j, jobject(a[0])), surfaces(j).attaching.emplace_back(self, jobject(a[0]));
        return JValue(0);
    });
    j.method(kView, "removeOnAttachStateChangeListener", attachSig, [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        std::erase(surfaces(j).attaching, std::pair{self, jobject(a[0])});
        return JValue(0);
    });
    j.method(kView, "isLaidOut", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.laidOut"); });
    j.method(kView, "isAttachedToWindow", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.attached"); });
    j.method(kView, "setPadding", "(IIII)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        size_t side = 0;
        for (const char* field : {"hvm.padLeft", "hvm.padTop", "hvm.padRight", "hvm.padBottom"}) change(j, self, field, a[side++]);
        return JValue(0);
    });
    for (const auto& [name, field] : {std::pair{"setMinimumWidth", "hvm.minWidth"}, {"setMinimumHeight", "hvm.minHeight"}})
        j.method(kView, name, "(I)V", [field = field](Jni& j, Ctx&, jobject self, const auto& a) { change(j, self, field, a[0]); return JValue(0); });
    j.method(kView, "scrollTo", "(II)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.scrollX", a[0]), put(j, self, "hvm.scrollY", a[1]); views(j).draw = true; return JValue(0); });
    j.method(kView, "setVisibility", "(I)V", [](Jni& j, Ctx&, jobject self, const auto& a) { change(j, self, "vis", a[0]); return JValue(0); });
    for (const char* name : {"requestLayout", "forceLayout"}) j.method(kView, name, "()V", [](Jni& j, Ctx&, jobject, const auto&) { views(j).layout = true; return JValue(0); });
    for (const char* name : {"invalidate", "postInvalidate"}) j.method(kView, name, "()V", [](Jni& j, Ctx&, jobject, const auto&) { views(j).draw = true; return JValue(0); });
    for (const char* name : {"getLocationOnScreen", "getLocationInWindow"})
        j.method(kView, name, "([I)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
            const auto [left, top] = positionInWindow(j, self);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* out = j.get(jobject(a[0]));
            if (!out || out->data.size() < 8) throw Dex::JavaException{u"Ljava/lang/IllegalArgumentException;", 0, u"location must be an array of two integers"};
            std::memcpy(out->data.data(), &left, 4), std::memcpy(out->data.data() + 4, &top, 4);
            return JValue(0);
        });
    for (const auto& [name, zero] : {std::pair{"getHitRect", false}, {"getDrawingRect", true}})
        j.method(kView, name, "(Landroid/graphics/Rect;)V", [zero = zero](Jni& j, Ctx& x, jobject self, const auto& a) {
            const int32_t l = number(j, self, "hvm.left"), t = number(j, self, "hvm.top"), r = number(j, self, "hvm.right"), b = number(j, self, "hvm.bottom");
            for (const auto& [side, value] : {std::pair{"left", zero ? 0 : l}, {"top", zero ? 0 : t}, {"right", zero ? r - l : r}, {"bottom", zero ? b - t : b}})
                putNumber(j, x, jobject(a[0]), "android/graphics/Rect", side, value);
            return JValue(0);
        });
    j.method("android/view/View$MeasureSpec", "makeMeasureSpec", "(II)I", [](Jni&, Ctx&, jobject, const auto& a) { return JValue(spec(int32_t(a[0]), uint32_t(a[1]))); });
    for (const char* name : {"resolveSize", "getDefaultSize"})
        j.method(kView, name, "(II)I", [fill = name[0] == 'g'](Jni&, Ctx&, jobject, const auto& a) {
            const uint32_t s = uint32_t(a[1]);
            return JValue(uint32_t(fill ? (modeOf(s) == kUnspecified ? int32_t(a[0]) : sizeOf(s)) : resolved(int32_t(a[0]), s)));
        });
    j.method(kGroup, "getChildMeasureSpec", "(III)I", [](Jni&, Ctx&, jobject, const auto& a) { return JValue(childSpec(uint32_t(a[0]), int32_t(a[1]), int32_t(a[2]))); });
    method(j, kGroup, "measureChildWithMargins", "(Landroid/view/View;IIII)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        const auto pad = paddingOf(j, self);
        measureChild(j, x, jobject(a[0]), uint32_t(a[1]), pad.left + pad.right + int32_t(a[2]), uint32_t(a[3]), pad.top + pad.bottom + int32_t(a[4]));
        return JValue(0);
    });
    const auto plain = [](Jni& j, Ctx& x, jobject self, jobject child, uint32_t w, uint32_t h) {   // margins are not its business
        const auto pad = paddingOf(j, self);
        const auto p = paramsOf(j, child);
        run(j, x, child, kView, "measure", "(II)V", {childSpec(w, pad.left + pad.right, p.width), childSpec(h, pad.top + pad.bottom, p.height)});
    };
    method(j, kGroup, "measureChild", "(Landroid/view/View;II)V", [plain](Jni& j, Ctx& x, jobject self, const auto& a) { plain(j, x, self, jobject(a[0]), uint32_t(a[1]), uint32_t(a[2])); return JValue(0); });
    method(j, kGroup, "measureChildren", "(II)V", [plain](Jni& j, Ctx& x, jobject self, const auto& a) {
        for (const jobject child : childrenOf(j, self)) if (!gone(j, child)) plain(j, x, self, child, uint32_t(a[0]), uint32_t(a[1]));
        return JValue(0);
    });
    const std::string linear = "android/widget/LinearLayout";
    j.method(linear, "setOrientation", "(I)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.orientation", a[0] + 1); views(j).layout = true; return JValue(0); });
    j.method(linear, "getOrientation", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(number(j, self, "hvm.orientation") == 2); });
    for (const char* cls : {"android/widget/LinearLayout", "android/widget/RelativeLayout", "android/widget/TextView"})
        j.method(cls, "setGravity", "(I)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.gravity", a[0]); views(j).layout = true; return JValue(0); });
    for (const char* cls : {"android/widget/TableLayout", "android/widget/RadioGroup"}) {   // stand upright unless told otherwise
        j.method(cls, "onMeasure", "(II)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
            if (!get(j, self, "hvm.orientation")) put(j, self, "hvm.orientation", 2);
            return j.impls.at("android/widget/LinearLayout.onMeasure(II)V")(j, x, self, a);
        });
    }
}

void registerSurfaces(Jni& j) {
    j.superclasses[kHolder] = j.superclasses["android/view/Surface"] = j.superclasses[kObserver] = "java/lang/Object";
    j.method(kSurfaceView, "getHolder", "()Landroid/view/SurfaceHolder;", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(holderOf(j, self)); });
    const auto change = [&j](const char* name, const char* sig, auto work) {
        j.method(kHolder, name, sig, [work](Jni& j, Ctx&, jobject self, const std::vector<JValue>& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            auto* one = surfaceBy(j, self);
            return one ? JValue(work(j, *one, a)) : JValue(0);
        });
    };
    using One = Surfaces::One;
    using Args = std::vector<JValue>;
    change("addCallback", "(Landroid/view/SurfaceHolder$Callback;)V", [](Jni& j, One& one, const Args& a) {
        if (a[0] && std::find(one.callbacks.begin(), one.callbacks.end(), jobject(a[0])) == one.callbacks.end()) one.callbacks.push_back(jobject(a[0])), keep(j, jobject(a[0]));
        return 0;
    });
    change("removeCallback", "(Landroid/view/SurfaceHolder$Callback;)V", [](Jni&, One& one, const Args& a) { return std::erase(one.callbacks, jobject(a[0])), 0; });
    change("getSurface", "()Landroid/view/Surface;", [](Jni&, One& one, const Args&) { return one.surface; });
    change("isCreating", "()Z", [](Jni&, One&, const Args&) { return 0; });
    change("setFormat", "(I)V", [](Jni& j, One& one, const Args& a) { one.format = int32_t(a[0]) > 0 ? int32_t(a[0]) : a[0] == uint32_t(-1) ? 4 : 1; views(j).draw = true; return 0; });   // OPAQUE is RGB_565
    change("setFixedSize", "(II)V", [](Jni& j, One& one, const Args& a) { one.fixedW = int32_t(a[0]), one.fixedH = int32_t(a[1]); views(j).draw = true; return 0; });
    change("setSizeFromLayout", "()V", [](Jni& j, One& one, const Args&) { one.fixedW = one.fixedH = 0; views(j).draw = true; return 0; });
    j.method(kHolder, "getSurfaceFrame", "()Landroid/graphics/Rect;", [](Jni& j, Ctx& x, jobject self, const auto&) {
        int32_t w = 0, h = 0;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (const auto* one = surfaceBy(j, self)) w = one->w, h = one->h;
        }
        return JValue(newRect(j, x, 0, 0, w, h));
    });
    const std::string canvas = "Landroid/graphics/Canvas;", area = "(Landroid/graphics/Rect;)";
    method(j, kHolder, "lockCanvas", ("()" + canvas).c_str(), [](Jni& j, Ctx& x, jobject self, const auto&) { return lockCanvas(j, x, self, 0); });
    method(j, kHolder, "unlockCanvasAndPost", ("(" + canvas + ")V").c_str(), [](Jni& j, Ctx& x, jobject self, const auto&) { return postCanvas(j, x, self); });
    method(j, "android/view/Surface", "unlockCanvasAndPost", ("(" + canvas + ")V").c_str(), [](Jni& j, Ctx& x, jobject self, const auto&) { return postCanvas(j, x, self); });
    for (const std::string& cls : {kHolder, std::string("android/view/Surface")})
        method(j, cls, "lockCanvas", (area + canvas).c_str(), [](Jni& j, Ctx& x, jobject self, const auto& a) { return lockCanvas(j, x, self, jobject(a[0])); });
    j.method("android/view/Surface", "isValid", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        for (const auto& one : surfaces(j).all) if (one.surface == self) return JValue(one.there);
        return JValue(1);   // an engine driver's own: the screen
    });
    j.method(kObserver, "isAlive", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
    for (const auto& [kind, after] : {std::pair{"OnGlobalLayout", true}, {"OnPreDraw", false}, {"OnDraw", false}}) {
        const std::string sig = std::string("(Landroid/view/ViewTreeObserver$") + kind + "Listener;)V", name = std::string(kind) + "Listener";
        const auto list = [after = after](Jni& j) -> std::vector<jobject>& { return after ? surfaces(j).placed : surfaces(j).drawing; };
        j.method(kObserver, "add" + name, sig, [list](Jni& j, Ctx&, jobject, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            keep(j, jobject(a[0])), list(j).push_back(jobject(a[0])), views(j).draw = true;
            return JValue(0);
        });
        for (const std::string& old : {"remove" + name, "remove" + name.substr(2)})   // removeGlobalOnLayoutListener was its first name
            j.method(kObserver, old == "removeGlobalLayoutListener" ? "removeGlobalOnLayoutListener" : old, sig, [list](Jni& j, Ctx&, jobject, const auto& a) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                std::erase(list(j), jobject(a[0]));
                return JValue(0);
            });
    }
}

} // namespace

void updateViews(Jni& j, Ctx& x, int width, int height) {
    const jobject decor = currentDecor(j);
    auto& wanted = views(j);
    try {
        if (decor && wanted.layout.exchange(false)) {
            attach(j, x, decor);
            struct Placing { std::atomic<bool>& on; ~Placing() { on = false; } } placing{wanted.placing};
            wanted.placing = true;
            measure(j, x, decor, spec(width, kExactly), spec(height, kExactly));
            layout(j, x, decor, 0, 0, width, height);
            wanted.placing = false;
            wanted.draw = true;
            // As in Android: who asks while the window is being placed gets one more time, and not one in every frame from then on.
            wanted.placedAgain = wanted.layout && !wanted.placedAgain;
            if (!wanted.placedAgain) wanted.layout = false;
            std::vector<jobject> listeners;
            { std::lock_guard<std::recursive_mutex> lk(j.mu); listeners = surfaces(j).placed; }
            for (const jobject one : listeners) run(j, x, one, "android/view/ViewTreeObserver$OnGlobalLayoutListener", "onGlobalLayout", "()V");
        }
        if (!wanted.draw.exchange(false)) return;
        if (decor) updateSurfaces(j, x, decor, true);
        std::vector<jobject> listeners;
        { std::lock_guard<std::recursive_mutex> lk(j.mu); listeners = surfaces(j).drawing; }
        for (const jobject one : listeners) {
            if (Dex::isAssignableFromJni(x.proc, classOf(j, one), "android/view/ViewTreeObserver$OnPreDrawListener")) run(j, x, one, "android/view/ViewTreeObserver$OnPreDrawListener", "onPreDraw", "()Z");
            else run(j, x, one, "android/view/ViewTreeObserver$OnDrawListener", "onDraw", "()V");
        }
        if (decor) drawViews(j, x, decor, width, height);
    } catch (const Thrown&) {}   // the caller looks
}
bool surfacePlace(Jni& j, jobject surface, jobject& view, Place& place) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    const auto* one = surfaceBy(j, surface);
    if (!one) return false;
    view = one->view, place = placeOf(j, view);
    return one->there && place.w > 0 && place.h > 0;
}
void dropSurfaces(Jni& j, Ctx& x) {
    try { updateSurfaces(j, x, 0, false); } catch (const Thrown&) {}
    views(j).draw = true;   // they come back with the activity
}

void touchViews(Jni& j, Ctx& x, jobject activity, TouchPhase phase, float px, float py, uint32_t finger) {
    struct Down { explicit Down(Process&) {} std::vector<Motion::Finger> fingers; uint64_t since = 0; };
    auto& down = x.proc.service<Down>();
    Motion m;
    m.time = uint64_t(GuestClock::monotonicNs() / 1000000);
    auto at = std::find_if(down.fingers.begin(), down.fingers.end(), [&](const auto& one) { return one.id == finger; });
    if (at == down.fingers.end()) {
        if (phase != TouchPhase::Began) return;
        at = down.fingers.insert(std::find_if(down.fingers.begin(), down.fingers.end(), [&](const auto& one) { return one.id > finger; }), {finger, px, py});
    }
    at->x = px, at->y = py;
    const bool alone = down.fingers.size() == 1;
    if (phase == TouchPhase::Began && alone) down.since = m.time;
    m.index = size_t(at - down.fingers.begin());
    m.fingers = down.fingers, m.down = down.since;
    m.action = phase == TouchPhase::Began ? (alone ? 0 : 5) : phase == TouchPhase::Moved ? 2 : phase == TouchPhase::Cancelled ? 3 : alone ? 1 : 6;
    if (m.action != 5 && m.action != 6) m.index = 0;
    if (phase == TouchPhase::Cancelled) down.fingers.clear();
    else if (phase == TouchPhase::Ended) down.fingers.erase(at);
    const jobject event = write(j, m);
    call(j, x, activity, "android/app/Activity", "dispatchTouchEvent", "(Landroid/view/MotionEvent;)Z", {event});
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (const JObject* o = j.get(event); o && !o->permanent) j.remove(event);
}

void registerJavaLayout(Jni& j) {
    registerPlacing(j);
    registerSurfaces(j);
    registerTouches(j);
    registerSpeeds(j);
}

} // namespace Hydrogen::Runtime::Android
