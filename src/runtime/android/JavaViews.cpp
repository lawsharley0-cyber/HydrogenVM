// HydrogenVM — android.view's tree: layouts from a game's own XML, parents and children, layout parameters, windows.
// Widgets don't draw: the games here draw with OpenGL, and ask their views for what the layout says. JavaLayout.cpp places them.
#include "runtime/android/JavaResources.hpp"
#include "runtime/android/JavaViews.hpp"
#include "runtime/android/dex/Heap.hpp"
#include "runtime/android/dex/JniBridge.hpp"
#include <algorithm>
#include <cmath>

namespace Hydrogen::Runtime::Android {
namespace Tree {
Views& views(Jni& j) { return j.proc.service<Views>(); }

JValue get(Jni& j, jobject self, const char* name) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    const JObject* o = j.get(self);
    const auto at = o ? o->fields.find(name) : std::map<std::string, uint64_t>::const_iterator{};
    return o && at != o->fields.end() ? at->second : 0;
}
void put(Jni& j, jobject self, const char* name, JValue value, bool object) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (JObject* o = j.get(self)) o->fields[name] = value;
    if (JObject* kept = object ? j.get(jobject(value)) : nullptr) kept->permanent = true;
}
void keep(Jni& j, jobject self) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (JObject* o = j.get(self)) o->permanent = true;
}
std::string classOf(Jni& j, jobject self) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    const JObject* o = j.get(self);
    return o ? o->cls : "";
}
JValue call(Jni& j, Ctx& x, jobject self, const std::string& cls, const char* name, const char* sig, const std::vector<JValue>& args) {
    return j.invoke(x, j.methodId(cls, name, sig, false), self, args);
}
void putNumber(Jni& j, Ctx& x, jobject self, const std::string& cls, const char* name, int32_t value) {
    if (self && !Dex::writeFieldFromJni(j, x, cls, name, self, uint32_t(value))) put(j, self, name, uint32_t(value));
}
jobject newRect(Jni& j, Ctx& x, int32_t left, int32_t top, int32_t right, int32_t bottom) {
    const std::string cls = "android/graphics/Rect";
    jobject made = 0;
    if (!Dex::instantiateFromJni(j, x, cls, "()V", {}, made)) made = j.newObject(cls);
    for (const auto& [name, value] : {std::pair{"left", left}, {"top", top}, {"right", right}, {"bottom", bottom}}) putNumber(j, x, made, cls, name, value);
    return made;
}
bool isA(Jni& j, std::string cls, const std::string& of) {   // also a game's class over one of Android's
    for (int depth = 0; depth < 64 && !cls.empty(); ++depth) {
        if (cls == of) return true;
        std::string above;
        uint32_t flags = 0;
        cls = Dex::classInfoFromJni(j.proc, cls, above, flags) ? above : cls == "java/lang/Object" ? "" : j.superOf(cls);
    }
    return false;
}
std::vector<jobject> childrenOf(Jni& j, jobject group) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    auto& all = views(j).children;
    const auto at = all.find(group);
    return at == all.end() ? std::vector<jobject>{} : at->second;
}
} // namespace Tree

namespace {
using namespace Tree;

const std::string kView = "android/view/View", kGroup = "android/view/ViewGroup", kInflater = "android/view/LayoutInflater",
                  kParams = "android/view/ViewGroup$LayoutParams", kMargins = "android/view/ViewGroup$MarginLayoutParams",
                  kStub = "android/view/ViewStub", kWindow = "android/view/Window", kActivity = "android/app/Activity";
constexpr uint32_t kContentId = 0x01020002;   // android.R.id.content
enum : uint32_t { kId = 0x010100d0, kTag = 0x010100d1, kVisibility = 0x010100dc, kText = 0x0101014f, kHint = 0x01010150, kLayoutAttribute = 0x010100f2,
                  kInflatedId = 0x010100f3, kGravity = 0x010100b3, kWidth = 0x010100f4, kHeight = 0x010100f5, kMargin = 0x010100f6, kWeight = 0x01010181,
                  kClickable = 0x010100e5, kEnabled = 0x0101000e, kChecked = 0x01010106, kSource = 0x01010119, kMax = 0x01010136, kProgress = 0x01010137,
                  kPadding = 0x010100d5, kRules = 0x01010182, kOrientation = 0x010100c4, kOwnGravity = 0x010100af, kMinWidth = 0x0101013f, kMinHeight = 0x01010140,
                  kTextSize = 0x01010095, kOnClick = 0x0101026f, kWeightSum = 0x01010128 };

GameResources& res(Ctx& x) { return x.proc.service<GameResources>(); }
void removeFrom(Jni& j, jobject group, jobject view) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    std::erase(views(j).children[group], view);
    views(j).layout = true;
    if (JObject* o = j.get(view)) o->fields["hvm.parent"] = 0;
}
jobject defaultParams(Jni& j, Ctx& x, jobject group) {
    return jobject(call(j, x, group, kGroup, "generateDefaultLayoutParams", "()Landroid/view/ViewGroup$LayoutParams;"));
}
void addTo(Jni& j, Ctx& x, jobject group, jobject view, int32_t index, jobject params) {
    if (!view) throw Dex::JavaException{u"Ljava/lang/IllegalArgumentException;", 0, u"Cannot add a null child view to a ViewGroup"};
    if (get(j, view, "hvm.parent"))
        throw Dex::JavaException{u"Ljava/lang/IllegalStateException;", 0, u"The specified child already has a parent. You must call removeView() on the child's parent first."};
    if (!params) params = jobject(get(j, view, "hvm.params"));
    if (!params) params = defaultParams(j, x, group);
    put(j, view, "hvm.params", params, true);
    keep(j, group), keep(j, view);
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    views(j).layout = true;
    auto& all = views(j).children[group];
    all.insert(index < 0 || size_t(index) >= all.size() ? all.end() : all.begin() + index, view);
    j.get(view)->fields["hvm.parent"] = group;
}

