// The smaller parts of Android's views that libraries over them ask for (AppCompat, RecyclerView, Material): what reads
// from right to left, states of a measurement, descriptions, who watches a group's children, Resources made by a library.
#include "runtime/android/JavaResources.hpp"
#include "runtime/android/JavaViews.hpp"
#include "runtime/android/dex/Heap.hpp"
#include <algorithm>
#include <cmath>

namespace Hydrogen::Runtime::Android {
namespace {
using namespace Tree;

const std::string kView = "android/view/View", kGroup = "android/view/ViewGroup", kText = "android/widget/TextView", kChars = "Ljava/lang/CharSequence;";

// View.resolveSizeAndState: the upper byte says "too small".
uint32_t sizeAndState(int32_t size, uint32_t spec, uint32_t childState) {
    const uint32_t mode = spec >> 30;
    const int32_t given = int32_t(spec & 0x3FFFFFFF);
    const uint32_t out = mode == 1 ? uint32_t(given) : mode == 2 && given < size ? uint32_t(given) | 0x01000000u : uint32_t(size);
    return out | (childState & 0xFF000000u);
}

// Parameters with sides that depend on how a language is read ("start", "end") are told so, as Android does.
const std::string kParams = kGroup + "$LayoutParams";
void readFromLeft(Jni& j, Ctx& x, jobject params) {
    if (params) run(j, x, params, kParams, "resolveLayoutDirection", "(I)V", {0});
}

void registerPlaces(Jni& j) {
    j.method(kParams, "resolveLayoutDirection", "(I)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kGroup + "$MarginLayoutParams", "getLayoutDirection", "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    method(j, kView, "setLayoutParams", ("(L" + kParams + ";)V").c_str(), [](Jni& j, Ctx& x, jobject self, const auto& a) {
        if (!a[0]) throw Dex::JavaException{u"Ljava/lang/NullPointerException;", 0, u"Layout parameters cannot be null"};
        put(j, self, "hvm.params", a[0], true);
        views(j).layout = true;
        readFromLeft(j, x, jobject(a[0]));
        return JValue(0);
    });
    for (const auto& [cls, name, field] : std::initializer_list<std::tuple<std::string, std::string, const char*>>{
             {kView, "PaddingStart", "hvm.padLeft"}, {kView, "PaddingEnd", "hvm.padRight"}, {kGroup + "$MarginLayoutParams", "MarginStart", "leftMargin"}, {kGroup + "$MarginLayoutParams", "MarginEnd", "rightMargin"}}) {
        method(j, cls, ("get" + name).c_str(), "()I", [field](Jni& j, Ctx&, jobject self, const auto&) { return JValue(uint32_t(number(j, self, field))); });
        if (cls != kView) method(j, cls, ("set" + name).c_str(), "(I)V", [field](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, field, a[0]); return JValue(0); });
    }
    method(j, kView, "setPaddingRelative", "(IIII)V", [](Jni& j, Ctx& x, jobject self, const auto& a) { return run(j, x, self, kView, "setPadding", "(IIII)V", a); });
    for (const auto& [name, field] : {std::pair{"getMinimumWidth", "hvm.minWidth"}, {"getMinimumHeight", "hvm.minHeight"}})
        method(j, kView, name, "()I", [field = field](Jni& j, Ctx&, jobject self, const auto&) { return JValue(uint32_t(number(j, self, field))); });
    for (const auto& [name, one, other] : {std::tuple{"offsetLeftAndRight", "hvm.left", "hvm.right"}, {"offsetTopAndBottom", "hvm.top", "hvm.bottom"}})
        method(j, kView, name, "(I)V", [one = one, other = other](Jni& j, Ctx&, jobject self, const auto& a) {
            for (const char* side : {one, other}) setNumber(j, self, side, number(j, self, side) + int32_t(a[0]));
            views(j).draw = true;
            return JValue(0);
        });
    j.method(kView, "resolveSizeAndState", "(III)I", [](Jni&, Ctx&, jobject, const auto& a) { return JValue(sizeAndState(int32_t(a[0]), uint32_t(a[1]), uint32_t(a[2]))); });
    j.method(kView, "combineMeasuredStates", "(II)I", [](Jni&, Ctx&, jobject, const auto& a) { return JValue(uint32_t(a[0]) | uint32_t(a[1])); });
    j.method(kView, "getMeasuredState", "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });   // setMeasuredDimension keeps the size alone
    for (const auto& [name, field] : {std::pair{"getMeasuredWidthAndState", "hvm.measuredW"}, {"getMeasuredHeightAndState", "hvm.measuredH"}})
        method(j, kView, name, "()I", [field = field](Jni& j, Ctx&, jobject self, const auto&) { return JValue(uint32_t(number(j, self, field))); });
    j.method(kView, "isLayoutRequested", "()Z", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(views(j).layout || views(j).placing); });   // a parent of a game's own class asks its children while it measures
    method(j, kView, "getMatrix", "()Landroid/graphics/Matrix;", [](Jni& j, Ctx& x, jobject self, const auto&) -> JValue {
        const std::string matrix = "android/graphics/Matrix";
        jobject made = 0;
        if (!Dex::instantiateFromJni(j, x, matrix, "()V", {}, made)) return 0;
        const auto ask = [&](const char* name) { return run(j, x, self, kView, name, "()F"); };
        const JValue px = ask("getPivotX"), py = ask("getPivotY"), turn = ask("getRotation"), sx = ask("getScaleX"), sy = ask("getScaleY");
        if (asFloat(sx) != 1 || asFloat(sy) != 1) run(j, x, made, matrix, "postScale", "(FFFF)Z", {sx, sy, px, py});
        if (asFloat(turn) != 0) run(j, x, made, matrix, "postRotate", "(FFF)Z", {turn, px, py});
        const JValue mx = ask("getTranslationX"), my = ask("getTranslationY");
        if (asFloat(mx) != 0 || asFloat(my) != 0) run(j, x, made, matrix, "postTranslate", "(FF)Z", {mx, my});
        return made;
    });
}

void registerWords(Jni& j) {
    method(j, kView, "setContentDescription", ("(" + kChars + ")V").c_str(), [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.description", a[0], true); return JValue(0); });
    method(j, kView, "getContentDescription", ("()" + kChars).c_str(), [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.description"); });
    method(j, kText, "setAllCaps", "(Z)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.capitals", a[0]); views(j).layout = true; return JValue(0); });
    method(j, kText, "setEllipsize", "(Landroid/text/TextUtils$TruncateAt;)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.ellipsize", a[0], true); return JValue(0); });
    method(j, kText, "getEllipsize", "()Landroid/text/TextUtils$TruncateAt;", [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.ellipsize"); });
    method(j, kText, "setTransformationMethod", "(Landroid/text/method/TransformationMethod;)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.transformation", a[0], true); return JValue(0); });
    method(j, kText, "getTransformationMethod", "()Landroid/text/method/TransformationMethod;", [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.transformation"); });
    const std::string colors = "Landroid/content/res/ColorStateList;";
    method(j, kText, "setLinkTextColor", ("(" + colors + ")V").c_str(), [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.linkColors", a[0], true); return JValue(0); });
    method(j, kText, "getLinkTextColors", ("()" + colors).c_str(), [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.linkColors"); });
    // The look of letters that a style describes.
    const auto looks = [colors](Jni& j, Ctx& x, jobject self, jobject context, uint32_t style) {
        auto& res = x.proc.service<GameResources>();
        const auto theme = themeValues(j, themeOf(j, x, context));
        ThemeValues all;
        res.apply(all, style, true);
        const auto at = [&](uint32_t id) { const auto found = all.find(id); return found == all.end() ? ResValue{} : res.resolve(theme.get(), found->second); };
        if (const auto v = at(0x01010095); v.type == ResValue::Dimension) run(j, x, self, kText, "setTextSize", "(IF)V", {0, jfloat(dimensionPixels(v.data, 2, 2))});
        if (const auto v = at(0x01010098); v.type) if (const jobject list = colorList(j, x, v, theme.get())) run(j, x, self, kText, "setTextColor", ("(" + colors + ")V").c_str(), {list});
        if (const auto v = at(0x0101009a); v.type) if (const jobject list = colorList(j, x, v, theme.get())) run(j, x, self, kText, "setHintTextColor", ("(" + colors + ")V").c_str(), {list});
        if (const auto v = at(0x01010097); v.isInt()) run(j, x, self, kText, "setTypeface", "(Landroid/graphics/Typeface;I)V", {0, v.data});
        return JValue(0);
    };
    method(j, kText, "setTextAppearance", "(Landroid/content/Context;I)V", [looks](Jni& j, Ctx& x, jobject self, const auto& a) { return looks(j, x, self, jobject(a[0]), uint32_t(a[1])); });
    method(j, kText, "setTextAppearance", "(I)V", [looks](Jni& j, Ctx& x, jobject self, const auto& a) { return looks(j, x, self, jobject(get(j, self, "hvm.context")), uint32_t(a[0])); });
}

// Pictures beside the words: by their own size, or by the bounds a game gave them.
void registerBeside(Jni& j) {
    const std::string kD = "Landroid/graphics/drawable/Drawable;";
    const auto set = [](Jni& j, jobject self, const std::vector<JValue>& pictures, bool bounds) {
        for (size_t i = 0; i < 4; ++i) put(j, self, ("hvm.beside" + std::to_string(i)).c_str(), pictures[i], true);
        put(j, self, "hvm.besideBounds", bounds);
        views(j).layout = true;
        return JValue(0);
    };
    for (const std::string way : {"", "Relative"}) {
        method(j, kText, ("setCompoundDrawables" + way).c_str(), ("(" + kD + kD + kD + kD + ")V").c_str(), [set](Jni& j, Ctx&, jobject self, const auto& a) { return set(j, self, a, true); });
        method(j, kText, ("setCompoundDrawables" + way + "WithIntrinsicBounds").c_str(), ("(" + kD + kD + kD + kD + ")V").c_str(), [set](Jni& j, Ctx&, jobject self, const auto& a) { return set(j, self, a, false); });
        method(j, kText, ("setCompoundDrawables" + way + "WithIntrinsicBounds").c_str(), "(IIII)V", [set, kD](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::vector<JValue> all(4);
            for (size_t i = 0; i < 4; ++i)
                if (a[i]) all[i] = run(j, x, singleton(j, "android/content/res/Resources"), "android/content/res/Resources", "getDrawable", ("(I)" + kD).c_str(), {a[i]});
            return set(j, self, all, false);
        });
        method(j, kText, ("getCompoundDrawables" + way).c_str(), ("()[" + kD).c_str(), [](Jni& j, Ctx&, jobject self, const auto&) {
            std::vector<jobject> pictures;
            for (int i = 0; i < 4; ++i) pictures.push_back(jobject(get(j, self, ("hvm.beside" + std::to_string(i)).c_str())));
            const jobject all = j.newArray('L', 4);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            j.get(all)->cls = "[Landroid/graphics/drawable/Drawable;", j.get(all)->refs = std::move(pictures);
            return JValue(all);
        });
    }
    method(j, kText, "setCompoundDrawablePadding", "(I)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.besideGap", a[0]); views(j).layout = true; return JValue(0); });
    method(j, kText, "getCompoundDrawablePadding", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.besideGap"); });
    for (const auto& [name, side, pad] : {std::tuple{"Left", 0, "hvm.padLeft"}, {"Top", 1, "hvm.padTop"}, {"Right", 2, "hvm.padRight"}, {"Bottom", 3, "hvm.padBottom"}, {"Start", 0, "hvm.padLeft"}, {"End", 2, "hvm.padRight"}})
        method(j, kText, (std::string("getCompoundPadding") + name).c_str(), "()I", [side = side, pad = pad](Jni& j, Ctx& x, jobject self, const auto&) { return JValue(uint32_t(number(j, self, pad) + besideWords(j, x, self).room[side])); });

    const std::string bar = "android/widget/ProgressBar";
    method(j, bar, "getProgressDrawable", ("()" + kD).c_str(), [kD](Jni& j, Ctx& x, jobject self, const auto&) -> JValue {
        if (const JValue own = get(j, self, "hvm.bar")) return own;
        jobject made = 0;
        if (!Dex::instantiateFromJni(j, x, "android/graphics/drawable/PlainBar", "()V", {}, made)) return 0;
        put(j, self, "hvm.bar", made, true), put(j, self, "hvm.plainBar", 1);
        return made;
    });
    method(j, bar, "setProgressDrawable", ("(" + kD + ")V").c_str(), [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.bar", a[0], true), put(j, self, "hvm.plainBar", 0); views(j).draw = true; return JValue(0); });
}

// The menu's part of an activity. Libraries build and show the menu themselves; here they ask the activity for it.
void registerMenus(Jni& j) {
    const std::string kAct = "android/app/Activity", menu = "Landroid/view/Menu;", item = "Landroid/view/MenuItem;";
    method(j, kAct, "onCreatePanelMenu", ("(I" + menu + ")Z").c_str(), [menu, kAct](Jni& j, Ctx& x, jobject self, const auto& a) { return a[0] ? JValue(0) : run(j, x, self, kAct, "onCreateOptionsMenu", ("(" + menu + ")Z").c_str(), {a[1]}); });
    method(j, kAct, "onPreparePanel", ("(ILandroid/view/View;" + menu + ")Z").c_str(), [menu, kAct](Jni& j, Ctx& x, jobject self, const auto& a) { return a[0] || !a[2] ? JValue(1) : run(j, x, self, kAct, "onPrepareOptionsMenu", ("(" + menu + ")Z").c_str(), {a[2]}); });
    method(j, kAct, "onMenuItemSelected", ("(I" + item + ")Z").c_str(), [item, kAct](Jni& j, Ctx& x, jobject self, const auto& a) { return a[0] ? JValue(0) : run(j, x, self, kAct, "onOptionsItemSelected", ("(" + item + ")Z").c_str(), {a[1]}); });
    for (const char* name : {"onCreateOptionsMenu", "onPrepareOptionsMenu"}) j.method(kAct, name, ("(" + menu + ")Z").c_str(), [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
    j.method(kAct, "onOptionsItemSelected", ("(" + item + ")Z").c_str(), [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    for (const char* cls : {"android/view/MenuInflater", "android/view/Menu", "android/view/MenuItem"}) j.superclasses.try_emplace(cls, "java/lang/Object");
    method(j, "android/view/MenuInflater", "<init>", "(Landroid/content/Context;)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.context", a[0], true); return JValue(0); });
}

void registerAround(Jni& j) {
    const auto nothing = [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); };
    const auto yes = [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); };
    j.superclasses.try_emplace("android/util/AttributeSet", "java/lang/Object");
    method(j, kGroup, "setOnHierarchyChangeListener", "(Landroid/view/ViewGroup$OnHierarchyChangeListener;)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.watchesChildren", a[0], true); return JValue(0); });
    for (const char* name : {"onViewAdded", "onViewRemoved"}) method(j, kGroup, name, "(Landroid/view/View;)V", nothing);
    method(j, kView, "postOnAnimation", "(Ljava/lang/Runnable;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) { run(j, x, self, kView, "post", "(Ljava/lang/Runnable;)Z", a); return JValue(0); });
    method(j, kView, "postOnAnimationDelayed", "(Ljava/lang/Runnable;J)V", [](Jni& j, Ctx& x, jobject self, const auto& a) { run(j, x, self, kView, "postDelayed", "(Ljava/lang/Runnable;J)Z", a); return JValue(0); });
    method(j, kView, "setLongClickable", "(Z)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.longClickable", a[0]); return JValue(0); });
    method(j, kView, "isLongClickable", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.longClickable"); });
    method(j, kView, "getElevation", "()F", [](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, "hvm.elevation"); });
    method(j, kView, "setElevation", "(F)V", [](Jni& j, Ctx&, jobject self, const auto& a) { setLength(j, self, "hvm.elevation", a[0]); return JValue(0); });   // shadows aren't drawn
    j.method(kView, "setSaveEnabled", "(Z)V", nothing);              // views aren't rebuilt from a saved state
    j.method(kView, "getBaseline", "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(uint32_t(-1)); });
    j.method(kView, "isInEditMode", "()Z", nothing);                  // only a layout editor says yes
    j.method(kView, "jumpDrawablesToCurrentState", "()V", nothing);   // states change without an animation here
    j.method(kView, "setOnHoverListener", "(Landroid/view/View$OnHoverListener;)V", nothing);   // no mouse: nothing ever hovers
    j.method(kView, "getImportantForAccessibility", "()I", nothing);  // AUTO
    j.method("android/content/Context", "isRestricted", "()Z", nothing);
    j.method("android/app/Activity", "hasWindowFocus", "()Z", yes);
    j.method(kView, "hasWindowFocus", "()Z", yes);
    method(j, "android/app/Activity", "setTitle", ("(" + kChars + ")V").c_str(), [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.title", a[0], true); return JValue(0); });
    method(j, "android/app/Activity", "getTitle", ("()" + kChars).c_str(), [](Jni& j, Ctx& x, jobject self, const auto&) {   // without one: the game's name
        const JValue own = get(j, self, "hvm.title");
        if (own) return own;
        const auto* info = x.proc.infoPlist();
        return JValue(j.newString(info ? info->getString("CFBundleDisplayName", "") : ""));
    });
    j.method("android/util/TypedValue", "complexToFraction", "(IFF)F", [](Jni&, Ctx&, jobject, const auto& a) {
        return jfloat(dimensionPixels(uint32_t(a[0]) & ~15u, 1, 1) * asFloat((a[0] & 15) == 1 ? a[2] : a[1]));
    });
    j.method("android/util/TypedValue", "getFraction", "(FF)F", [](Jni& j, Ctx&, jobject self, const auto& a) {
        const uint32_t data = uint32_t(number(j, self, "data"));
        return jfloat(dimensionPixels(data & ~15u, 1, 1) * asFloat((data & 15) == 1 ? a[1] : a[0]));
    });
    // A library's own Resources over the game's: with the configuration it gives.
    j.method("android/content/res/Resources", "<init>", "(Landroid/content/res/AssetManager;Landroid/util/DisplayMetrics;Landroid/content/res/Configuration;)V",
             [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.config", a[2], true); return JValue(0); });
    j.method("android/content/pm/PackageManager", "getServiceInfo", "(Landroid/content/ComponentName;I)Landroid/content/pm/ServiceInfo;", [](Jni&, Ctx&, jobject, const auto&) -> JValue {
        throw Dex::JavaException{u"Landroid/content/pm/PackageManager$NameNotFoundException;", 0, u"no service by that name"};   // services don't run here
    });
}

} // namespace

// Tells who watches the group's children: its own onViewAdded, then its listener.
void tellOfChild(Jni& j, Ctx& x, jobject group, jobject child, bool added) {
    if (added) readFromLeft(j, x, jobject(get(j, child, "hvm.params")));
    run(j, x, group, kGroup, added ? "onViewAdded" : "onViewRemoved", "(Landroid/view/View;)V", {child});
    if (const jobject listener = jobject(get(j, group, "hvm.watchesChildren")))
        run(j, x, listener, "android/view/ViewGroup$OnHierarchyChangeListener", added ? "onChildViewAdded" : "onChildViewRemoved", "(Landroid/view/View;Landroid/view/View;)V", {group, child});
}

Beside besideWords(Jni& j, Ctx& x, jobject view) {
    static const std::string kD = "android/graphics/drawable/Drawable";
    Beside out;
    const bool given = number(j, view, "hvm.besideBounds");
    const int32_t gap = number(j, view, "hvm.besideGap");
    for (size_t i = 0; i < 4; ++i) {
        const jobject picture = out.picture[i] = jobject(get(j, view, ("hvm.beside" + std::to_string(i)).c_str()));
        if (!picture) continue;
        out.any = true;
        const jobject box = given ? jobject(run(j, x, picture, kD, "getBounds", "()Landroid/graphics/Rect;")) : 0;
        const auto size = [&](const char* name, const char* intrinsic) { return std::max(0, box ? int32_t(run(j, x, box, "android/graphics/Rect", name, "()I")) : int32_t(run(j, x, picture, kD, intrinsic, "()I"))); };
        out.w[i] = size("width", "getIntrinsicWidth"), out.h[i] = size("height", "getIntrinsicHeight");
        out.room[i] = (i % 2 ? out.h[i] : out.w[i]) + gap;
    }
    return out;
}

void registerViewExtras(Jni& j) {
    registerPlaces(j);
    registerWords(j);
    registerBeside(j);
    registerMenus(j);
    registerAround(j);
}

} // namespace Hydrogen::Runtime::Android