jobject findIn(Jni& j, jobject view, uint32_t id, int depth = 0) {
    if (!view || depth > 200) return 0;
    if (uint32_t(get(j, view, "id")) == id) return view;
    for (const jobject child : childrenOf(j, view))
        if (const jobject found = findIn(j, child, id, depth + 1)) return found;
    return 0;
}

// What a view of Android's own class takes from its tag.
void readView(Jni& j, Ctx& x, jobject self, jobject context, jobject set) {
    put(j, self, "hvm.context", context, true);
    const auto* tag = set ? attributesAt(j, set) : nullptr;
    if (!tag) return;
    const auto theme = themeValues(j, themeOf(j, x, context));
    // The tag itself, then the style it names, the theme's for such a view and the look of its letters.
    const ResourceTable::Bag* styles[3] = {};
    const auto within = [](const ResourceTable::Bag* style, uint32_t id) -> const ResValue* {
        if (style) for (const auto& [key, value] : *style) if (key == id) return &value;
        return nullptr;
    };
    const auto named = [&](const ResValue& v) { const ResValue end = res(x).resolve(theme.get(), v); return end.type == ResValue::Reference ? res(x).table().bag(end.data) : nullptr; };
    if (const auto* style = tag->attribute("style")) styles[0] = named(style->value);
    const std::string cls = classOf(j, self);
    for (const auto& [kind, style] : std::initializer_list<std::pair<const char*, uint32_t>>{
             {"android/widget/CheckBox", 0x0101006c}, {"android/widget/RadioButton", 0x0101007e}, {"android/widget/Button", 0x01010048}, {"android/widget/EditText", 0x0101006e},
             {"android/widget/TextView", 0x01010084}, {"android/widget/ImageButton", 0x01010072}})
        if (isA(j, cls, kind)) {
            if (const auto own = theme->find(style); own != theme->end()) styles[1] = named(own->second);
            break;
        }
    const auto at = [&](uint32_t id) {
        const auto* one = tag->attribute(id);
        if (one) return res(x).resolve(theme.get(), one->value);
        for (const auto* style : styles) if (const auto* found = within(style, id)) return res(x).resolve(theme.get(), *found);
        return ResValue{};
    };
    {
        constexpr uint32_t kLook = 0x01010034;
        const auto* one = tag->attribute(kLook);
        ResValue look = one ? one->value : ResValue{};
        for (int i = 0; i < 2 && !look.type; ++i) if (const auto* found = within(styles[i], kLook)) look = *found;
        styles[2] = named(look);
        // Android's own, which aren't here: large, medium and small letters.
        uint32_t own = look.type == ResValue::Reference && look.data >> 24 == 1 ? look.data : look.type == ResValue::Attribute ? look.data : 0;
        if (const auto* above = within(styles[2], 0)) own = above->data;
        if (const uint32_t size = own == 0x01030042 || own == 0x01010040 ? 44 : own == 0x01030044 || own == 0x01010041 ? 36 : own == 0x01030046 || own == 0x01010042 ? 28 : 0) put(j, self, "hvm.textSize", size);
    }
    if (const auto v = at(0x010100d4); v.type) {   // background; before the paddings, which win over its own
        setBackground(j, x, self, drawableFrom(j, x, v));
    } else if (tag->attribute(0x010100d4)) {
        put(j, self, "hvm.noBackground", 1);       // @null
    }
    if (const auto v = at(0x01010109); v.type) put(j, self, "hvm.foreground", drawableFrom(j, x, v), true);
    for (const auto& [id, name] : std::initializer_list<std::pair<uint32_t, const char*>>{{0x01010098, "hvm.textColors"}, {0x0101009a, "hvm.hintColors"}})
        if (const auto v = at(id); v.type) put(j, self, name, colorList(j, x, v, theme.get()), true);
    for (const auto& [id, name] : std::initializer_list<std::pair<uint32_t, const char*>>{{0x01010097, "hvm.textStyle"}, {0x01010096, "hvm.typeface"}, {0x0101011d, "hvm.scaleType"}, {0x0101015d, "hvm.single"},
                                                                                         {0x01010153, "hvm.maxLines"}, {0x01010154, "hvm.maxLines"}, {0x0101011e, "hvm.adjust"}, {0x0101038c, "hvm.capitals"}})
        if (const auto v = at(id); v.isInt()) put(j, self, name, v.data);
    for (const auto& [id, name] : std::initializer_list<std::pair<uint32_t, const char*>>{{0x0101031f, "hvm.alpha"}, {0x01010326, "hvm.rotation"}, {0x01010324, "hvm.scaleX"}, {0x01010325, "hvm.scaleY"}, {0x01010218, "hvm.lineTimes"}})
        if (const auto v = at(id); v.type == ResValue::Float) setLength(j, self, name, v.data);
    for (const auto& [id, name] : std::initializer_list<std::pair<uint32_t, const char*>>{{0x01010322, "hvm.moveX"}, {0x01010323, "hvm.moveY"}, {0x01010217, "hvm.lineAdd"}})
        if (const auto v = at(id); v.type == ResValue::Dimension) setLength(j, self, name, jfloat(dimensionPixels(v.data, 2, 2)));
    if (const auto v = at(0x01010107); v.type) put(j, self, "hvm.button", drawableFrom(j, x, v), true);
    else if (tag->attribute(0x01010107)) put(j, self, "hvm.noButton", 1);
    if (const auto* id = tag->attribute(kId); id && id->value.type == ResValue::Reference) put(j, self, "id", id->value.data);
    if (const auto v = at(kVisibility); v.isInt()) put(j, self, "vis", v.data * 4);   // visible, invisible, gone
    if (const auto v = at(kTag); v.text) put(j, self, "hvm.tag", j.newString(*v.text), true);
    if (const auto v = at(kText); v.type) put(j, self, "hvm.text", j.newString(textOf(v, 2)), true);
    if (const auto v = at(kHint); v.type) put(j, self, "hvm.hint", j.newString(textOf(v, 2)), true);
    if (const auto v = at(kLayoutAttribute); v.id) put(j, self, "hvm.layout", v.id);
    if (const auto* id = tag->attribute(kInflatedId)) put(j, self, "hvm.inflatedId", id->value.data);
    if (const auto v = at(kEnabled); v.isInt()) put(j, self, "hvm.disabled", !v.data);
    if (const auto v = at(kChecked); v.isInt()) put(j, self, "hvm.checked", v.data != 0);
    if (const auto v = at(kMax); v.isInt()) put(j, self, "hvm.max", v.data);
    if (const auto v = at(kProgress); v.isInt()) put(j, self, "hvm.progress", v.data);
    for (const auto& [id, name] : std::initializer_list<std::pair<uint32_t, const char*>>{{0x0101016f, "hvm.beside0"}, {0x0101016d, "hvm.beside1"}, {0x01010170, "hvm.beside2"}, {0x0101016e, "hvm.beside3"},
                                                                                         {0x01010392, "hvm.beside0"}, {0x01010393, "hvm.beside2"}, {0x0101013c, "hvm.bar"}})
        if (const auto v = at(id); v.type) if (const jobject picture = drawableFrom(j, x, v)) put(j, self, name, picture, true);
    const auto pixels = [&](uint32_t id, const char* name) {
        if (const auto v = at(id); v.type == ResValue::Dimension) put(j, self, name, uint32_t(std::lround(dimensionPixels(v.data, 2, 2))));
    };
    for (const char* side : {"hvm.padLeft", "hvm.padTop", "hvm.padRight", "hvm.padBottom"}) pixels(kPadding, side);
    pixels(kPadding + 1, "hvm.padLeft"), pixels(kPadding + 2, "hvm.padTop"), pixels(kPadding + 3, "hvm.padRight"), pixels(kPadding + 4, "hvm.padBottom");
    pixels(kMinWidth, "hvm.minWidth"), pixels(kMinHeight, "hvm.minHeight"), pixels(kTextSize, "hvm.textSize"), pixels(0x0101011f, "hvm.maxWidth"), pixels(0x01010120, "hvm.maxHeight"), pixels(0x01010171, "hvm.besideGap");
    if (const auto v = at(kClickable); v.isInt()) put(j, self, "hvm.clickable", v.data ? 1 : 2);
    if (const auto v = at(kOnClick); v.text) put(j, self, "hvm.onClick", j.newString(*v.text), true);
    if (const auto v = at(kOrientation); v.isInt()) put(j, self, "hvm.orientation", v.data + 1);
    if (const auto v = at(kOwnGravity); v.isInt()) put(j, self, "hvm.gravity", v.data);
    if (const auto v = at(kWeightSum); v.type == ResValue::Float) put(j, self, "hvm.weightSum", v.data);
    if (const auto v = at(kSource); v.type) if (const jobject picture = drawableFrom(j, x, v)) put(j, self, "hvm.drawable", picture, true);
}

void readParams(Jni& j, Ctx& x, jobject self, jobject context, jobject set) {
    const auto* tag = attributesAt(j, set);
    if (!tag) return;
    const auto theme = themeValues(j, themeOf(j, x, context));
    const auto at = [&](uint32_t id) { const auto* one = tag->attribute(id); return one ? res(x).resolve(theme.get(), one->value) : ResValue{}; };
    const auto size = [&](uint32_t id, int32_t otherwise) {
        const auto v = at(id);
        return v.type == ResValue::Dimension ? int32_t(std::lround(dimensionPixels(v.data, 2, 2))) : v.isInt() ? int32_t(v.data) : otherwise;
    };
    put(j, self, "width", uint32_t(size(kWidth, -2))), put(j, self, "height", uint32_t(size(kHeight, -2)));
    const int32_t margin = size(kMargin, 0);
    static constexpr const char* kSides[] = {"leftMargin", "topMargin", "rightMargin", "bottomMargin"};
    for (uint32_t i = 0; i < 4; ++i) put(j, self, kSides[i], uint32_t(size(kMargin + 1 + i, margin)));
    for (uint32_t i = 0; i < 16; ++i)   // RelativeLayout: toLeftOf ... centerVertical, in the order of its rules
        if (const auto v = tag->attribute(kRules + i)) {
            const uint32_t to = i < 9 ? v->value.data : at(kRules + i).data ? uint32_t(-1) : 0;
            if (to) put(j, self, ("hvm.rule" + std::to_string(i)).c_str(), to);
        }
    put(j, self, "gravity", uint32_t(size(kGravity, -1)));
    if (const auto v = at(kWeight); v.type == ResValue::Float) put(j, self, "weight", v.data);
}

// <Button> is android.widget.Button; <com.game.GameView> says it all.
std::string classOfTag(Jni& j, std::string tag) {
    if (tag.find('.') != std::string::npos) {
        std::replace(tag.begin(), tag.end(), '.', '/');
        return tag;
    }
    for (const char* folder : {"android/widget/", "android/view/", "android/webkit/", "android/app/"})
        if (j.superclasses.contains(folder + tag)) return folder + tag;
    return "android/widget/" + tag;
}

struct Inflation {
    Jni& j;
    Ctx& x;
    jobject inflater, context;
    std::shared_ptr<const std::vector<XmlEvent>> events;
    size_t at = 0;   // the next event

    [[noreturn]] void fail(const std::string& why) const {
        const std::string text = "Binary XML file line #" + std::to_string(at && at <= events->size() ? (*events)[at - 1].line : 0) + ": " + why;
        throw Dex::JavaException{u"Landroid/view/InflateException;", 0, {text.begin(), text.end()}};
    }
    // What a game's library (AppCompat) makes instead of Android's own view.
    jobject fromFactories(jobject parent, const std::string& name, jobject set) const {
        struct Kind { const char *field, *cls, *sig; bool parent; };
        static constexpr Kind kKinds[] = {
            {"hvm.factory2", "android/view/LayoutInflater$Factory2", "(Landroid/view/View;Ljava/lang/String;Landroid/content/Context;Landroid/util/AttributeSet;)Landroid/view/View;", true},
            {"hvm.factory", "android/view/LayoutInflater$Factory", "(Ljava/lang/String;Landroid/content/Context;Landroid/util/AttributeSet;)Landroid/view/View;", false}};
        for (const auto& kind : kKinds) {
            const jobject factory = jobject(get(j, inflater, kind.field));
            if (!factory) continue;
            std::vector<JValue> args{JValue(j.newString(name)), context, set};
            if (kind.parent) args.insert(args.begin(), parent);
            if (const jobject made = jobject(call(j, x, factory, kind.cls, "onCreateView", kind.sig, args)); made || Dex::pendingException(x.proc)) return made;
            return 0;
        }
        return 0;
    }
    jobject make(jobject parent, const std::string& tag, jobject set) const {
        if (const jobject made = fromFactories(parent, tag, set); made || Dex::pendingException(x.proc)) return made;
        const std::string cls = classOfTag(j, tag);
        std::string above;
        uint32_t flags = 0;
        if (!Dex::classInfoFromJni(x.proc, cls, above, flags)) {
            const jobject made = j.newObject(cls);
            call(j, x, made, cls, "<init>", "(Landroid/content/Context;Landroid/util/AttributeSet;)V", {context, set});
            return made;
        }
        jobject made = 0;
        if (!Dex::instantiateFromJni(j, x, cls, "(Landroid/content/Context;Landroid/util/AttributeSet;)V", {context, set}, made)) fail("Error inflating class " + tag);
        return made;
    }
    jobject attributes() const { return newXmlParser(j, events, at); }

    // The tags inside one that was just read, up to its end.
    void inside(jobject parent) {
        while (at < events->size()) {
            const auto& event = (*events)[at++];
            if (event.kind == XmlEvent::EndTag) break;
            if (event.kind == XmlEvent::StartTag) element(parent, event);
            if (Dex::pendingException(x.proc)) return;
        }
    }
    void skip() {
        for (int depth = 1; depth && at < events->size(); ++at) depth += (*events)[at].kind == XmlEvent::StartTag ? 1 : (*events)[at].kind == XmlEvent::EndTag ? -1 : 0;
    }
    void finish(jobject view) const { call(j, x, view, kView, "onFinishInflate", "()V"); }

    void element(jobject parent, const XmlEvent& event) {
        const jobject set = attributes();
        if (event.name == "requestFocus" || event.name == "tag") return skip();
        if (event.name == "include") {
            const auto* layout = event.attribute("layout");
            const auto file = layout ? res(x).resolve(themeValues(j, themeOf(j, x, context)).get(), layout->value) : ResValue{};
            Inflation other{j, x, inflater, context, file.text ? res(x).xml(*file.text) : nullptr};
            if (!other.events) fail("You must specifiy a valid layout reference");
            const auto before = childrenOf(j, parent).size();
            if (other.events->front().name == "merge") {
                ++other.at;
                other.inside(parent);
            } else {
                other.element(parent, (*other.events)[other.at++]);
                const auto now = childrenOf(j, parent);
                if (now.size() > before) {   // the <include>'s own number and place win
                    if (const auto* id = event.attribute(kId)) put(j, now.back(), "id", id->value.data);
                    if (const auto* seen = event.attribute(kVisibility); seen && seen->value.isInt()) put(j, now.back(), "vis", seen->value.data * 4);
                    if (event.attribute(kWidth) && event.attribute(kHeight)) put(j, now.back(), "hvm.params", paramsFor(parent, set), true);
                }
            }
            return skip();
        }
        if (event.name == "merge") fail("<merge /> must be the root element");
        const jobject view = viewFor(parent, event, set);
        if (!view) return;
        const jobject params = paramsFor(parent, set);
        inside(view);
        if (Dex::pendingException(x.proc)) return;
        finish(view);
        call(j, x, parent, kGroup, "addView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V", {view, params});
    }
    jobject viewFor(jobject parent, const XmlEvent& event, jobject set) const {
        std::string tag = event.name;
        if (tag == "view") if (const auto* cls = event.attribute("class")) tag = cls->raw;
        if (tag == "fragment") {
            x.proc.reportMissing("a <fragment> in a layout");
            tag = "FrameLayout";
        }
        const jobject view = make(parent, tag, set);
        keep(j, view);
        return view;
    }
    jobject paramsFor(jobject parent, jobject set) const {
        return jobject(call(j, x, parent, kGroup, "generateLayoutParams", "(Landroid/util/AttributeSet;)Landroid/view/ViewGroup$LayoutParams;", {set}));
    }

    jobject all(jobject root, bool attach) {
        while (at < events->size() && (*events)[at].kind != XmlEvent::StartTag) ++at;
        if (at == events->size()) fail("No start tag found!");
        const auto& first = (*events)[at++];
        if (first.name == "merge") {
            if (!root || !attach) fail("<merge /> can be used only with a valid ViewGroup root and attachToRoot=true");
            inside(root);
            return root;
        }
        const jobject set = attributes(), view = viewFor(0, first, set);
        if (!view) return 0;
        const jobject params = root ? paramsFor(root, set) : 0;
        if (params && !attach) put(j, view, "hvm.params", params, true);
        inside(view);
        if (Dex::pendingException(x.proc)) return 0;
        finish(view);
        if (!root || !attach) return view;
        call(j, x, root, kGroup, "addView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V", {view, params});
        return root;
    }
};

jobject inflate(Jni& j, Ctx& x, jobject inflater, uint32_t layout, jobject root, bool attach) {
    jobject context = jobject(get(j, inflater, "hvm.context"));
    if (!context) context = jobject(j.staticFields["hvm.activity"]);
    const auto file = res(x).table().value(layout);
    Inflation work{j, x, inflater, context, file && file->text ? res(x).xml(*file->text) : nullptr};
    if (!work.events) {
        char text[40];
        std::snprintf(text, sizeof(text), "Resource ID #0x%x", layout);
        const std::string s = text;
        throw Dex::JavaException{u"Landroid/content/res/Resources$NotFoundException;", 0, {s.begin(), s.end()}};
    }
    return work.all(root, attach);
}

jobject inflaterOf(Jni& j, jobject context) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(context);
    if (o && o->fields["hvm.inflater"]) return jobject(o->fields["hvm.inflater"]);
    const jobject made = j.newObject(kInflater);
    j.get(made)->permanent = true, j.get(made)->fields["hvm.context"] = context;
    if (JObject* owner = j.get(context)) owner->fields["hvm.inflater"] = made, owner->permanent = true;
    return made;
}

// A window: a frame around everything, and in it the one that holds what the activity shows.
jobject decorOf(Jni& j, Ctx&, jobject window) {
    if (const jobject made = jobject(get(j, window, "hvm.decor"))) return made;
    const jobject decor = j.newObject("android/widget/FrameLayout"), content = j.newObject("android/widget/FrameLayout");
    keep(j, decor), keep(j, content);
    put(j, content, "id", kContentId);
    for (const jobject one : {decor, content}) put(j, one, "hvm.context", j.staticFields["hvm.activity"]);
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    views(j).children[decor].push_back(content);
    j.get(content)->fields["hvm.parent"] = decor;
    j.get(window)->fields["hvm.decor"] = decor, j.get(window)->fields["hvm.content"] = content;
    return decor;
}
jobject contentOf(Jni& j, Ctx& x, jobject window) { return decorOf(j, x, window), jobject(get(j, window, "hvm.content")); }   // whatever its number is now

} // namespace
jobject currentDecor(Jni& j) { return jobject(get(j, singleton(j, kWindow), "hvm.decor")); }   // the one window
namespace {

void registerWindows(Jni& j) {
    const auto window = [](Jni& j, Ctx& x, jobject self, const std::string& cls) {
        return cls == kWindow ? self : jobject(call(j, x, self, kActivity, "getWindow", "()Landroid/view/Window;"));
    };
    for (const std::string& cls : {kWindow, kActivity}) {
        const auto show = [window, cls](Jni& j, Ctx& x, jobject self, jobject view, jobject params, bool alone) {
            const jobject content = contentOf(j, x, window(j, x, self, cls));
            if (alone) for (const jobject old : childrenOf(j, content)) removeFrom(j, content, old);
            if (const jobject parent = jobject(get(j, view, "hvm.parent"))) removeFrom(j, parent, view);
            addTo(j, x, content, view, -1, params);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            j.staticFields["hvm.contentView"] = view;
        };
        j.method(cls, "setContentView", "(Landroid/view/View;)V", [show](Jni& j, Ctx& x, jobject self, const auto& a) { show(j, x, self, jobject(a[0]), 0, true); return JValue(0); });
        j.method(cls, "setContentView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V", [show](Jni& j, Ctx& x, jobject self, const auto& a) { show(j, x, self, jobject(a[0]), jobject(a[1]), true); return JValue(0); });
        j.method(cls, "addContentView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V", [show](Jni& j, Ctx& x, jobject self, const auto& a) { show(j, x, self, jobject(a[0]), jobject(a[1]), false); return JValue(0); });
        j.method(cls, "setContentView", "(I)V", [window, cls](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject content = contentOf(j, x, window(j, x, self, cls));
            for (const jobject old : childrenOf(j, content)) removeFrom(j, content, old);
            inflate(j, x, inflaterOf(j, cls == kWindow ? jobject(j.staticFields["hvm.activity"]) : self), uint32_t(a[0]), content, true);
            const auto now = childrenOf(j, content);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            j.staticFields["hvm.contentView"] = now.empty() ? content : now.front();
            return JValue(0);
        });
        j.method(cls, "findViewById", "(I)Landroid/view/View;", [window, cls](Jni& j, Ctx& x, jobject self, const auto& a) { return JValue(findIn(j, decorOf(j, x, window(j, x, self, cls)), uint32_t(a[0]))); });
        j.method(cls, "getLayoutInflater", "()Landroid/view/LayoutInflater;", [cls](Jni& j, Ctx&, jobject self, const auto&) { return JValue(inflaterOf(j, cls == kWindow ? jobject(j.staticFields["hvm.activity"]) : self)); });
    }
    for (const char* name : {"getDecorView", "peekDecorView"})
        j.method(kWindow, name, "()Landroid/view/View;", [](Jni& j, Ctx& x, jobject self, const auto&) { return JValue(decorOf(j, x, self)); });
}

} // namespace

void registerJavaViews(Jni& j) {
    j.superclasses.try_emplace(kView, "java/lang/Object");   // known by its name, for <View>
    for (const auto& [cls, above] : std::initializer_list<std::pair<const char*, const char*>>{
             {"android/widget/RelativeLayout", "android/view/ViewGroup"}, {"android/widget/AbsoluteLayout", "android/view/ViewGroup"}, {"android/widget/Space", "android/view/View"},
             {"android/widget/AutoCompleteTextView", "android/widget/EditText"}, {"android/widget/CheckedTextView", "android/widget/TextView"}, {"android/widget/Chronometer", "android/widget/TextView"},
             {"android/widget/ViewAnimator", "android/widget/FrameLayout"}, {"android/widget/ViewFlipper", "android/widget/ViewAnimator"}, {"android/widget/ViewSwitcher", "android/widget/ViewAnimator"},
             {"android/widget/TabHost", "android/widget/FrameLayout"}, {"android/widget/TabWidget", "android/widget/LinearLayout"}, {"android/widget/RatingBar", "android/widget/AbsSeekBar"},
             {"android/widget/VideoView", "android/view/SurfaceView"}, {"android/widget/Toolbar", "android/view/ViewGroup"}, {"android/webkit/WebView", "android/widget/AbsoluteLayout"}})
        j.superclasses.try_emplace(cls, above);
    for (const auto& [cls, above] : std::initializer_list<std::pair<std::string, std::string>>{
             {kParams, "java/lang/Object"}, {kMargins, kParams}, {"android/widget/FrameLayout$LayoutParams", kMargins}, {"android/widget/LinearLayout$LayoutParams", kMargins},
             {"android/widget/RelativeLayout$LayoutParams", kMargins}, {"android/widget/TableLayout$LayoutParams", "android/widget/LinearLayout$LayoutParams"},
             {"android/widget/TableRow$LayoutParams", "android/widget/LinearLayout$LayoutParams"}})
        j.superclasses[cls] = above;

    // Every view is made by View's own constructors, as in Android.
    for (auto at = j.impls.lower_bound("android/"); at != j.impls.end() && at->first.starts_with("android/");) {
        const std::string cls = at->first.substr(0, at->first.find('.'));
        const bool again = at->first.starts_with(cls + ".<init>(Landroid/content/Context;") && cls != kView && isA(j, cls, kView);
        at = again ? j.impls.erase(at) : std::next(at);
    }
    for (const char* sig : {"(Landroid/content/Context;)V", "(Landroid/content/Context;Landroid/util/AttributeSet;)V",
                            "(Landroid/content/Context;Landroid/util/AttributeSet;I)V", "(Landroid/content/Context;Landroid/util/AttributeSet;II)V"})
        j.method(kView, "<init>", sig, [](Jni& j, Ctx& x, jobject self, const auto& a) { readView(j, x, self, jobject(a[0]), a.size() > 1 ? jobject(a[1]) : 0); return JValue(0); });

    const auto field = [&j](const std::string& cls, const char* getter, const char* setter, const char* type, const char* name, bool object = false) {
        if (getter) j.method(cls, getter, std::string("()") + type, [name](Jni& j, Ctx&, jobject self, const auto&) { return get(j, self, name); });
        if (setter) j.method(cls, setter, std::string("(") + type + ")V", [name, object](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, name, a[0], object); views(j).layout = true; return JValue(0); });
    };
    j.method(kView, "getContext", "()Landroid/content/Context;", [](Jni& j, Ctx&, jobject self, const auto&) {
        const JValue own = get(j, self, "hvm.context");
        return own ? own : JValue(j.staticFields["hvm.activity"] ? j.staticFields["hvm.activity"] : singleton(j, kActivity));
    });
    field(kView, "getParent", nullptr, "Landroid/view/ViewParent;", "hvm.parent");
    field(kView, "getLayoutParams", "setLayoutParams", "Landroid/view/ViewGroup$LayoutParams;", "hvm.params", true);
    field(kView, "getTag", "setTag", "Ljava/lang/Object;", "hvm.tag", true);
    j.method(kView, "getId", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { const JValue id = get(j, self, "id"); return id ? id : JValue(uint32_t(-1)); });   // NO_ID
    j.method(kView, "setId", "(I)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "id", a[0]); return JValue(0); });
    j.method(kView, "findViewById", "(I)Landroid/view/View;", [](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(findIn(j, self, uint32_t(a[0]))); });
    j.method(kView, "getRootView", "()Landroid/view/View;", [](Jni& j, Ctx&, jobject self, const auto&) {
        for (int depth = 0; depth < 200; ++depth) {
            const jobject above = jobject(get(j, self, "hvm.parent"));
            if (!above) break;
            self = above;
        }
        return JValue(self);
    });
    j.method(kView, "isShown", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
        for (int depth = 0; self && depth < 200; ++depth, self = jobject(get(j, self, "hvm.parent"))) if (get(j, self, "vis")) return JValue(0);
        return JValue(1);
    });
    j.method(kView, "setEnabled", "(Z)V", [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, "hvm.disabled", !a[0]), views(j).draw = true; return JValue(0); });
    j.method(kView, "isEnabled", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(!get(j, self, "hvm.disabled")); });
    j.method(kView, "onFinishInflate", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kView, "inflate", "(Landroid/content/Context;ILandroid/view/ViewGroup;)Landroid/view/View;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        return JValue(inflate(j, x, inflaterOf(j, jobject(a[0])), uint32_t(a[1]), jobject(a[2]), a[2] != 0));
    });
    j.method(kView, "findViewWithTag", "(Ljava/lang/Object;)Landroid/view/View;", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        std::vector<jobject> left{self};
        while (!left.empty()) {
            const jobject view = left.back();
            left.pop_back();
            if (const jobject tag = jobject(get(j, view, "hvm.tag")); tag && a[0] && call(j, x, tag, "java/lang/Object", "equals", "(Ljava/lang/Object;)Z", {a[0]})) return JValue(view);
            const auto more = childrenOf(j, view);
            left.insert(left.end(), more.rbegin(), more.rend());
        }
        return JValue(0);
    });

    j.method(kGroup, "getChildCount", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(childrenOf(j, self).size()); });
    j.method(kGroup, "getChildAt", "(I)Landroid/view/View;", [](Jni& j, Ctx&, jobject self, const auto& a) {
        const auto all = childrenOf(j, self);
        return JValue(uint32_t(a[0]) < all.size() ? all[uint32_t(a[0])] : 0);
    });
    j.method(kGroup, "indexOfChild", "(Landroid/view/View;)I", [](Jni& j, Ctx&, jobject self, const auto& a) {
        const auto all = childrenOf(j, self);
        const auto at = std::find(all.begin(), all.end(), jobject(a[0]));
        return JValue(at == all.end() ? uint32_t(-1) : uint32_t(at - all.begin()));
    });
    // The shorter forms go through the longest one, which a game's class may have its own of.
    const auto longest = [](Jni& j, Ctx& x, jobject self, JValue view, uint32_t index, jobject params) {
        if (view && !params) params = jobject(get(j, jobject(view), "hvm.params"));
        if (view && !params) params = defaultParams(j, x, self);
        return call(j, x, self, kGroup, "addView", "(Landroid/view/View;ILandroid/view/ViewGroup$LayoutParams;)V", {view, index, params});
    };
    j.method(kGroup, "addView", "(Landroid/view/View;)V", [longest](Jni& j, Ctx& x, jobject self, const auto& a) { return longest(j, x, self, a[0], uint32_t(-1), 0); });
    j.method(kGroup, "addView", "(Landroid/view/View;I)V", [longest](Jni& j, Ctx& x, jobject self, const auto& a) { return longest(j, x, self, a[0], uint32_t(a[1]), 0); });
    j.method(kGroup, "addView", "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V", [longest](Jni& j, Ctx& x, jobject self, const auto& a) { return longest(j, x, self, a[0], uint32_t(-1), jobject(a[1])); });
    j.method(kGroup, "addView", "(Landroid/view/View;II)V", [longest](Jni& j, Ctx& x, jobject self, const auto& a) {
        const jobject params = defaultParams(j, x, self);
        put(j, params, "width", a[1]), put(j, params, "height", a[2]);
        return longest(j, x, self, a[0], uint32_t(-1), params);
    });
    method(j, kGroup, "addView", "(Landroid/view/View;ILandroid/view/ViewGroup$LayoutParams;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        addTo(j, x, self, jobject(a[0]), int32_t(a[1]), jobject(a[2]));
        tellOfChild(j, x, self, jobject(a[0]), true);
        return JValue(0);
    });
    const auto taken = [](Jni& j, Ctx& x, jobject group, jobject view) { removeFrom(j, group, view), tellOfChild(j, x, group, view, false); };
    for (const char* name : {"removeView", "removeViewInLayout"})
        method(j, kGroup, name, "(Landroid/view/View;)V", [taken](Jni& j, Ctx& x, jobject self, const auto& a) { if (get(j, jobject(a[0]), "hvm.parent") == self) taken(j, x, self, jobject(a[0])); return JValue(0); });
    method(j, kGroup, "removeViewAt", "(I)V", [taken](Jni& j, Ctx& x, jobject self, const auto& a) {
        const auto all = childrenOf(j, self);
        if (uint32_t(a[0]) < all.size()) taken(j, x, self, all[uint32_t(a[0])]);
        return JValue(0);
    });
    for (const char* name : {"removeAllViews", "removeAllViewsInLayout"})
        method(j, kGroup, name, "()V", [taken](Jni& j, Ctx& x, jobject self, const auto&) { for (const jobject one : childrenOf(j, self)) taken(j, x, self, one); return JValue(0); });

    // What kind of layout parameters a group gives its children.
    const auto kindFor = [](Jni& j, jobject group) -> std::pair<std::string, int32_t> {
        const std::string cls = classOf(j, group);
        for (const char* own : {"android/widget/FrameLayout", "android/widget/TableRow", "android/widget/TableLayout", "android/widget/LinearLayout", "android/widget/RelativeLayout"})
            if (isA(j, cls, own)) return {std::string(own) + "$LayoutParams", std::string_view(own).ends_with("FrameLayout") ? -1 : -2};
        return {kParams, -2};
    };
    const auto plain = [](Jni& j, const std::string& cls, int32_t width, int32_t height) {
        const jobject made = j.newObject(cls);
        put(j, made, "width", uint32_t(width)), put(j, made, "height", uint32_t(height)), put(j, made, "gravity", uint32_t(-1));
        return made;
    };
    j.method(kGroup, "generateDefaultLayoutParams", "()Landroid/view/ViewGroup$LayoutParams;", [kindFor, plain](Jni& j, Ctx&, jobject self, const auto&) {
        const auto [cls, size] = kindFor(j, self);
        return JValue(plain(j, cls, size, size));
    });
    j.method(kGroup, "generateLayoutParams", "(Landroid/util/AttributeSet;)Landroid/view/ViewGroup$LayoutParams;", [kindFor, plain](Jni& j, Ctx& x, jobject self, const auto& a) {
        const jobject made = plain(j, kindFor(j, self).first, -2, -2);
        readParams(j, x, made, jobject(get(j, self, "hvm.context")), jobject(a[0]));
        return JValue(made);
    });
    j.method(kGroup, "generateLayoutParams", "(Landroid/view/ViewGroup$LayoutParams;)Landroid/view/ViewGroup$LayoutParams;", [](Jni&, Ctx&, jobject, const auto& a) { return a[0]; });
    j.method(kGroup, "checkLayoutParams", "(Landroid/view/ViewGroup$LayoutParams;)Z", [](Jni&, Ctx&, jobject, const auto& a) { return JValue(a[0] != 0); });
    for (const auto& cls : {kParams, kMargins, std::string("android/widget/FrameLayout$LayoutParams"), std::string("android/widget/LinearLayout$LayoutParams"), std::string("android/widget/RelativeLayout$LayoutParams")}) {
        const bool weighs = cls.find("LinearLayout") != std::string::npos, frame = cls.find("FrameLayout") != std::string::npos;
        const auto sized = [weighs, frame](Jni& j, Ctx&, jobject self, const auto& a) {
            put(j, self, "width", a[0]), put(j, self, "height", a[1]);
            if (weighs || frame) put(j, self, "gravity", frame && a.size() > 2 ? a[2] : uint32_t(-1));
            if (weighs && a.size() > 2) put(j, self, "weight", a[2]);
            return JValue(0);
        };
        j.method(cls, "<init>", "(II)V", sized);
        if (frame) j.method(cls, "<init>", "(III)V", sized);
        if (weighs) j.method(cls, "<init>", "(IIF)V", sized);
        j.method(cls, "<init>", "(Landroid/content/Context;Landroid/util/AttributeSet;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) { readParams(j, x, self, jobject(a[0]), jobject(a[1])); return JValue(0); });
        for (const auto& from : {kParams, kMargins, cls})
            j.method(cls, "<init>", "(L" + from + ";)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (!j.get(jobject(a[0]))) throw Dex::JavaException{u"Ljava/lang/NullPointerException;"};
                const auto copied = j.get(jobject(a[0]))->fields;
                for (const auto& [name, value] : copied) j.get(self)->fields[name] = value;
                return JValue(0);
            });
    }
    j.method(kMargins, "setMargins", "(IIII)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        put(j, self, "leftMargin", a[0]), put(j, self, "topMargin", a[1]), put(j, self, "rightMargin", a[2]), put(j, self, "bottomMargin", a[3]);
        return JValue(0);
    });
    const std::string relative = "android/widget/RelativeLayout$LayoutParams";
    const auto rule = [](Jni& j, Ctx&, jobject self, const auto& a) { put(j, self, ("hvm.rule" + std::to_string(uint32_t(a[0]))).c_str(), a.size() > 1 ? a[1] : uint32_t(-1)); return JValue(0); };
    j.method(relative, "addRule", "(I)V", rule);
    j.method(relative, "addRule", "(II)V", rule);

    field(kStub, "getLayoutResource", "setLayoutResource", "I", "hvm.layout");
    field(kStub, "getInflatedId", "setInflatedId", "I", "hvm.inflatedId");
    const auto unpack = [](Jni& j, Ctx& x, jobject self) -> jobject {
        const jobject parent = jobject(get(j, self, "hvm.parent"));
        if (!parent) throw Dex::JavaException{u"Ljava/lang/IllegalStateException;", 0, u"ViewStub must have a non-null ViewGroup viewParent"};
        const jobject view = inflate(j, x, inflaterOf(j, jobject(get(j, self, "hvm.context"))), uint32_t(get(j, self, "hvm.layout")), parent, false);
        if (!view) return 0;
        if (const JValue id = get(j, self, "hvm.inflatedId")) put(j, view, "id", id);
        const auto all = childrenOf(j, parent);
        const auto index = int32_t(std::find(all.begin(), all.end(), self) - all.begin());
        removeFrom(j, parent, self);
        addTo(j, x, parent, view, index, jobject(get(j, self, "hvm.params")));
        put(j, self, "hvm.inflated", view);
        return view;
    };
    j.method(kStub, "inflate", "()Landroid/view/View;", [unpack](Jni& j, Ctx& x, jobject self, const auto&) { return JValue(unpack(j, x, self)); });
    j.method(kStub, "setVisibility", "(I)V", [unpack](Jni& j, Ctx& x, jobject self, const auto& a) {
        jobject view = jobject(get(j, self, "hvm.inflated"));
        if (!view && uint32_t(a[0]) != 8) view = unpack(j, x, self);
        put(j, view ? view : self, "vis", a[0]);
        return JValue(0);
    });

    j.superclasses[kInflater] = "java/lang/Object";
    j.method(kInflater, "from", "(Landroid/content/Context;)Landroid/view/LayoutInflater;", [](Jni& j, Ctx& x, jobject, const auto& a) {   // a wrapper may have its own
        return call(j, x, jobject(a[0]), "android/content/Context", "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;", {j.newString("layout_inflater")});
    });
    j.method(kInflater, "cloneInContext", "(Landroid/content/Context;)Landroid/view/LayoutInflater;", [](Jni& j, Ctx&, jobject self, const auto& a) {
        const jobject made = j.newObject(kInflater);
        put(j, made, "hvm.context", a[0], true);
        put(j, made, "hvm.factory", get(j, self, "hvm.factory")), put(j, made, "hvm.factory2", get(j, self, "hvm.factory2"));
        return JValue(made);
    });
    field(kInflater, "getFactory", "setFactory", "Landroid/view/LayoutInflater$Factory;", "hvm.factory", true);
    field(kInflater, "getFactory2", "setFactory2", "Landroid/view/LayoutInflater$Factory2;", "hvm.factory2", true);
    field(kInflater, "getContext", nullptr, "Landroid/content/Context;", "hvm.context");
    j.method(kInflater, "inflate", "(ILandroid/view/ViewGroup;)Landroid/view/View;", [](Jni& j, Ctx& x, jobject self, const auto& a) { return JValue(inflate(j, x, self, uint32_t(a[0]), jobject(a[1]), a[1] != 0)); });
    j.method(kInflater, "inflate", "(ILandroid/view/ViewGroup;Z)Landroid/view/View;", [](Jni& j, Ctx& x, jobject self, const auto& a) { return JValue(inflate(j, x, self, uint32_t(a[0]), jobject(a[1]), a[2] != 0)); });
    j.method(kInflater, "createView", "(Ljava/lang/String;Ljava/lang/String;Landroid/util/AttributeSet;)Landroid/view/View;", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        Inflation work{j, x, 0, jobject(get(j, self, "hvm.context")), nullptr};
        return JValue(work.make(0, (a[1] ? j.string(jobject(a[1])) : "") + j.string(jobject(a[0])), jobject(a[2])));
    });
    for (const char* cls : {"android/content/Context", "android/app/Activity"}) {
        const auto other = j.impls.at(std::string(cls) + ".getSystemService(Ljava/lang/String;)Ljava/lang/Object;");
        j.method(cls, "getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;", [other](Jni& j, Ctx& x, jobject self, const auto& a) {
            return self && j.string(jobject(a[0])) == "layout_inflater" ? JValue(inflaterOf(j, self)) : other(j, x, self, a);
        });
    }

    const std::string text = "android/widget/TextView", button = "android/widget/CompoundButton", bar = "android/widget/ProgressBar", image = "android/widget/ImageView";
    const auto words = [](const char* name) {
        return [name](Jni& j, Ctx&, jobject self, const auto&) { const JValue own = get(j, self, name); return own ? own : JValue(j.newString("")); };
    };
    j.method(text, "getText", "()Ljava/lang/CharSequence;", words("hvm.text"));
    j.method("android/widget/EditText", "getText", "()Landroid/text/Editable;", words("hvm.text"));
    field(text, nullptr, "setText", "Ljava/lang/CharSequence;", "hvm.text", true);
    field(text, "getHint", "setHint", "Ljava/lang/CharSequence;", "hvm.hint", true);
    j.method(text, "setText", "(I)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        return call(j, x, self, "android/widget/TextView", "setText", "(Ljava/lang/CharSequence;)V",
                    {call(j, x, singleton(j, "android/content/res/Resources"), "android/content/res/Resources", "getText", "(I)Ljava/lang/CharSequence;", {a[0]})});
    });
    field(button, "isChecked", "setChecked", "Z", "hvm.checked");
    field(bar, "getProgress", "setProgress", "I", "hvm.progress");
    j.method(bar, "getMax", "()I", [](Jni& j, Ctx&, jobject self, const auto&) { const JValue most = get(j, self, "hvm.max"); return most ? most : JValue(100); });
    field(bar, nullptr, "setMax", "I", "hvm.max");
    field(image, "getDrawable", "setImageDrawable", "Landroid/graphics/drawable/Drawable;", "hvm.drawable", true);
    registerWindows(j);
    registerJavaLayout(j);
    registerViewDrawing(j);
    registerViewExtras(j);
}

} // namespace Hydrogen::Runtime::Android
