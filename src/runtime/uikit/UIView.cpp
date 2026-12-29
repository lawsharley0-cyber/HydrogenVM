// HydrogenVM — UIResponder, UIView, UIWindow, UIScreen, UIViewController.
#include <cctype>
#include "UIKit.hpp"
#include "runtime/Support.hpp"

namespace Hydrogen::Runtime::UIKit {

using Foundation::autoreleased;
using Foundation::makeString;
using Foundation::utf8;

namespace {

constexpr float kPi = 3.14159265358979f;
const std::string kR = "{CGRect={CGPoint=ff}{CGSize=ff}}", kP = "{CGPoint=ff}", kS = "{CGSize=ff}", kT = "{CGAffineTransform=ffffff}";

ViewData& V(Ctx& x, id v) { return viewData(x, v); }
VCData& VC(Ctx& x, id vc) { return rt(x).host<VCData>(vc); }
bool isView(Ctx& x, id o) { return o && rt(x).isKindOf(o, ui(x).view); }
bool isWindowObj(Ctx& x, id o) { return o && rt(x).isKindOf(o, ui(x).window); }
void sendRectArg(Ctx& x, id self, const char* sel, const G::Rect& r) { sendRect(x, self, rt(x).sel(sel), r); }

// ============================================================= UIResponder ===

id r_nextResponder(Ctx&, id, SEL) { return 0; }
bool r_false(Ctx&, id, SEL) { return false; }
bool r_true(Ctx&, id, SEL) { return true; }
bool r_isFirst(Ctx& x, id self, SEL) { return ui(x).firstResponder == self; }
bool r_become(Ctx& x, id self, SEL) {
    if (!sendBool(x, self, "canBecomeFirstResponder")) return false;
    auto& u = ui(x);
    if (u.firstResponder == self) return true;
    if (u.firstResponder && !sendBool(x, u.firstResponder, "resignFirstResponder")) return false;
    u.firstResponder = self;
    customKeyboardFocus(x, self, true);
    return true;
}
bool r_resign(Ctx& x, id self, SEL) {
    if (ui(x).firstResponder == self) {
        ui(x).firstResponder = 0;
        customKeyboardFocus(x, self, false);
    }
    return true;
}
void forwardTouches(Ctx& x, id self, SEL s, id touches, id event) {
    const id next = id(rt(x).send(x.cpu, self, "nextResponder"));
    if (next) rt(x).send(x.cpu, next, s, {touches, event});
}
void forwardMotion(Ctx& x, id self, SEL s, int32_t motion, id event) {
    const id next = id(rt(x).send(x.cpu, self, "nextResponder"));
    if (next) rt(x).send(x.cpu, next, s, {uint32_t(motion), event});
}
void r_remoteControl(Ctx&, id, SEL, id) {}
id r_nil(Ctx&, id, SEL) { return 0; }

// ================================================================== UIView ===

uint32_t gravityForMode(int32_t mode) { return mode <= 2 ? uint32_t(mode) : mode == 3 ? 0u : uint32_t(mode - 1); }

id vc_layerClass(Ctx& x, id, SEL) { return ui(x).layer; }

void ensureLayer(Ctx& x, id self) {
    ViewData& d = V(x, self);
    if (d.layer) return;
    const Class lc = Class(rt(x).send(x.cpu, rt(x).classOf(self), "layerClass"));
    d.layer = newLayer(x, lc ? lc : ui(x).layer);
    LayerData& l = layerData(x, d.layer);
    l.delegate = self;
    l.contentsScale = ui(x).scale;
    // Views backed by a CAEAGLLayer start at scale 1.0, as on iOS: a GL app
    // opts into Retina by setting contentScaleFactor before creating its
    // renderbuffer; otherwise it draws at 320x480 and is scaled up.
    const Class eagl = rt(x).getClass("CAEAGLLayer");
    for (Class c = lc; eagl && c; c = rt(x).superclass(c))
        if (c == eagl) { l.contentsScale = 1; break; }
    l.needsDisplay = true;
}

id v_init(Ctx& x, id self, SEL) { return id(sendRect(x, self, rt(x).sel("initWithFrame:"), {0, 0, 0, 0})); }
id v_initWithFrame(Ctx& x, id self, SEL, CGRect f) {
    ensureLayer(x, self);
    layerSetFrame(x, V(x, self).layer, CG::toG(f));
    return self;
}
void v_dealloc(Ctx& x, id self, SEL) {
    if (ViewData* d = rt(x).hostIf<ViewData>(self)) {
        auto subs = std::move(d->subviews);
        d->subviews.clear();
        for (id s : subs) { if (ViewData* sd = rt(x).hostIf<ViewData>(s)) sd->superview = 0; rt(x).release(x.cpu, s); }
        auto grs = std::move(d->gestureRecognizers);
        d->gestureRecognizers.clear();
        for (id g : grs) rt(x).release(x.cpu, g);
        const id layer = d->layer, bg = d->backgroundColor, root = d->rootViewController;
        d->layer = d->backgroundColor = d->rootViewController = 0;
        if (layer) { layerData(x, layer).delegate = 0; layerRemoveFromSuperlayer(x, layer); rt(x).release(x.cpu, layer); }
        if (bg) rt(x).release(x.cpu, bg);
        if (root) rt(x).release(x.cpu, root);
        auto& u = ui(x);
        u.windows.erase(std::remove(u.windows.begin(), u.windows.end(), self), u.windows.end());
        if (u.keyWindow == self) u.keyWindow = 0;
        if (u.firstResponder == self) { u.firstResponder = 0; customKeyboardFocus(x, self, false); }
        for (auto& t : u.activeTouches) if (t.view == self) t.view = 0;
    }
    setNeedsComposite(x);
    rt(x).disposeInstance(x.cpu, self);
}
id v_layer(Ctx& x, id self, SEL) { return viewLayer(x, self); }
// -[UIView recursiveDescription] (UIKit's debugging aid): one line per view, indented.
void describeTree(Ctx& x, id v, int depth, std::string& out) {
    if (!v || depth > 64) return;
    const ViewData& d = V(x, v);
    const LayerData& l = layerData(x, viewLayer(x, v));
    char line[320];
    std::snprintf(line, sizeof line, "%*s<%s: 0x%x; frame = (%g %g; %g %g)%s%s; alpha = %g; bg = (%.2f %.2f %.2f %.2f)%s>\n",
                  depth * 3, "", rt(x).objectClassName(v).c_str(), v, l.position.x - l.bounds.w / 2, l.position.y - l.bounds.h / 2,
                  l.bounds.w, l.bounds.h, l.hidden ? "; hidden" : "", l.opaque ? "; opaque" : "", l.opacity,
                  l.background.r, l.background.g, l.background.b, l.background.a, l.contents ? "; contents" : "");
    out += line;
    for (id sub : d.subviews) describeTree(x, sub, depth + 1, out);
}
id v_recursiveDescription(Ctx& x, id self, SEL) {
    std::string out;
    describeTree(x, self, 0, out);
    return makeString(x, out);
}

// ---- geometry
void autoresize(Ctx& x, id view, G::Size oldSuper, G::Size newSuper) {
    ViewData& d = V(x, view);
    const uint32_t m = d.autoresizingMask;
    if (!m) return;
    G::Rect f = layerFrame(layerData(x, viewLayer(x, view)));
    auto axis = [](float& pos, float& size, float oldTotal, float newTotal, bool flexLo, bool flexSize, bool flexHi) {
        const float delta = newTotal - oldTotal;
        if (delta == 0 || !(flexLo || flexSize || flexHi)) return;
        const float lo = pos, hi = oldTotal - pos - size;
        float sum = (flexLo ? lo : 0) + (flexSize ? size : 0) + (flexHi ? hi : 0);
        const int n = int(flexLo) + int(flexSize) + int(flexHi);
        auto share = [&](float v) { return sum > 0 ? delta * v / sum : delta / float(n); };
        if (flexLo) pos += share(lo);
        if (flexSize) size += share(size);
    };
    axis(f.x, f.w, oldSuper.w, newSuper.w, m & 1, m & 2, m & 4);
    axis(f.y, f.h, oldSuper.h, newSuper.h, m & 8, m & 16, m & 32);
    sendRectArg(x, view, "setFrame:", f);
}
void boundsSizeChanged(Ctx& x, id self, G::Size oldSize, G::Size newSize) {
    if (oldSize.w == newSize.w && oldSize.h == newSize.h) return;
    ViewData& d = V(x, self);
    d.needsLayout = true;
    if (d.autoresizesSubviews) for (id s : std::vector<id>(d.subviews)) autoresize(x, s, oldSize, newSize);
    if (d.contentMode == 3) layerData(x, viewLayer(x, self)).needsDisplay = true;
    else if (newSize.w > 0 && newSize.h > 0 && !layerData(x, viewLayer(x, self)).backing) layerData(x, viewLayer(x, self)).needsDisplay = true;
}
void v_frame(Ctx& x, GuestPtr ret, id self, SEL) { CG::writeStruct(x, ret, CG::fromG(layerFrame(layerData(x, viewLayer(x, self))))); }
void v_setFrame(Ctx& x, id self, SEL, CGRect f) { setViewFrame(x, self, CG::toG(f)); }
void v_bounds(Ctx& x, GuestPtr ret, id self, SEL) { CG::writeStruct(x, ret, CG::fromG(layerData(x, viewLayer(x, self)).bounds)); }
void v_setBounds(Ctx& x, id self, SEL, CGRect b) {
    LayerData& l = layerData(x, viewLayer(x, self));
    const G::Size old{l.bounds.w, l.bounds.h};
    l.bounds = CG::toG(b).standardized();
    setNeedsComposite(x);
    boundsSizeChanged(x, self, old, {l.bounds.w, l.bounds.h});
}
void v_center(Ctx& x, GuestPtr ret, id self, SEL) {
    const LayerData& l = layerData(x, viewLayer(x, self));
    // center is the position when the anchor is (0.5, 0.5); UIKit keeps it that way
    CG::writeStruct(x, ret, CG::fromG(l.position));
}
void v_setCenter(Ctx& x, id self, SEL, CGPoint c) { layerData(x, viewLayer(x, self)).position = CG::toG(c); setNeedsComposite(x); }
void v_transform(Ctx& x, GuestPtr ret, id self, SEL) { CG::writeStruct(x, ret, CG::fromG(affineOf(layerData(x, viewLayer(x, self)).transform))); }
void v_setTransform(Ctx& x, id self, SEL, CGAffineTransform t) { layerData(x, viewLayer(x, self)).transform = from2D(CG::toG(t)); setNeedsComposite(x); }

// ---- appearance
id v_backgroundColor(Ctx& x, id self, SEL) { return V(x, self).backgroundColor; }
void v_setBackgroundColor(Ctx& x, id self, SEL, id c) {
    ViewData& d = V(x, self);
    if (c) rt(x).retain(x.cpu, c);
    const id old = d.backgroundColor;
    d.backgroundColor = c;
    if (old) rt(x).release(x.cpu, old);
    LayerData& l = layerData(x, viewLayer(x, self));
    l.background = c ? uiColor(x, c) : G::Color{};
    l.backgroundPattern = c ? uiColorPattern(x, c) : nullptr;
    if (l.backgroundPattern) { l.background = {}; }
    setNeedsComposite(x);
}
float v_alpha(Ctx& x, id self, SEL) { return layerData(x, viewLayer(x, self)).opacity; }
void v_setAlpha(Ctx& x, id self, SEL, float a) { layerData(x, viewLayer(x, self)).opacity = std::clamp(a, 0.0f, 1.0f); setNeedsComposite(x); }
bool v_hidden(Ctx& x, id self, SEL) { return layerData(x, viewLayer(x, self)).hidden; }
void v_setHidden(Ctx& x, id self, SEL, bool h) { layerData(x, viewLayer(x, self)).hidden = h; setNeedsComposite(x); }
bool v_opaque(Ctx& x, id self, SEL) { return layerData(x, viewLayer(x, self)).opaque; }
void v_setOpaque(Ctx& x, id self, SEL, bool o) { layerData(x, viewLayer(x, self)).opaque = o; }
bool v_clips(Ctx& x, id self, SEL) { return layerData(x, viewLayer(x, self)).masksToBounds; }
void v_setClips(Ctx& x, id self, SEL, bool c) { layerData(x, viewLayer(x, self)).masksToBounds = c; setNeedsComposite(x); }
int32_t v_contentMode(Ctx& x, id self, SEL) { return V(x, self).contentMode; }
void v_setContentMode(Ctx& x, id self, SEL, int32_t m) { V(x, self).contentMode = m; layerData(x, viewLayer(x, self)).gravity = int(gravityForMode(m)); setNeedsComposite(x); }
float v_contentScale(Ctx& x, id self, SEL) { return layerData(x, viewLayer(x, self)).contentsScale; }
void v_setContentScale(Ctx& x, id self, SEL, float s) { LayerData& l = layerData(x, viewLayer(x, self)); l.contentsScale = s > 0 ? s : 1; l.needsDisplay = true; }
int32_t v_tag(Ctx& x, id self, SEL) { return V(x, self).tag; }
void v_setTag(Ctx& x, id self, SEL, int32_t t) { V(x, self).tag = t; }
bool v_userInteraction(Ctx& x, id self, SEL) { return V(x, self).userInteraction; }
void v_setUserInteraction(Ctx& x, id self, SEL, bool b) { V(x, self).userInteraction = b; }
bool v_multiTouch(Ctx& x, id self, SEL) { return V(x, self).multipleTouch; }
void v_setMultiTouch(Ctx& x, id self, SEL, bool b) { V(x, self).multipleTouch = b; }
bool v_exclusiveTouch(Ctx& x, id self, SEL) { return V(x, self).exclusiveTouch; }
void v_setExclusiveTouch(Ctx& x, id self, SEL, bool b) { V(x, self).exclusiveTouch = b; }
uint32_t v_autoresizingMask(Ctx& x, id self, SEL) { return V(x, self).autoresizingMask; }
void v_setAutoresizingMask(Ctx& x, id self, SEL, uint32_t m) { V(x, self).autoresizingMask = m; }
bool v_autoresizesSubviews(Ctx& x, id self, SEL) { return V(x, self).autoresizesSubviews; }
void v_setAutoresizesSubviews(Ctx& x, id self, SEL, bool b) { V(x, self).autoresizesSubviews = b; }
bool v_clearsContext(Ctx& x, id self, SEL) { return V(x, self).clearsContextBeforeDrawing; }
void v_setClearsContext(Ctx& x, id self, SEL, bool b) { V(x, self).clearsContextBeforeDrawing = b; }
id v_tintColor(Ctx& x, id, SEL) { return makeUIColor(x, {0, 0.478f, 1, 1}); }
void v_ignoreObj(Ctx&, id, SEL, id) {}
void v_ignoreBool(Ctx&, id, SEL, bool) {}

// ---- hierarchy
id v_superview(Ctx& x, id self, SEL) { return V(x, self).superview; }
id v_subviews(Ctx& x, id self, SEL) { return Foundation::makeArray(x, V(x, self).subviews); }
id v_window(Ctx& x, id self, SEL) { return viewWindow(x, self); }

void syncLayerOrder(Ctx& x, id self) {
    // Keep subview layers in subview order, preserving non-view sublayers' relative positions at the front.
    ViewData& d = V(x, self);
    LayerData& l = layerData(x, viewLayer(x, self));
    std::vector<id> viewLayers;
    for (id s : d.subviews) viewLayers.push_back(viewLayer(x, s));
    std::vector<id> others;
    for (id sl : l.sublayers) if (std::find(viewLayers.begin(), viewLayers.end(), sl) == viewLayers.end()) others.push_back(sl);
    std::vector<id> merged;
    // non-view layers stay where they were relative to the view layers that preceded them
    size_t vi = 0;
    for (id sl : l.sublayers) {
        if (std::find(others.begin(), others.end(), sl) != others.end()) merged.push_back(sl);
        else if (vi < viewLayers.size()) merged.push_back(viewLayers[vi++]);
    }
    while (vi < viewLayers.size()) merged.push_back(viewLayers[vi++]);
    l.sublayers = merged;
    setNeedsComposite(x);
}

void notifyMoveToWindow(Ctx& x, id view, id newWindow, bool will) {
    rt(x).send(x.cpu, view, will ? "willMoveToWindow:" : "didMoveToWindow", will ? std::initializer_list<uint32_t>{newWindow} : std::initializer_list<uint32_t>{});
    for (id s : std::vector<id>(V(x, view).subviews)) notifyMoveToWindow(x, s, newWindow, will);
}
bool isRootOfWindow(Ctx& x, id vc) {
    for (id w : ui(x).windows) if (V(x, w).rootViewController == vc) return true;
    return false;
}
void vcAppearance(Ctx& x, id view, bool appearing) {
    std::vector<id> controllers;
    std::function<void(id)> collect = [&](id v) {
        const id vc = V(x, v).viewController;
        if (vc && !(VC(x, vc).appearanceByApp && !isRootOfWindow(x, vc)) && VC(x, vc).appeared != appearing) {
            VC(x, vc).appeared = appearing;
            controllers.push_back(vc);
        }
        for (id child : std::vector<id>(V(x, v).subviews)) collect(child);
    };
    collect(view);
    for (id vc : controllers) {
        if (VC(x, vc).appeared == appearing) rt(x).send(x.cpu, vc, appearing ? "viewWillAppear:" : "viewWillDisappear:", {0});
    }
    // Initial layout is synchronous with showing the hierarchy. In particular,
    // a GL view allocates its drawable and notifies its director during layout;
    // code after makeKeyAndVisible must not see an uninitialized scene.
    if (appearing) layoutIfNeeded(x, view);
    for (id vc : controllers) {
        if (VC(x, vc).appeared == appearing) rt(x).send(x.cpu, vc, appearing ? "viewDidAppear:" : "viewDidDisappear:", {0});
    }
}

void insertSubview(Ctx& x, id self, id view, long index) {
    if (!view || view == self) return;
    auto& r = rt(x);
    r.retain(x.cpu, view);
    const id oldSuper = V(x, view).superview;
    const id oldWindow = viewWindow(x, view);
    const id newWindow = isWindowObj(x, self) ? self : viewWindow(x, self);
    if (oldSuper == self) {
        // reordering within the same superview: no move notifications
        auto& v = V(x, self).subviews;
        auto it = std::find(v.begin(), v.end(), view);
        if (it != v.end()) { v.erase(it); r.release(x.cpu, view); }
        if (index < 0 || size_t(index) > v.size()) v.push_back(view); else v.insert(v.begin() + index, view);
        layerAddSublayer(x, viewLayer(x, self), viewLayer(x, view));
        syncLayerOrder(x, self);
        return;
    }
    r.send(x.cpu, view, "willMoveToSuperview:", {self});
    if (oldWindow != newWindow) notifyMoveToWindow(x, view, newWindow, true);
    if (oldSuper) {
        r.send(x.cpu, oldSuper, "willRemoveSubview:", {view});
        auto& v = V(x, oldSuper).subviews;
        auto it = std::find(v.begin(), v.end(), view);
        if (it != v.end()) { v.erase(it); r.release(x.cpu, view); }
    }
    auto& v = V(x, self).subviews;
    if (index < 0 || size_t(index) > v.size()) v.push_back(view); else v.insert(v.begin() + index, view);
    V(x, view).superview = self;
    layerAddSublayer(x, viewLayer(x, self), viewLayer(x, view));
    syncLayerOrder(x, self);
    r.send(x.cpu, view, "didMoveToSuperview");
    r.send(x.cpu, self, "didAddSubview:", {view});
    if (oldWindow != newWindow) {
        notifyMoveToWindow(x, view, newWindow, false);
        if (newWindow && V(x, newWindow).visible) vcAppearance(x, view, true);
        else if (oldWindow) vcAppearance(x, view, false);
    }
    V(x, self).needsLayout = true;
}
void v_addSubview(Ctx& x, id self, SEL, id view) { insertSubview(x, self, view, -1); }
void v_insertAt(Ctx& x, id self, SEL, id view, int32_t i) { insertSubview(x, self, view, i); }
long indexOf(Ctx& x, id self, id sub) {
    auto& v = V(x, self).subviews;
    auto it = std::find(v.begin(), v.end(), sub);
    return it == v.end() ? -1 : long(it - v.begin());
}
void v_insertAbove(Ctx& x, id self, SEL, id view, id sib) {
    long i = indexOf(x, self, sib);
    if (V(x, view).superview == self && indexOf(x, self, view) < i) --i;
    insertSubview(x, self, view, i < 0 ? -1 : i + 1);
}
void v_insertBelow(Ctx& x, id self, SEL, id view, id sib) {
    long i = indexOf(x, self, sib);
    if (V(x, view).superview == self && indexOf(x, self, view) < i) --i;
    insertSubview(x, self, view, i < 0 ? 0 : i);
}
void v_bringToFront(Ctx& x, id self, SEL, id view) { if (V(x, view).superview == self) insertSubview(x, self, view, -1); }
void v_sendToBack(Ctx& x, id self, SEL, id view) { if (V(x, view).superview == self) insertSubview(x, self, view, 0); }
void v_exchange(Ctx& x, id self, SEL, int32_t a, int32_t b) {
    auto& v = V(x, self).subviews;
    if (a < 0 || b < 0 || size_t(a) >= v.size() || size_t(b) >= v.size()) return;
    std::swap(v[size_t(a)], v[size_t(b)]);
    syncLayerOrder(x, self);
}
void v_removeFromSuperview(Ctx& x, id self, SEL) {
    const id sup = V(x, self).superview;
    if (!sup) return;
    auto& r = rt(x);
    r.retain(x.cpu, self);
    const id oldWindow = viewWindow(x, self);
    r.send(x.cpu, self, "willMoveToSuperview:", {0});
    if (oldWindow) { vcAppearance(x, self, false); notifyMoveToWindow(x, self, 0, true); }
    r.send(x.cpu, sup, "willRemoveSubview:", {self});
    auto& v = V(x, sup).subviews;
    auto it = std::find(v.begin(), v.end(), self);
    if (it != v.end()) { v.erase(it); r.release(x.cpu, self); }
    V(x, self).superview = 0;
    layerRemoveFromSuperlayer(x, viewLayer(x, self));
    r.send(x.cpu, self, "didMoveToSuperview");
    if (oldWindow) notifyMoveToWindow(x, self, 0, false);
    // first responder inside the removed subtree resigns
    auto& u = ui(x);
    for (id fr = u.firstResponder; fr && isView(x, fr); fr = V(x, fr).superview) if (fr == self) {
        const id responder = u.firstResponder; u.firstResponder = 0;
        customKeyboardFocus(x, responder, false); break;
    }
    autoreleased(x, self);
}
void v_hookObj(Ctx&, id, SEL, id) {}
void v_hook(Ctx&, id, SEL) {}
bool v_isDescendant(Ctx& x, id self, SEL, id other) {
    for (id v = self; v; v = V(x, v).superview) if (v == other) return true;
    return false;
}
id findTag(Ctx& x, id view, int32_t tag) {
    if (V(x, view).tag == tag) return view;
    for (id s : V(x, view).subviews) if (const id f = findTag(x, s, tag)) return f;
    return 0;
}
id v_viewWithTag(Ctx& x, id self, SEL, int32_t tag) { return findTag(x, self, tag); }
id v_nextResponder(Ctx& x, id self, SEL) {
    ViewData& d = V(x, self);
    if (d.viewController) return d.viewController;
    if (d.isWindow) return ui(x).app;
    return d.superview;
}

// ---- layout & drawing
void v_setNeedsLayout(Ctx& x, id self, SEL) { V(x, self).needsLayout = true; }
void v_layoutIfNeeded(Ctx& x, id self, SEL) { layoutIfNeeded(x, self); }
void v_layoutSubviews(Ctx& x, id self, SEL) {
    const id vc = V(x, self).viewController;
    if (vc) {
        rt(x).send(x.cpu, vc, "viewWillLayoutSubviews");
        rt(x).send(x.cpu, vc, "viewDidLayoutSubviews");
    }
}
void v_setNeedsDisplay(Ctx& x, id self, SEL) { layerData(x, viewLayer(x, self)).needsDisplay = true; setNeedsComposite(x); }
void v_setNeedsDisplayInRect(Ctx& x, id self, SEL, CGRect) { layerData(x, viewLayer(x, self)).needsDisplay = true; setNeedsComposite(x); }
void v_drawRect(Ctx&, id, SEL, CGRect) {}
void v_drawLayerInContext(Ctx& x, id self, SEL, id layer, id ctx) {
    CG::pushContext(x, ctx);
    const G::Rect b = layerData(x, layer).bounds;
    try { sendRect(x, self, rt(x).sel("drawRect:"), b); } catch (...) { CG::popContext(x); throw; }
    CG::popContext(x);
}
void v_sizeThatFits(Ctx& x, GuestPtr ret, id self, SEL, CGSize) {
    const G::Rect b = layerData(x, viewLayer(x, self)).bounds;
    CG::writeStruct(x, ret, CGSize{b.w, b.h});
}
void v_sizeToFit(Ctx& x, id self, SEL) {
    const G::Rect b = layerData(x, viewLayer(x, self)).bounds;
    const G::Size s = getSize(x, self, rt(x).sel("sizeThatFits:"), {fbits(b.w), fbits(b.h)});
    G::Rect f = layerFrame(layerData(x, viewLayer(x, self)));
    f.w = s.w; f.h = s.h;
    sendRectArg(x, self, "setFrame:", f);
}

// ---- hit testing & conversion
bool v_pointInside(Ctx& x, id self, SEL, CGPoint p, id) { return layerData(x, viewLayer(x, self)).bounds.contains(CG::toG(p)); }
id v_hitTest(Ctx& x, id self, SEL, CGPoint p, id event) {
    ViewData& d = V(x, self);
    const LayerData& l = layerData(x, d.layer ? d.layer : viewLayer(x, self));
    if (l.hidden || !d.userInteraction || l.opacity < 0.01f) return 0;
    if (!sendBool(x, self, "pointInside:withEvent:", {fbits(p.x), fbits(p.y), event})) return 0;
    const std::vector<id> subs = d.subviews;
    for (auto it = subs.rbegin(); it != subs.rend(); ++it) {
        const LayerData& sl = layerData(x, viewLayer(x, *it));
        const G::Point sp = layerToSuper(sl).inverted().apply(CG::toG(p));
        const id h = id(rt(x).send(x.cpu, *it, "hitTest:withEvent:", {fbits(sp.x), fbits(sp.y), event}));
        if (h) return h;
    }
    return self;
}
void v_convertPointTo(Ctx& x, GuestPtr ret, id self, SEL, CGPoint p, id to) { CG::writeStruct(x, ret, CG::fromG(convertPoint(x, CG::toG(p), self, to))); }
void v_convertPointFrom(Ctx& x, GuestPtr ret, id self, SEL, CGPoint p, id from) { CG::writeStruct(x, ret, CG::fromG(convertPoint(x, CG::toG(p), from, self))); }
G::Affine viewToScreen(Ctx& x, id v) {
    if (!v) return {};
    const id w = isWindowObj(x, v) ? v : viewWindow(x, v);
    G::Affine t = viewToWindow(x, v);
    if (w) t = t.then(layerToSuper(layerData(x, viewLayer(x, w))));
    return t;
}
void v_convertRectTo(Ctx& x, GuestPtr ret, id self, SEL, CGRect r, id to) {
    const G::Affine a = viewToScreen(x, self);
    const G::Affine b = to ? viewToScreen(x, to) : (viewWindow(x, self) ? viewToScreen(x, viewWindow(x, self)) : G::Affine{});
    CG::writeStruct(x, ret, CG::fromG(a.then(b.inverted()).applyRect(CG::toG(r))));
}
void v_convertRectFrom(Ctx& x, GuestPtr ret, id self, SEL, CGRect r, id from) {
    const G::Affine a = from ? viewToScreen(x, from) : (viewWindow(x, self) ? viewToScreen(x, viewWindow(x, self)) : G::Affine{});
    const G::Affine b = viewToScreen(x, self);
    CG::writeStruct(x, ret, CG::fromG(a.then(b.inverted()).applyRect(CG::toG(r))));
}
bool v_endEditing(Ctx& x, id, SEL, bool) { if (ui(x).firstResponder) rt(x).send(x.cpu, ui(x).firstResponder, "resignFirstResponder"); return true; }

// ---- gesture recognizers (state lives in Gestures.cpp; the view only keeps the list)
id v_gestures(Ctx& x, id self, SEL) { auto& g = V(x, self).gestureRecognizers; return g.empty() ? 0 : Foundation::makeArray(x, g); }
void v_addGesture(Ctx& x, id self, SEL, id g) {
    if (!g) return;
    auto& v = V(x, self).gestureRecognizers;
    if (std::find(v.begin(), v.end(), g) != v.end()) return;
    v.push_back(rt(x).retain(x.cpu, g));
    rt(x).send(x.cpu, g, "_hvmSetView:", {self});
}
void v_removeGesture(Ctx& x, id self, SEL, id g) {
    auto& v = V(x, self).gestureRecognizers;
    auto it = std::find(v.begin(), v.end(), g);
    if (it == v.end()) return;
    v.erase(it);
    rt(x).send(x.cpu, g, "_hvmSetView:", {0});
    rt(x).release(x.cpu, g);
}

// ---- animations: applied immediately, completions fire after the duration.
struct AnimState {
    explicit AnimState(Process&) {}
    struct Block { double duration = 0.2, delay = 0; id delegate = 0; SEL didStop = 0, willStart = 0; id animID = 0; uint32_t context = 0; };
    std::vector<Block> stack;
    bool enabled = true;
};
AnimState& AS(Ctx& x) { return x.proc.service<AnimState>(); }
void scheduleCompletion(Ctx& x, double after, uint32_t block) {
    if (!block) return;
    const uint32_t b = ObjC::blockCopy(x, block);
    Process* p = &x.proc;
    Foundation::mainRunLoop(x.proc).addTimer(std::max(0.0, after), 0, false, [p, b](CPU::Cpu& c) {
        Ctx cx{*p, c, p->mem()};
        ObjC::callBlock(cx, b, {1});   // finished = YES
        ObjC::blockRelease(cx, b);
    });
}
void runAnimations(Ctx& x, uint32_t animations) { if (animations) ObjC::callBlock(x, animations); setNeedsComposite(x); }
void vc_animate(Ctx& x, id, SEL, double d, uint32_t anim) { runAnimations(x, anim); }
void vc_animateCompletion(Ctx& x, id, SEL, double d, uint32_t anim, uint32_t comp) { runAnimations(x, anim); scheduleCompletion(x, d, comp); }
void vc_animateFull(Ctx& x, id, SEL, double d, double delay, uint32_t, uint32_t anim, uint32_t comp) {
    if (delay > 0 && anim) {
        // keep the ordering apps expect: changes land after the delay
        const uint32_t a = ObjC::blockCopy(x, anim), c = comp ? ObjC::blockCopy(x, comp) : 0;
        Process* p = &x.proc;
        Foundation::mainRunLoop(x.proc).addTimer(delay, 0, false, [p, a, c, d](CPU::Cpu& cpu) {
            Ctx cx{*p, cpu, p->mem()};
            runAnimations(cx, a);
            ObjC::blockRelease(cx, a);
            if (c) { scheduleCompletion(cx, d, c); ObjC::blockRelease(cx, c); }
        });
        return;
    }
    runAnimations(x, anim);
    scheduleCompletion(x, d + delay, comp);
}
void vc_animateSpring(Ctx& x, id s, SEL c, double d, double delay, float, float, uint32_t opts, uint32_t anim, uint32_t comp) {
    vc_animateFull(x, s, c, d, delay, opts, anim, comp);
}
void vc_transition(Ctx& x, id, SEL, id, double d, uint32_t, uint32_t anim, uint32_t comp) { runAnimations(x, anim); scheduleCompletion(x, d, comp); }
void vc_transitionFromTo(Ctx& x, id, SEL, id from, id to, double d, uint32_t opts, uint32_t comp) {
    // UIViewAnimationOptionShowHideTransitionViews (1<<8): hide/show instead of remove/add
    if (opts & (1u << 8)) { rt(x).send(x.cpu, from, "setHidden:", {1}); rt(x).send(x.cpu, to, "setHidden:", {0}); }
    else if (from && to) {
        const id sup = V(x, from).superview;
        if (sup) { insertSubview(x, sup, to, indexOf(x, sup, from)); rt(x).send(x.cpu, from, "removeFromSuperview"); }
    }
    scheduleCompletion(x, d, comp);
}
void vc_begin(Ctx& x, id, SEL, id animID, uint32_t ctx) {
    AnimState::Block b;
    b.animID = animID ? rt(x).retain(x.cpu, animID) : 0;
    b.context = ctx;
    AS(x).stack.push_back(b);
}
// The `finished` argument of a +setAnimationDidStopSelector: callback. UIKit documents it as an
// NSNumber (animationDidStop:finished:(NSNumber *)finished context:), and code that sends it
// -boolValue crashes on a raw 1 (Minecraft: Story Mode's ActivityIndicator). Other apps declare
// it BOOL and test the register's low byte, which an NSNumber pointer can leave 0 (Canabalt's
// Scores overlay stayed up). The method's own type encoding says which it declared.
uint32_t finishedArg(Ctx& x, id delegate, SEL sel) {
    std::string types = rt(x).methodTypes(rt(x).classOf(delegate), sel);
    std::string args;   // return, self, _cmd, then the arguments, without the offsets
    for (size_t i = 0; i < types.size(); ++i) {
        const char c = types[i];
        if (std::isdigit(static_cast<unsigned char>(c)) || c == 'r' || c == 'n' || c == 'N' || c == 'o' || c == 'O' || c == 'R' || c == 'V') continue;
        args += c;
        if (c == '^') { if (i + 1 < types.size()) args += types[++i]; }   // ^v: one argument
        else if (c == '@' && i + 1 < types.size() && types[i + 1] == '?') ++i;   // block
    }
    // args: [ret][@][:][animationID][finished][context]; pointer types take two characters.
    size_t pos = 0, index = 0;
    char finishedType = 0;
    while (pos < args.size()) {
        const char c = args[pos];
        if (index == 4) { finishedType = c; break; }
        pos += c == '^' ? 2 : 1;
        ++index;
    }
    if (finishedType == 'c' || finishedType == 'B' || finishedType == 'C' || finishedType == 'i' || finishedType == 'I') return 1;
    return Foundation::makeBool(x, true);
}
void vc_commit(Ctx& x, id, SEL) {
    auto& st = AS(x).stack;
    if (st.empty()) return;
    AnimState::Block b = st.back();
    st.pop_back();
    setNeedsComposite(x);
    auto& r = rt(x);
    if (b.delegate && b.willStart) r.send(x.cpu, b.delegate, b.willStart, {b.animID, b.context});
    if (b.delegate && b.didStop) {
        r.retain(x.cpu, b.delegate);
        Process* p = &x.proc;
        Foundation::mainRunLoop(x.proc).addTimer(b.duration + b.delay, 0, false, [p, b](CPU::Cpu& c) {
            Ctx cx{*p, c, p->mem()};
            rt(cx).send(c, b.delegate, b.didStop, {b.animID, finishedArg(cx, b.delegate, b.didStop), b.context});
            rt(cx).release(c, b.delegate);
            if (b.animID) rt(cx).release(c, b.animID);
        });
    } else if (b.animID) r.release(x.cpu, b.animID);
}
AnimState::Block* top(Ctx& x) { auto& st = AS(x).stack; return st.empty() ? nullptr : &st.back(); }
void vc_setDuration(Ctx& x, id, SEL, double d) { if (auto* b = top(x)) b->duration = d; }
void vc_setDelay(Ctx& x, id, SEL, double d) { if (auto* b = top(x)) b->delay = d; }
void vc_setDelegate(Ctx& x, id, SEL, id d) { if (auto* b = top(x)) b->delegate = d; }
void vc_setDidStop(Ctx& x, id, SEL, SEL s) { if (auto* b = top(x)) b->didStop = s; }
void vc_setWillStart(Ctx& x, id, SEL, SEL s) { if (auto* b = top(x)) b->willStart = s; }
void vc_ignoreInt(Ctx&, id, SEL, int32_t) {}
void vc_ignoreFloat(Ctx&, id, SEL, float) {}
void vc_ignoreBool(Ctx&, id, SEL, bool) {}
void vc_setTransition(Ctx&, id, SEL, int32_t, id, bool) {}
void vc_setEnabled(Ctx& x, id, SEL, bool e) { AS(x).enabled = e; }
bool vc_enabled(Ctx& x, id, SEL) { return AS(x).enabled; }
void vc_withoutAnimation(Ctx& x, id, SEL, uint32_t block) { if (block) ObjC::callBlock(x, block); }

// ================================================================ UIWindow ===

id w_initWithFrame(Ctx& x, id self, SEL s, CGRect f) {
    v_initWithFrame(x, self, s, f);
    V(x, self).isWindow = true;
    auto& u = ui(x);
    if (std::find(u.windows.begin(), u.windows.end(), self) == u.windows.end()) u.windows.push_back(self);
    return self;
}
void setVisible(Ctx& x, id self, bool vis) {
    ViewData& d = V(x, self);
    if (d.visible == vis) return;
    d.visible = vis;
    auto& u = ui(x);
    if (vis) {
        if (std::find(u.windows.begin(), u.windows.end(), self) == u.windows.end()) u.windows.push_back(self);
        // UIApplication tracks windows without owning them. The application
        // must retain its windows; releasing a visible overlay dismisses it.
        layerData(x, viewLayer(x, self)).hidden = false;
        vcAppearance(x, self, true);
        if (d.isWindow) Foundation::postNotification(x, "UIWindowDidBecomeVisibleNotification", self);
    } else {
        vcAppearance(x, self, false);
        if (d.isWindow) Foundation::postNotification(x, "UIWindowDidBecomeHiddenNotification", self);
    }
    setNeedsComposite(x);
}
void w_makeKey(Ctx& x, id self, SEL) {
    auto& u = ui(x);
    if (u.keyWindow == self) return;
    const id old = u.keyWindow;
    if (old) { V(x, old).isKey = false; rt(x).send(x.cpu, old, "resignKeyWindow"); }
    u.keyWindow = self;
    V(x, self).isKey = true;
    rt(x).send(x.cpu, self, "becomeKeyWindow");
    Foundation::postNotification(x, "UIWindowDidBecomeKeyNotification", self);
}
void w_makeKeyAndVisible(Ctx& x, id self, SEL s) {
    setVisible(x, self, true);
    w_makeKey(x, self, s);
    // iOS turns a shown window's controller that refuses the current orientation right away,
    // before the app's next line: cocos2d builds its first scene from the view's size just
    // after makeKeyAndVisible, and Forlorn's title was laid out upright when turned later.
    rotateLegacyControllers(x, "window shown", LegacyTurn::RefusedOnly);
}
void w_setHidden(Ctx& x, id self, SEL s, bool h) { v_setHidden(x, self, s, h); setVisible(x, self, !h); }
bool w_isKey(Ctx& x, id self, SEL) { return V(x, self).isKey; }
float w_level(Ctx& x, id self, SEL) { return V(x, self).windowLevel; }
void w_setLevel(Ctx& x, id self, SEL, float l) { V(x, self).windowLevel = l; setNeedsComposite(x); }
id w_screen(Ctx& x, id, SEL) { return ui(x).mainScreen; }
id w_root(Ctx& x, id self, SEL) { return V(x, self).rootViewController; }

// The screen minus the safe-area insets (issue #281, mode 4); the whole screen when none are set.
G::Rect safeScreen(Ctx& x) {
    auto& u = ui(x);
    const float l = std::min(u.safeLeft, u.screenW), t = std::min(u.safeTop, u.screenH);
    return {l, t, std::max(0.0f, u.screenW - l - std::min(u.safeRight, u.screenW - l)),
            std::max(0.0f, u.screenH - t - std::min(u.safeBottom, u.screenH - t))};
}
G::Rect intersectRects(const G::Rect& a, const G::Rect& b) {
    const float x0 = std::max(a.x, b.x), y0 = std::max(a.y, b.y);
    const float x1 = std::min(a.x + a.w, b.x + b.w), y1 = std::min(a.y + a.h, b.y + b.h);
    return {x0, y0, std::max(0.0f, x1 - x0), std::max(0.0f, y1 - y0)};
}
G::Rect applicationFrame(Ctx& x) {
    auto& u = ui(x);
    G::Rect base;
    if (u.statusBarHidden) base = {0, 0, u.screenW, u.screenH};
    // UIKit values: LandscapeRight (3) has the home button on the right, so the UI's top
    // (and the status bar) is the device's right edge; LandscapeLeft (4) is the mirror.
    else switch (u.statusBarOrientation) {
        case 3: base = {0, 0, u.screenW - 20, u.screenH}; break;
        case 4: base = {20, 0, u.screenW - 20, u.screenH}; break;
        case 2: base = {0, 0, u.screenW, u.screenH - 20}; break;
        default: base = {0, 20, u.screenW, u.screenH - 20}; break;
    }
    return intersectRects(base, safeScreen(x));
}
// Lay out a root view controller's view for the current interface orientation (iOS 6 model:
// the window stays portrait; the root view is rotated).
void layoutRootView(Ctx& x, id window, id vc) {
    auto& u = ui(x);
    const id view = id(rt(x).send(x.cpu, vc, "view"));
    if (!view) return;
    const bool full = VC(x, vc).wantsFullScreen;
    G::Rect af = full ? safeScreen(x) : applicationFrame(x);
    LayerData& l = layerData(x, viewLayer(x, view));
    const int o = u.statusBarOrientation;
    const G::Size old{l.bounds.w, l.bounds.h};
    if (o == 3 || o == 4) {
        // LandscapeRight (3): the view's top turns to the device's right edge (+90 degrees).
        // Interface orientation is a discrete quarter-turn. Computing cos(pi/2)
        // in float leaves a residual skew, turning pixel-aligned backgrounds
        // into general paths and adding antialiasing drift at screen edges.
        l.transform = from2D(o == 3 ? G::Affine{0, 1, -1, 0, 0, 0} : G::Affine{0, -1, 1, 0, 0, 0});
        l.bounds = {0, 0, af.h, af.w};
        l.position = {af.x + af.w / 2, af.y + af.h / 2};
    } else if (o == 2) {
        l.transform = from2D(G::Affine{-1, 0, 0, -1, 0, 0});
        l.bounds = {0, 0, af.w, af.h};
        l.position = {af.x + af.w / 2, af.y + af.h / 2};
    } else {
        l.transform = identity3D();
        l.bounds = {0, 0, af.w, af.h};
        l.position = {af.x + af.w / 2, af.y + af.h / 2};
    }
    boundsSizeChanged(x, view, old, {l.bounds.w, l.bounds.h});
    (void)window;
    // Laid out for this orientation: rotateLegacyControllers must not turn it a second time
    // if the controller later stops being a window's root.
    VC(x, vc).legacyOrientation = o;
    setNeedsComposite(x);
}
const char* orientationName(int o) {
    switch (o) {
        case 2: return "portrait upside down";
        case 3: return "landscape right";
        case 4: return "landscape left";
        default: return "portrait";
    }
}
// Whether a view controller accepts an interface orientation. A class that overrides the
// pre-iOS 6 shouldAutorotateToInterfaceOrientation: is asked that; otherwise its
// supportedInterfaceOrientations mask decides.
bool controllerSupports(Ctx& x, id vc, int o) {
    auto& r = rt(x);
    auto& u = ui(x);
    if (r.respondsTo(vc, r.sel("shouldAutorotateToInterfaceOrientation:")) &&
        r.lookup(r.classOf(vc), r.sel("shouldAutorotateToInterfaceOrientation:")) != r.lookup(u.viewController, r.sel("shouldAutorotateToInterfaceOrientation:")))
        return sendBool(x, vc, "shouldAutorotateToInterfaceOrientation:", {uint32_t(o)});
    const uint32_t mask = uint32_t(r.send(x.cpu, vc, "supportedInterfaceOrientations"));
    return (mask & (1u << o)) != 0;
}
// Every change is logged with its cause, so a run log shows why a game ended up portrait.
void changeOrientation(Ctx& x, int o, id vc, const char* cause) {
    auto& u = ui(x);
    if (o == u.statusBarOrientation) return;
    x.proc.logf(LogLevel::Info, "Orientation: %s -> %s (%s, root view controller %s)", orientationName(u.statusBarOrientation),
                orientationName(o), cause, vc ? rt(x).objectClassName(vc).c_str() : "none");
    u.statusBarOrientation = o;
}
void w_setRoot(Ctx& x, id self, SEL, id vc) {
    ViewData& d = V(x, self);
    if (d.rootViewController == vc) return;
    const id old = d.rootViewController;
    if (old) {
        const id oldView = VC(x, old).view;
        if (oldView && V(x, oldView).superview == self) rt(x).send(x.cpu, oldView, "removeFromSuperview");
    }
    d.rootViewController = vc ? rt(x).retain(x.cpu, vc) : 0;
    if (old) rt(x).release(x.cpu, old);
    if (!vc) return;
    // Choose the interface orientation this controller supports (prefer the app's initial one).
    auto& u = ui(x);
    const int want = u.initialOrientation;
    int chosen = u.statusBarOrientation;
    if (controllerSupports(x, vc, want)) chosen = want;
    else for (int o : {1, 3, 4, 2}) {
        if (!controllerSupports(x, vc, o)) continue;
        if (u.plistLandscapeOnly && o <= 2) {
            // A controller that accepts portrait only, in an app that lists landscape only: iOS
            // keeps the app in landscape. Choosing portrait here turned the whole game and left
            // it there (a controller shown for Minecraft PE's keyboard).
            x.proc.logf(LogLevel::Info, "Orientation: stays %s (root view controller %s accepts portrait only, but the app's Info.plist allows landscape only)",
                        orientationName(u.statusBarOrientation), rt(x).objectClassName(vc).c_str());
            continue;
        }
        chosen = o;
        break;
    }
    changeOrientation(x, chosen, vc, "setRootViewController:");
    VC(x, vc).modalStyle = 0;
    const id view = id(rt(x).send(x.cpu, vc, "view"));
    layoutRootView(x, self, vc);
    if (view) insertSubview(x, self, view, -1);
}
void w_becomeKey(Ctx& x, id self, SEL sel) {
    if (sel == rt(x).sel("becomeKeyWindow")) Foundation::postNotification(x, "UIWindowDidBecomeKeyNotification", self);
    else Foundation::postNotification(x, "UIWindowDidResignKeyNotification", self);
}
id w_keyWindowClass(Ctx& x, id, SEL) { return ui(x).keyWindow; }
void w_convertPointToWindow(Ctx& x, GuestPtr ret, id self, SEL, CGPoint p, id to) {
    const G::Point s = layerToSuper(layerData(x, viewLayer(x, self))).apply(CG::toG(p));
    const G::Point r = to ? layerToSuper(layerData(x, viewLayer(x, to))).inverted().apply(s) : s;
    CG::writeStruct(x, ret, CG::fromG(r));
}
void w_convertPointFromWindow(Ctx& x, GuestPtr ret, id self, SEL, CGPoint p, id from) {
    const G::Point s = from ? layerToSuper(layerData(x, viewLayer(x, from))).apply(CG::toG(p)) : CG::toG(p);
    CG::writeStruct(x, ret, CG::fromG(layerToSuper(layerData(x, viewLayer(x, self))).inverted().apply(s)));
}

// ================================================================ UIScreen ===

id sc_main(Ctx& x, id, SEL) { return ui(x).mainScreen; }
id sc_screens(Ctx& x, id, SEL) { return Foundation::makeArray(x, {ui(x).mainScreen}); }
void sc_bounds(Ctx& x, GuestPtr ret, id, SEL) { CG::writeStruct(x, ret, CGRect{{0, 0}, {ui(x).screenW, ui(x).screenH}}); }
void sc_nativeBounds(Ctx& x, GuestPtr ret, id, SEL) { auto& u = ui(x); CG::writeStruct(x, ret, CGRect{{0, 0}, {u.screenW * u.scale, u.screenH * u.scale}}); }
void sc_appFrame(Ctx& x, GuestPtr ret, id, SEL) { CG::writeStruct(x, ret, CG::fromG(applicationFrame(x))); }
float sc_scale(Ctx& x, id, SEL) { return ui(x).scale; }
float sc_brightness(Ctx&, id, SEL) { return 0.8f; }
void sc_setBrightness(Ctx&, id, SEL, float) {}
void sc_setMode(Ctx&, id, SEL, id) {}
// UIAccessibility informal protocol (an NSObject category in UIKit): nothing reads it here.
void ax_set(Ctx&, id, SEL, id) {}
id ax_nil(Ctx&, id, SEL) { return 0; }
void ax_noop(Ctx&, id, SEL) {}
struct ModeData : ObjC::HostObject {};
id sc_currentMode(Ctx& x, id, SEL) { return autoreleased(x, rt(x).createInstance(rt(x).getClass("UIScreenMode"))); }
// -[UIScreen displayLinkWithTarget:selector:] forwards to CADisplayLink.
id sc_displayLink(Ctx& x, id, SEL, id target, SEL sel) {
    return id(rt(x).send(x.cpu, ui(x).displayLink, "displayLinkWithTarget:selector:", {target, sel}));
}
id sc_modes(Ctx& x, id s, SEL c) { return Foundation::makeArray(x, {sc_currentMode(x, s, c)}); }
void sm_size(Ctx& x, GuestPtr ret, id, SEL) { auto& u = ui(x); CG::writeStruct(x, ret, CGSize{u.screenW * u.scale, u.screenH * u.scale}); }
float sm_aspect(Ctx&, id, SEL) { return 1; }
id sc_nil(Ctx&, id, SEL) { return 0; }
int32_t sc_overscan(Ctx&, id, SEL) { return 0; }
float sc_zeroFloat(Ctx&, id, SEL) { return 0.0f; }

// ======================================================= UIViewController ===

id vc_init(Ctx& x, id self, SEL) { return id(rt(x).send(x.cpu, self, "initWithNibName:bundle:", {0, 0})); }
id vc_initWithNib(Ctx& x, id self, SEL, id nib, id bundle) {
    VCData& d = VC(x, self);
    if (nib) d.nibName = id(rt(x).send(x.cpu, nib, "copy"));
    if (bundle) d.nibBundle = rt(x).retain(x.cpu, bundle);
    return self;
}
id vc_initWithCoder(Ctx& x, id self, SEL, id coder) {
    auto& r = rt(x);
    VCData& d = VC(x, self);
    const id nib = id(r.send(x.cpu, coder, "decodeObjectForKey:", {makeString(x, "UINibName")}));
    if (nib) d.nibName = r.retain(x.cpu, nib);
    const id title = id(r.send(x.cpu, coder, "decodeObjectForKey:", {makeString(x, "UITitle")}));
    if (title) d.title = r.retain(x.cpu, title);
    d.wantsFullScreen = (uint32_t(r.send(x.cpu, coder, "decodeBoolForKey:", {makeString(x, "UIWantsFullScreenLayout")})) & 0xFF) != 0;
    const id view = id(r.send(x.cpu, coder, "decodeObjectForKey:", {makeString(x, "UIView")}));
    if (view) r.send(x.cpu, self, "setView:", {view});
    // Storyboard scenes archive their outgoing segues here; performSegueWithIdentifier: uses them.
    const id templates = id(r.send(x.cpu, coder, "decodeObjectForKey:", {makeString(x, "UIStoryboardSegueTemplates")}));
    if (templates) d.segueTemplates = r.retain(x.cpu, templates);
    // Objects of the scene that the controller's separate view nib references (UpstreamPlaceholder-N).
    const id externals = id(r.send(x.cpu, coder, "decodeObjectForKey:", {makeString(x, "UIExternalObjectsTableForViewLoading")}));
    if (externals) d.externalObjects = r.retain(x.cpu, externals);
    return self;
}
void detachSegueTemplates(Ctx& x, id self, id templates);
void vc_dealloc(Ctx& x, id self, SEL) {
    if (VCData* d = rt(x).hostIf<VCData>(self)) {
        detachSegueTemplates(x, self, d->segueTemplates);
        if (d->view && rt(x).hostIf<ViewData>(d->view)) V(x, d->view).viewController = 0;
        auto children = std::move(d->children);
        d->children.clear();
        for (id c : children) rt(x).release(x.cpu, c);
        for (id o : {d->view, d->nibName, d->nibBundle, d->title, d->presented, d->editItem, d->navigationItem, d->tabBarItem, d->storyboard, d->segueTemplates, d->externalObjects}) if (o) rt(x).release(x.cpu, o);
        d->view = d->nibName = d->nibBundle = d->title = d->presented = d->navigationItem = d->tabBarItem = d->storyboard = d->segueTemplates = 0;
        d->externalObjects = 0;
    }
    rt(x).disposeInstance(x.cpu, self);
}
std::string nibForClass(Ctx& x, id self) {
    std::string cls = rt(x).objectClassName(self);
    const std::string suffix = "Controller";
    if (cls.size() > suffix.size() && cls.compare(cls.size() - suffix.size(), suffix.size(), suffix) == 0) {
        const std::string trimmed = cls.substr(0, cls.size() - suffix.size());
        if (nibExists(x, trimmed)) return trimmed;
    }
    return nibExists(x, cls) ? cls : std::string();
}
void vc_loadView(Ctx& x, id self, SEL) {
    VCData& d = VC(x, self);
    std::string nib = d.nibName ? utf8(x, d.nibName) : nibForClass(x, self);
    // A storyboard controller's view is its own nib inside the .storyboardc (ROBLOX's login).
    if (!nib.empty() && d.storyboard) {
        const std::string dir = storyboardNibDir(x, d.storyboard);
        if (!dir.empty() && nibExists(x, dir + nib)) nib = dir + nib;
    }
    if (!nib.empty()) {
        // The table can hold the controller itself; it is only needed for this load, so
        // drop it now rather than keep a retain cycle.
        const id externals = d.externalObjects;
        d.externalObjects = 0;
        loadNib(x, nib, d.nibBundle, self, externals);
        if (externals) rt(x).release(x.cpu, externals);
        if (VC(x, self).view) return;
        x.proc.logf(LogLevel::Warning, "-[%s loadView] loaded the \"%s\" nib but the view outlet was not set", rt(x).objectClassName(self).c_str(), nib.c_str());
    }
    const G::Rect af = applicationFrame(x);
    const id view = id(sendRect(x, id(rt(x).send(x.cpu, ui(x).view, rt(x).selAlloc)), rt(x).sel("initWithFrame:"), af));
    rt(x).send(x.cpu, view, "setAutoresizingMask:", {2 | 16});
    rt(x).send(x.cpu, self, "setView:", {view});
    rt(x).release(x.cpu, view);
}
// Segues marked "perform on view load" (embed segues for container views) run once the
// view exists, before viewDidLoad, as UIKit does.
void performViewLoadSegues(Ctx& x, id self) {
    const id templates = VC(x, self).segueTemplates;
    if (!templates) return;
    for (id t : Foundation::arrayItems(x, templates))
        if (rt(x).respondsTo(t, rt(x).sel("performOnViewLoad")) && (rt(x).send(x.cpu, t, "performOnViewLoad") & 0xff))
            rt(x).send(x.cpu, t, "_performWithSender:", {self});
}
id vc_view(Ctx& x, id self, SEL) {
    if (!VC(x, self).view) {
        rt(x).send(x.cpu, self, "loadView");
        if (VC(x, self).view) {
            performViewLoadSegues(x, self);
            rt(x).send(x.cpu, self, "viewDidLoad");
        }
    }
    return VC(x, self).view;
}
id vc_segueTemplates(Ctx& x, id self, SEL) { return VC(x, self).segueTemplates; }
// Templates point back at their controller without retaining it; clear that pointer when
// the controller lets go of them, so a template that outlives it never sends to a freed object.
void detachSegueTemplates(Ctx& x, id self, id templates) {
    if (!templates) return;
    for (id t : Foundation::arrayItems(x, templates))
        if (rt(x).respondsTo(t, rt(x).sel("viewController")) && id(rt(x).send(x.cpu, t, "viewController")) == self)
            rt(x).send(x.cpu, t, "setViewController:", {0});
}
void vc_setSegueTemplates(Ctx& x, id self, SEL, id templates) {
    VCData& d = VC(x, self);
    if (templates) rt(x).retain(x.cpu, templates);
    const id old = d.segueTemplates;
    d.segueTemplates = templates;
    if (old && old != templates) detachSegueTemplates(x, self, old);
    if (old) rt(x).release(x.cpu, old);
}
void vc_performSegue(Ctx& x, id self, SEL, id ident, id sender) {
    const id templates = VC(x, self).segueTemplates;
    for (id t : templates ? Foundation::arrayItems(x, templates) : std::vector<id>{}) {
        const id tid = id(rt(x).send(x.cpu, t, "identifier"));
        if (!tid || !ident || !(rt(x).send(x.cpu, tid, "isEqualToString:", {ident}) & 0xff)) continue;
        rt(x).send(x.cpu, t, "_performWithSender:", {sender});
        return;
    }
    // As UIKit: an NSInvalidArgumentException the guest can catch.
    const std::string reason = "Receiver (<" + rt(x).objectClassName(self) + ">) has no segue with identifier '" +
                               (ident ? utf8(x, ident) : std::string("(null)")) + "'";
    const Class excCls = rt(x).getClass("NSException");
    const id exc = excCls ? id(rt(x).send(x.cpu, excCls, "exceptionWithName:reason:userInfo:",
                                          {Foundation::constString(x.proc, "NSInvalidArgumentException"), makeString(x, reason), 0})) : 0;
    if (!exc) throw ObjC::ObjCError("Terminating app due to uncaught exception 'NSInvalidArgumentException', reason: '" + reason + "'");
    Foundation::raiseObjCException(x, exc);
}
bool vc_shouldPerformSegue(Ctx&, id, SEL, id, id) { return true; }
void vc_prepareForSegue(Ctx&, id, SEL, id, id) {}
void vc_setView(Ctx& x, id self, SEL, id view) {
    VCData& d = VC(x, self);
    if (d.view == view) return;
    const id old = d.view;
    const id parent = old ? V(x, old).superview : 0;
    const id rootWindow = parent && V(x, parent).rootViewController == self ? parent : 0;
    if (rootWindow) rt(x).send(x.cpu, old, "removeFromSuperview");
    if (view) rt(x).retain(x.cpu, view);
    d.view = view;
    if (old) { V(x, old).viewController = 0; rt(x).release(x.cpu, old); }
    if (view) V(x, view).viewController = self;
    if (rootWindow && view) {
        insertSubview(x, rootWindow, view, -1);
        layoutRootView(x, rootWindow, self);
    }
}
bool vc_isViewLoaded(Ctx& x, id self, SEL) { return VC(x, self).view != 0; }
void vc_hook(Ctx&, id, SEL) {}
void vc_hookBool(Ctx&, id, SEL, bool) {}
// Before iOS 5's containment API, UIKit sent no appearance callbacks to a controller whose view an
// app added with addSubview: (only the window's root got them), so such apps call viewWillAppear: /
// viewDidAppear: themselves. Sending them as well ran each one twice: Trucks & Skulls' loading screen
// scheduled the level load twice and the second load freed the level the first had handed out.
void vc_viewWillAppear(Ctx& x, id self, SEL, bool) {
    VCData& d = VC(x, self);
    // Only a loaded view that is off screen: a controller told before its view exists (Jetpack
    // Joyride's) still expects UIKit's own callbacks when the view is shown.
    if (d.parent || !d.view) return;
    const id w = viewWindow(x, d.view);
    if (!w || !V(x, w).visible) d.appearanceByApp = true;
}
id vc_title(Ctx& x, id self, SEL) { return VC(x, self).title; }
void vc_setTitle(Ctx& x, id self, SEL, id t) { VCData& d = VC(x, self); const id o = d.title; d.title = t ? id(rt(x).send(x.cpu, t, "copy")) : 0; if (o) rt(x).release(x.cpu, o); }
id vc_nibName(Ctx& x, id self, SEL) { return VC(x, self).nibName; }
id vc_nibBundle(Ctx& x, id self, SEL) { return VC(x, self).nibBundle; }
id vc_parent(Ctx& x, id self, SEL) { return VC(x, self).parent; }
// Private UIKit setters that key-value coding finds (it tries _set<Key>: after set<Key>:).
// Compiled storyboards connect each controller's "storyboard" outlet to the
// UIStoryboardPlaceholder proxy, and older apps set "parentViewController" with
// -setValue:forKey:. parentViewController is not retained, as on iOS.
id vc_storyboard(Ctx& x, id self, SEL) { return VC(x, self).storyboard; }
void vc_setStoryboard(Ctx& x, id self, SEL, id sb) {
    VCData& d = VC(x, self);
    if (d.storyboard == sb) return;
    const id old = d.storyboard;
    d.storyboard = sb ? rt(x).retain(x.cpu, sb) : 0;
    if (old) rt(x).release(x.cpu, old);
}
void vc_setParentPrivate(Ctx& x, id self, SEL, id parent) { VC(x, self).parent = parent; }
id vc_presented(Ctx& x, id self, SEL) { return VC(x, self).presented; }
id vc_presenting(Ctx& x, id self, SEL) { return VC(x, self).presenting; }
bool vc_shouldAutorotate(Ctx&, id, SEL, int32_t o) { return o == 1; }
bool vc_yes(Ctx&, id, SEL) { return true; }
uint32_t vc_supported(Ctx&, id, SEL) { return (1u << 1) | (1u << 3) | (1u << 4); }   // all but upside down
int32_t vc_preferredOrientation(Ctx& x, id, SEL) { return ui(x).statusBarOrientation; }
int32_t vc_interfaceOrientation(Ctx& x, id, SEL) { return ui(x).statusBarOrientation; }
bool vc_wantsFull(Ctx& x, id self, SEL) { return VC(x, self).wantsFullScreen; }
void vc_setWantsFull(Ctx& x, id self, SEL, bool b) { VC(x, self).wantsFullScreen = b; }
id vc_childVCs(Ctx& x, id self, SEL) { return Foundation::makeArray(x, VC(x, self).children); }
void vc_addChild(Ctx& x, id self, SEL, id child) {
    if (!child) return;
    rt(x).send(x.cpu, child, "willMoveToParentViewController:", {self});
    VC(x, self).children.push_back(rt(x).retain(x.cpu, child));
    VC(x, child).parent = self;
}
void vc_removeFromParent(Ctx& x, id self, SEL) {
    const id p = VC(x, self).parent;
    if (!p) return;
    auto& v = VC(x, p).children;
    auto it = std::find(v.begin(), v.end(), self);
    VC(x, self).parent = 0;
    rt(x).send(x.cpu, self, "didMoveToParentViewController:", {0});
    if (it != v.end()) { v.erase(it); rt(x).release(x.cpu, self); }
}
void vc_hookObj(Ctx&, id, SEL, id) {}
void vc_present(Ctx& x, id self, SEL, id vc, bool, uint32_t completion) {
    if (!vc) return;
    VCData& d = VC(x, self);
    if (d.presented) { x.proc.log(LogLevel::Warning, "presentViewController: already presenting"); return; }
    d.presented = rt(x).retain(x.cpu, vc);
    VC(x, vc).presenting = self;
    if (!presentPhotoPicker(x, vc) && !presentDocumentPicker(x, vc)) {
    // Show it full screen in the presenter's window.
    id window = 0;
    if (d.view) window = viewWindow(x, d.view);
    if (!window) window = ui(x).keyWindow;
    const id view = id(rt(x).send(x.cpu, vc, "view"));
    if (window && view) {
        layoutRootView(x, window, vc);
        insertSubview(x, window, view, -1);
    }
    }
    if (completion) {
        const uint32_t b = ObjC::blockCopy(x, completion);
        Process* p = &x.proc;
        Foundation::mainRunLoop(x.proc).post([p, b](CPU::Cpu& c) { Ctx cx{*p, c, p->mem()}; ObjC::callBlock(cx, b); ObjC::blockRelease(cx, b); });
    }
}
void vc_presentModal(Ctx& x, id self, SEL s, id vc, bool animated) { vc_present(x, self, s, vc, animated, 0); }
void vc_dismiss(Ctx& x, id self, SEL, bool, uint32_t completion) {
    // Dismissing on the presented controller dismisses itself (forwarded to its presenter).
    id presenter = self;
    if (!VC(x, self).presented && VC(x, self).presenting) presenter = VC(x, self).presenting;
    VCData& d = VC(x, presenter);
    const id vc = d.presented;
    if (vc) {
        dismissPhotoPicker(x, vc);
        dismissDocumentPicker(x, vc);
        d.presented = 0;
        VC(x, vc).presenting = 0;
        if (const id view = VC(x, vc).view) rt(x).send(x.cpu, view, "removeFromSuperview");
        autoreleased(x, vc);
    }
    if (completion) {
        const uint32_t b = ObjC::blockCopy(x, completion);
        Process* p = &x.proc;
        Foundation::mainRunLoop(x.proc).post([p, b](CPU::Cpu& c) { Ctx cx{*p, c, p->mem()}; ObjC::callBlock(cx, b); ObjC::blockRelease(cx, b); });
    }
}
void vc_dismissModal(Ctx& x, id self, SEL s, bool animated) { vc_dismiss(x, self, s, animated, 0); }
id vc_nextResponder(Ctx& x, id self, SEL) {
    const id view = VC(x, self).view;
    if (view && V(x, view).superview) return V(x, view).superview;
    if (VC(x, self).parent) return VC(x, self).parent;
    return 0;
}
id vc_ancestor(Ctx& x, id self, const char* clsName) {
    const Class cls = rt(x).getClass(clsName);
    if (!cls) return 0;
    for (id p = VC(x, self).parent; p; p = VC(x, p).parent) if (rt(x).isKindOf(p, cls)) return p;
    return 0;
}
id vc_navigationController(Ctx& x, id self, SEL) { return vc_ancestor(x, self, "UINavigationController"); }
id vc_tabBarController(Ctx& x, id self, SEL) { return vc_ancestor(x, self, "UITabBarController"); }
id vc_navigationItem(Ctx& x, id self, SEL) {
    VCData& d = VC(x, self);
    if (!d.navigationItem) {
        const Class cls = rt(x).getClass("UINavigationItem");
        if (cls) d.navigationItem = id(rt(x).send(x.cpu, id(rt(x).send(x.cpu, cls, rt(x).selAlloc)), "initWithTitle:", {d.title}));
    }
    return d.navigationItem;
}
bool vc_editing(Ctx&, id, SEL) { return false; }
bool vc_isEditing(Ctx& x, id self, SEL) { return VC(x, self).editing; }
void vc_setEditing(Ctx& x, id self, SEL, bool on, bool) {
    auto& d = VC(x, self);
    d.editing = on;
    if (d.editItem) rt(x).send(x.cpu, d.editItem, "setTitle:", {makeString(x, on ? "Done" : "Edit")});
}
void vc_edit(Ctx& x, id self, SEL, bool on) { rt(x).send(x.cpu, self, "setEditing:animated:", {uint32_t(on), 0}); }
void vc_toggle(Ctx& x, id self, SEL, id) {
    auto& r = rt(x);
    r.send(x.cpu, self, "setEditing:animated:", {uint32_t(!r.send(x.cpu, self, "isEditing")), 1});
}
id vc_editButton(Ctx& x, id self, SEL) {
    auto& d = VC(x, self);
    auto& r = rt(x);
    if (!d.editItem) {
        const id item = id(r.send(x.cpu, r.getClass("UIBarButtonItem"), r.selAlloc));
        d.editItem = id(r.send(x.cpu, item, "initWithBarButtonSystemItem:target:action:",
                               {d.editing ? 0u : 2u, self, r.sel("_hvmToggleEditing:")}));
    }
    return d.editItem;
}
int32_t vc_zero(Ctx&, id, SEL) { return 0; }
int32_t vc_fade(Ctx&, id, SEL) { return 1; }   // UIStatusBarAnimationFade
id vc_nil(Ctx&, id, SEL) { return 0; }
void vc_setInt(Ctx& x, id self, SEL, int32_t v) { VC(x, self).modalStyle = v; }
void vc_popoverSize(Ctx& x, GuestPtr ret, id self, SEL) { CG::writeStruct(x, ret, VC(x, self).popoverSize); }
void vc_setPopoverSize(Ctx& x, id self, SEL, CGSize s) { VC(x, self).popoverSize = s; popoverSizeChanged(x, self); }
bool vc_modalInPopover(Ctx& x, id self, SEL) { return VC(x, self).modalInPopover; }
void vc_setModalInPopover(Ctx& x, id self, SEL, bool b) { VC(x, self).modalInPopover = b; }

} // namespace

void reevaluateRootOrientation(Ctx& x, const char* cause, bool rotation) {
    auto& u = ui(x);
    if (u.orientationSetByApp || u.statusBarOrientation == u.initialOrientation) return;
    id win = u.keyWindow;
    if (!win || !V(x, win).rootViewController)
        for (id w : u.windows) if (V(x, w).rootViewController) { win = w; break; }
    if (!win) return;
    const id vc = V(x, win).rootViewController;
    if (!vc || !controllerSupports(x, vc, u.initialOrientation)) return;
    // A controller presented over the root must accept the orientation too, and iOS asks
    // the top of the presentation chain whether it may rotate.
    id top = vc;
    for (int guard = 0; guard < 64 && VC(x, top).presented; ++guard) top = VC(x, top).presented;
    if (top != vc && !controllerSupports(x, top, u.initialOrientation)) return;
    if (rotation) {
        auto& r = rt(x);
        const SEL sa = r.sel("shouldAutorotate");
        if (r.lookup(r.classOf(top), sa) != r.lookup(u.viewController, sa) && !sendBool(x, top, "shouldAutorotate", {})) return;
    }
    changeOrientation(x, u.initialOrientation, vc, cause);
    // Every visible root view, and every controller presented over one, follows the
    // one interface orientation (presented views are laid out like a root view).
    auto relayout = [&](id w, id root) {
        id c = root;
        for (int guard = 0; c && guard < 64; ++guard, c = VC(x, c).presented) layoutRootView(x, w, c);
    };
    relayout(win, vc);
    for (id w : std::vector<id>(u.windows))
        if (w != win) if (const id other = V(x, w).rootViewController) relayout(w, other);
}

// A window-subview controller that refuses the current orientation: iOS turns the interface to
// one it accepts, as setRootViewController: does here. cocos2d's template keeps its director in
// portrait and accepts landscape only from shouldAutorotateToInterfaceOrientation:, leaving
// UIKit to turn the view; staying portrait drew Forlorn's landscape scenes half off the screen.
// An app that set the status bar orientation itself keeps it.
static bool turnToSupported(Ctx& x, id vc, const char* cause) {
    auto& u = ui(x);
    if (u.orientationSetByApp) return false;
    for (int o : {3, 4, 1, 2}) {
        if (o == u.statusBarOrientation || (u.plistLandscapeOnly && o <= 2)) continue;
        if (!controllerSupports(x, vc, o)) continue;
        changeOrientation(x, o, vc, cause);
        return true;
    }
    return false;
}

// Before iOS 6 a window had no rootViewController: UIKit rotated the controller whose view
// was the window's first subview, sending it willRotateToInterfaceOrientation:duration:,
// willAnimateRotationToInterfaceOrientation:duration: and didRotateFromInterfaceOrientation:.
// Unity 3.x (Bad Piggies) adds its controller's view this way and takes its orientation
// from those callbacks; without them it drew landscape scenes unrotated in portrait.
void rotateLegacyControllers(Ctx& x, const char* cause, LegacyTurn which) {
    auto& u = ui(x);
    // An app built for iPhone OS 2 turns its own picture: its view stays portrait and it draws
    // rotated (PvZ reads the status bar orientation and rotates in OpenGL). UIKit only began
    // turning a launch-landscape controller's view for apps built for 3.0 and later; doing it
    // for PvZ turned its title a second time, upside down and half off the screen.
    if (u.builtForIOS2) return;
    for (id win : std::vector<id>(u.windows)) {
        const int o = u.statusBarOrientation;
        ViewData& wd = V(x, win);
        if (wd.rootViewController || wd.subviews.empty()) continue;
        const id view = wd.subviews.front();
        const id vc = viewControllerOfView(x, view);
        if (!vc || VC(x, vc).view != view) continue;
        // A controller already laid out for this orientation is asked once whether it accepts
        // it at all: one that refuses portrait is turned to an orientation it accepts.
        const bool settled = VC(x, vc).legacyOrientation == o;
        if (settled ? VC(x, vc).legacyAsked : which == LegacyTurn::RefusedOnly) continue;
        VC(x, vc).legacyAsked = true;
        // A view the app has already turned itself (a transform, or landscape-shaped bounds for
        // a landscape orientation) is left as it is. Turning it again showed the whole game
        // sideways, and nothing turned it back (a view that became the window's first subview
        // while Minecraft PE's keyboard was up). At launch the shape alone says nothing: a view made
        // 480x320 for a portrait window is still to be turned, or a third of it lies outside the
        // screen (Clash of Clans 1.70).
        {
            const LayerData& l = layerData(x, viewLayer(x, view));
            const LayerData& around = layerData(x, viewLayer(x, win));
            const bool landscape = o == 3 || o == 4;
            const bool toTurn = which == LegacyTurn::Launch && around.bounds.h > around.bounds.w + 0.5f;
            const bool turned = std::fabs(l.transform.m11 - 1.0f) > 1e-4f || std::fabs(l.transform.m12) > 1e-4f ||
                                (landscape && !toTurn && l.bounds.w > l.bounds.h + 0.5f);
            if (turned) {
                x.proc.logf(LogLevel::Info, "Orientation: %s keeps its own layout for %s (%s)", rt(x).objectClassName(vc).c_str(), orientationName(o), cause);
                VC(x, vc).legacyOrientation = o;
                continue;
            }
        }
        // Asked only now, after looking at the view as the app left it: a controller may turn its
        // own view inside shouldAutorotateToInterfaceOrientation: (Trucks & Skulls HD centres it
        // from its frame there), and UIKit's rotation that follows sets transform, bounds and
        // centre over it. Asking first made that half-done turn look like the app's own layout.
        if (controllerSupports(x, vc, o)) {
            if (settled) continue;
        } else if (!turnToSupported(x, vc, cause)) {
            continue;
        }
        const int from = VC(x, vc).legacyOrientation;
        const int to = u.statusBarOrientation;
        x.proc.logf(LogLevel::Info, "Orientation: %s -> %s (%s, window-subview controller %s)", orientationName(from),
                    orientationName(to), cause, rt(x).objectClassName(vc).c_str());
        auto& r = rt(x);
        const uint32_t noTime[2] = {0, 0};   // duration 0.0 (a double, after the int in r2: r3 and the stack)
        r.send(x.cpu, vc, "willRotateToInterfaceOrientation:duration:", {uint32_t(to), noTime[0], noTime[1]});
        layoutRootView(x, win, vc);
        // iOS 2 had a two-step rotation, and a controller that implements it and not the
        // one-step method gets those callbacks instead. PvZ runs its own turn between the two
        // halves; without them it stayed half-turned and drew its title upside down.
        const SEL oneStep = r.sel("willAnimateRotationToInterfaceOrientation:duration:");
        const SEL firstHalf = r.sel("willAnimateFirstHalfOfRotationToInterfaceOrientation:duration:");
        const bool ownOneStep = r.lookup(r.classOf(vc), oneStep) != r.lookup(u.viewController, oneStep);
        if (!ownOneStep && r.respondsTo(vc, firstHalf)) {
            r.send(x.cpu, vc, "willAnimateFirstHalfOfRotationToInterfaceOrientation:duration:", {uint32_t(to), noTime[0], noTime[1]});
            if (r.respondsTo(vc, r.sel("didAnimateFirstHalfOfRotationToInterfaceOrientation:")))
                r.send(x.cpu, vc, "didAnimateFirstHalfOfRotationToInterfaceOrientation:", {uint32_t(to)});
            if (r.respondsTo(vc, r.sel("willAnimateSecondHalfOfRotationFromInterfaceOrientation:duration:")))
                r.send(x.cpu, vc, "willAnimateSecondHalfOfRotationFromInterfaceOrientation:duration:", {uint32_t(from), noTime[0], noTime[1]});
        } else {
            r.send(x.cpu, vc, "willAnimateRotationToInterfaceOrientation:duration:", {uint32_t(to), noTime[0], noTime[1]});
        }
        VC(x, vc).legacyOrientation = to;
        r.send(x.cpu, vc, "didRotateFromInterfaceOrientation:", {uint32_t(from)});
    }
}

// ================================================================ exports ===

ViewData& viewData(Ctx& x, id view) { return rt(x).host<ViewData>(view); }
id viewLayer(Ctx& x, id view) {
    ViewData& d = viewData(x, view);
    if (!d.layer) ensureLayer(x, view);
    return viewData(x, view).layer;
}
// Whether a layer is part of what the screen shows: its chain of superlayers ends
// at a visible window's layer, and nothing on the way is hidden or transparent.
bool layerOnScreen(Ctx& x, id layer) {
    id root = 0;
    for (id l = layer; l; l = layerData(x, l).superlayer) {
        const LayerData& d = layerData(x, l);
        if (d.hidden || d.opacity <= 0.001f) return false;
        root = l;
    }
    for (id w : ui(x).windows) {
        const ViewData& wd = viewData(x, w);
        if (wd.visible && wd.layer == root) return true;
    }
    return false;
}
id viewWindow(Ctx& x, id view) {
    for (id v = view; v; v = viewData(x, v).superview) if (viewData(x, v).isWindow) return v;
    return 0;
}
G::Affine viewToWindow(Ctx& x, id view) {
    G::Affine t;
    for (id v = view; v; v = viewData(x, v).superview) {
        if (viewData(x, v).isWindow) break;
        t = t.then(layerToSuper(layerData(x, viewLayer(x, v))));
    }
    return t;
}
G::Point convertPoint(Ctx& x, G::Point p, id from, id to) {
    auto toScreen = [&](id v) -> G::Affine {
        if (!v) return {};
        const id w = viewData(x, v).isWindow ? v : viewWindow(x, v);
        G::Affine t = viewData(x, v).isWindow ? G::Affine{} : viewToWindow(x, v);
        if (w) t = t.then(layerToSuper(layerData(x, viewLayer(x, w))));
        return t;
    };
    // nil means "the window" of the other view
    const id fromW = from ? from : (to ? viewWindow(x, to) : 0);
    const id toW = to ? to : (from ? viewWindow(x, from) : 0);
    const G::Point s = toScreen(fromW).apply(p);
    return toScreen(toW).inverted().apply(s);
}
id hitTest(Ctx& x, id view, G::Point p, id event) { return id(rt(x).send(x.cpu, view, "hitTest:withEvent:", {fbits(p.x), fbits(p.y), event})); }
void layoutIfNeeded(Ctx& x, id view) {
    ViewData& d = viewData(x, view);
    if (d.needsLayout) {
        d.needsLayout = false;
        rt(x).send(x.cpu, view, "layoutSubviews");
    }
    for (id s : std::vector<id>(viewData(x, view).subviews)) layoutIfNeeded(x, s);
}
void layoutPass(Ctx& x) { for (id w : std::vector<id>(ui(x).windows)) if (viewData(x, w).visible) layoutIfNeeded(x, w); }
id viewControllerOfView(Ctx& x, id view) { return viewData(x, view).viewController; }

uint64_t sendRect(Ctx& x, id self, SEL s, const G::Rect& r) { return rt(x).send(x.cpu, self, s, {fbits(r.x), fbits(r.y), fbits(r.w), fbits(r.h)}); }
uint64_t sendPoint(Ctx& x, id self, SEL s, const G::Point& p) { return rt(x).send(x.cpu, self, s, {fbits(p.x), fbits(p.y)}); }
G::Rect getRect(Ctx& x, id self, const char* sel) {
    if (!self) return {};
    auto& r = rt(x);
    const SEL s = r.sel(sel);
    IMP imp = r.lookupForSend(r.classOf(self), s);
    if (!imp) imp = r.unrecognized(self, s);
    const uint32_t tmp = x.proc.heap().allocZeroed(16);
    x.proc.callGuest(x.cpu, imp, {tmp, self, s});
    const CGRect out = CG::readStruct<CGRect>(x, tmp);
    x.proc.heap().free(tmp);
    return CG::toG(out);
}
G::Size getSize(Ctx& x, id self, SEL s, std::initializer_list<uint32_t> args) {
    if (!self) return {};
    auto& r = rt(x);
    IMP imp = r.lookupForSend(r.classOf(self), s);
    if (!imp) imp = r.unrecognized(self, s);
    const uint32_t tmp = x.proc.heap().allocZeroed(16);
    std::vector<uint32_t> a{tmp, self, s};
    a.insert(a.end(), args.begin(), args.end());
    x.proc.callGuest(x.cpu, imp, a);
    const CGSize out = CG::readStruct<CGSize>(x, tmp);
    x.proc.heap().free(tmp);
    return {out.width, out.height};
}
bool sendBool(Ctx& x, id self, const char* sel, std::initializer_list<uint32_t> args) {
    return (uint32_t(rt(x).send(x.cpu, self, sel, args)) & 0xFF) != 0;
}

void registerUIView(Process& p, ObjC::Runtime& r) {
    // HVM_DUMP_VIEWS=1: print every window's view tree (key window first) when the app stops.
    if (const char* e = std::getenv("HVM_DUMP_VIEWS"); e && *e == '1') {
        Process* pp = &p;
        p.onExit([pp] {
            CPU::Cpu cpu{};
            Ctx x{*pp, cpu, pp->mem()};
            std::string out;
            // Every window, key first: a game whose view sits in a second window shows up too.
            std::vector<id> all{ui(x).keyWindow};
            for (id w : ui(x).windows) if (w != ui(x).keyWindow) all.push_back(w);
            for (id w : all) if (w) describeTree(x, w, 0, out);
            std::fprintf(stderr, "[hvm] view tree:\n%s", out.c_str());
        });
    }
    auto& u = ui(p);
    const std::string R = kR, P = kP, S = kS, T = kT;
    ObjC::ClassBuilder resp = r.defineClass("UIResponder", "NSObject");
    u.responder = resp.cls();
    resp.m<&r_nextResponder>("nextResponder").m<&r_isFirst>("isFirstResponder", "c@:").m<&r_false>("canBecomeFirstResponder", "c@:")
        .m<&r_become>("becomeFirstResponder", "c@:").m<&r_true>("canResignFirstResponder", "c@:")
        .method("touchesBegan:withEvent:", [](Ctx& x) { forwardTouches(x, x.cpu.r[0], x.cpu.r[1], x.cpu.r[2], x.cpu.r[3]); }, "v@:@@")
        .method("touchesMoved:withEvent:", [](Ctx& x) { forwardTouches(x, x.cpu.r[0], x.cpu.r[1], x.cpu.r[2], x.cpu.r[3]); }, "v@:@@")
        .method("touchesEnded:withEvent:", [](Ctx& x) { forwardTouches(x, x.cpu.r[0], x.cpu.r[1], x.cpu.r[2], x.cpu.r[3]); }, "v@:@@")
        .method("touchesCancelled:withEvent:", [](Ctx& x) { forwardTouches(x, x.cpu.r[0], x.cpu.r[1], x.cpu.r[2], x.cpu.r[3]); }, "v@:@@")
        .method("motionBegan:withEvent:", [](Ctx& x) { forwardMotion(x, x.cpu.r[0], x.cpu.r[1], int32_t(x.cpu.r[2]), x.cpu.r[3]); }, "v@:i@")
        .method("motionEnded:withEvent:", [](Ctx& x) { forwardMotion(x, x.cpu.r[0], x.cpu.r[1], int32_t(x.cpu.r[2]), x.cpu.r[3]); }, "v@:i@")
        .method("motionCancelled:withEvent:", [](Ctx& x) { forwardMotion(x, x.cpu.r[0], x.cpu.r[1], int32_t(x.cpu.r[2]), x.cpu.r[3]); }, "v@:i@")
        .m<&r_remoteControl>("remoteControlReceivedWithEvent:", "v@:@").m<&r_nil>("inputView").m<&r_nil>("inputAccessoryView")
        .m<&r_nil>("undoManager");
    supportMethod(p, resp, "UIResponder", "resignFirstResponder", [](Ctx& x) { callWrapped<&r_resign>(x); },
                  SupportStatus::Real, "Clears first-responder ownership and publishes custom keyboard hide events; subclasses can refuse", "c@:");

    {
        ObjC::ClassBuilder ax = r.builder(r.getClass("NSObject"));
        for (const char* k : {"IsAccessibilityElement", "AccessibilityLabel", "AccessibilityHint", "AccessibilityValue",
                              "AccessibilityTraits", "AccessibilityIdentifier", "AccessibilityElementsHidden",
                              "AccessibilityViewIsModal", "AccessibilityLanguage", "ShouldGroupAccessibilityChildren",
                              "AccessibilityElements", "AccessibilityCustomActions"}) {
            std::string g = k;
            g[0] = char(std::tolower(g[0]));
            if (g.rfind("is", 0) == 0) g = "isAccessibilityElement";
            ax.m<&ax_set>("set" + std::string(k) + ":", "v@:@").m<&ax_nil>(g);
        }
        // UINibLoadingAdditions (NSObject category): -awakeFromNib does nothing by default.
        ax.m<&ax_noop>("awakeFromNib", "v@:").m<&ax_noop>("prepareForInterfaceBuilder", "v@:");
    }
    ObjC::ClassBuilder view = r.defineClass("UIView", "UIResponder");
    u.view = view.cls();
    view.cm<&vc_layerClass>("layerClass", "#@:")
        .cm<&vc_animate>("animateWithDuration:animations:", "v@:d@?").cm<&vc_animateCompletion>("animateWithDuration:animations:completion:", "v@:d@?@?")
        .cm<&vc_animateFull>("animateWithDuration:delay:options:animations:completion:", "v@:ddI@?@?")
        .cm<&vc_animateSpring>("animateWithDuration:delay:usingSpringWithDamping:initialSpringVelocity:options:animations:completion:", "v@:ddffI@?@?")
        .cm<&vc_transition>("transitionWithView:duration:options:animations:completion:", "v@:@dI@?@?")
        .cm<&vc_transitionFromTo>("transitionFromView:toView:duration:options:completion:", "v@:@@dI@?")
        .cm<&vc_begin>("beginAnimations:context:", "v@:@^v").cm<&vc_commit>("commitAnimations", "v@:")
        .cm<&vc_setDuration>("setAnimationDuration:", "v@:d").cm<&vc_setDelay>("setAnimationDelay:", "v@:d")
        .cm<&vc_setDelegate>("setAnimationDelegate:", "v@:@").cm<&vc_setDidStop>("setAnimationDidStopSelector:", "v@::")
        .cm<&vc_setWillStart>("setAnimationWillStartSelector:", "v@::").cm<&vc_ignoreInt>("setAnimationCurve:", "v@:i")
        .cm<&vc_ignoreFloat>("setAnimationRepeatCount:", "v@:f").cm<&vc_ignoreBool>("setAnimationRepeatAutoreverses:", "v@:c")
        .cm<&vc_ignoreBool>("setAnimationBeginsFromCurrentState:", "v@:c").cm<&vc_setTransition>("setAnimationTransition:forView:cache:", "v@:i@c")
        .cm<&vc_setEnabled>("setAnimationsEnabled:", "v@:c").cm<&vc_enabled>("areAnimationsEnabled", "c@:")
        .cm<&vc_withoutAnimation>("performWithoutAnimation:", "v@:@?");
    view.m<&v_init>("init").m<&v_initWithFrame>("initWithFrame:", "@@:" + R).m<&v_dealloc>("dealloc", "v@:").m<&v_layer>("layer").m<&v_recursiveDescription>("recursiveDescription")
        .m<&v_frame>("frame", R + "@:").m<&v_setFrame>("setFrame:", "v@:" + R).m<&v_bounds>("bounds", R + "@:")
        .m<&v_setBounds>("setBounds:", "v@:" + R).m<&v_center>("center", P + "@:").m<&v_setCenter>("setCenter:", "v@:" + P)
        .m<&v_transform>("transform", T + "@:").m<&v_setTransform>("setTransform:", "v@:" + T)
        .m<&v_backgroundColor>("backgroundColor").m<&v_setBackgroundColor>("setBackgroundColor:", "v@:@")
        .m<&v_alpha>("alpha", "f@:").m<&v_setAlpha>("setAlpha:", "v@:f").m<&v_hidden>("isHidden", "c@:").m<&v_setHidden>("setHidden:", "v@:c")
        .m<&v_opaque>("isOpaque", "c@:").m<&v_setOpaque>("setOpaque:", "v@:c").m<&v_clips>("clipsToBounds", "c@:")
        .m<&v_setClips>("setClipsToBounds:", "v@:c").m<&v_contentMode>("contentMode", "i@:").m<&v_setContentMode>("setContentMode:", "v@:i")
        .m<&v_contentScale>("contentScaleFactor", "f@:").m<&v_setContentScale>("setContentScaleFactor:", "v@:f")
        .m<&v_tag>("tag", "i@:").m<&v_setTag>("setTag:", "v@:i").m<&v_userInteraction>("isUserInteractionEnabled", "c@:")
        .m<&v_setUserInteraction>("setUserInteractionEnabled:", "v@:c").m<&v_multiTouch>("isMultipleTouchEnabled", "c@:")
        .m<&v_setMultiTouch>("setMultipleTouchEnabled:", "v@:c").m<&v_exclusiveTouch>("isExclusiveTouch", "c@:")
        .m<&v_setExclusiveTouch>("setExclusiveTouch:", "v@:c").m<&v_autoresizingMask>("autoresizingMask", "I@:")
        .m<&v_setAutoresizingMask>("setAutoresizingMask:", "v@:I").m<&v_autoresizesSubviews>("autoresizesSubviews", "c@:")
        .m<&v_setAutoresizesSubviews>("setAutoresizesSubviews:", "v@:c").m<&v_clearsContext>("clearsContextBeforeDrawing", "c@:")
        .m<&v_setClearsContext>("setClearsContextBeforeDrawing:", "v@:c").m<&v_tintColor>("tintColor").m<&v_ignoreObj>("setTintColor:", "v@:@")
        .m<&v_ignoreBool>("setTranslatesAutoresizingMaskIntoConstraints:", "v@:c")
        .m<&v_superview>("superview").m<&v_subviews>("subviews").m<&v_window>("window")
        .m<&v_addSubview>("addSubview:", "v@:@").m<&v_insertAt>("insertSubview:atIndex:", "v@:@i")
        .m<&v_insertAbove>("insertSubview:aboveSubview:", "v@:@@").m<&v_insertBelow>("insertSubview:belowSubview:", "v@:@@")
        .m<&v_bringToFront>("bringSubviewToFront:", "v@:@").m<&v_sendToBack>("sendSubviewToBack:", "v@:@")
        .m<&v_exchange>("exchangeSubviewAtIndex:withSubviewAtIndex:", "v@:ii").m<&v_removeFromSuperview>("removeFromSuperview", "v@:")
        .m<&v_hookObj>("willMoveToSuperview:", "v@:@").m<&v_hook>("didMoveToSuperview", "v@:").m<&v_hookObj>("willMoveToWindow:", "v@:@")
        .m<&v_hook>("didMoveToWindow", "v@:").m<&v_hookObj>("didAddSubview:", "v@:@").m<&v_hookObj>("willRemoveSubview:", "v@:@")
        .m<&v_isDescendant>("isDescendantOfView:", "c@:@").m<&v_viewWithTag>("viewWithTag:").m<&v_nextResponder>("nextResponder")
        .m<&v_setNeedsLayout>("setNeedsLayout", "v@:").m<&v_layoutIfNeeded>("layoutIfNeeded", "v@:").m<&v_layoutSubviews>("layoutSubviews", "v@:")
        .m<&v_setNeedsDisplay>("setNeedsDisplay", "v@:").m<&v_setNeedsDisplayInRect>("setNeedsDisplayInRect:", "v@:" + R)
        .m<&v_drawRect>("drawRect:", "v@:" + R).m<&v_drawLayerInContext>("drawLayer:inContext:", "v@:@^{CGContext=}")
        .m<&v_sizeThatFits>("sizeThatFits:", S + "@:" + S).m<&v_sizeToFit>("sizeToFit", "v@:")
        .m<&v_pointInside>("pointInside:withEvent:", "c@:" + P + "@").m<&v_hitTest>("hitTest:withEvent:", "@@:" + P + "@")
        .m<&v_convertPointTo>("convertPoint:toView:", P + "@:" + P + "@").m<&v_convertPointFrom>("convertPoint:fromView:", P + "@:" + P + "@")
        .m<&v_convertRectTo>("convertRect:toView:", R + "@:" + R + "@").m<&v_convertRectFrom>("convertRect:fromView:", R + "@:" + R + "@")
        .m<&v_endEditing>("endEditing:", "c@:c").m<&v_gestures>("gestureRecognizers")
        .m<&v_addGesture>("addGestureRecognizer:", "v@:@").m<&v_removeGesture>("removeGestureRecognizer:", "v@:@");

    ObjC::ClassBuilder win = r.defineClass("UIWindow", "UIView");
    u.window = win.cls();
    win.cm<&w_keyWindowClass>("keyWindow");
    win.m<&w_initWithFrame>("initWithFrame:", "@@:" + R).m<&w_makeKeyAndVisible>("makeKeyAndVisible", "v@:")
       .m<&w_makeKey>("makeKeyWindow", "v@:").m<&w_isKey>("isKeyWindow", "c@:").m<&w_becomeKey>("becomeKeyWindow", "v@:")
       .m<&w_becomeKey>("resignKeyWindow", "v@:").m<&w_setHidden>("setHidden:", "v@:c").m<&w_level>("windowLevel", "f@:")
       .m<&w_setLevel>("setWindowLevel:", "v@:f").m<&w_screen>("screen").m<&v_ignoreObj>("setScreen:", "v@:@")
       .m<&w_root>("rootViewController").m<&w_setRoot>("setRootViewController:", "v@:@")
       .m<&w_convertPointToWindow>("convertPoint:toWindow:", P + "@:" + P + "@")
       .m<&w_convertPointFromWindow>("convertPoint:fromWindow:", P + "@:" + P + "@");
    for (const char* n : {"UIWindowDidBecomeKeyNotification", "UIWindowDidResignKeyNotification", "UIWindowDidBecomeVisibleNotification",
                          "UIWindowDidBecomeHiddenNotification", "UIKeyboardWillShowNotification", "UIKeyboardDidShowNotification",
                          "UIKeyboardWillHideNotification", "UIKeyboardDidHideNotification", "UIKeyboardFrameEndUserInfoKey",
                          "UIKeyboardFrameBeginUserInfoKey", "UIKeyboardAnimationDurationUserInfoKey", "UIKeyboardBoundsUserInfoKey"}) {
        const uint32_t cell = p.defineDataBlock(std::string("_") + n, 4);
        p.mem().write<uint32_t>(cell, Foundation::constString(p, n));
    }
    for (auto [n, v] : std::initializer_list<std::pair<const char*, float>>{{"_UIWindowLevelNormal", 0.0f}, {"_UIWindowLevelAlert", 2000.0f}, {"_UIWindowLevelStatusBar", 1000.0f}}) {
        const uint32_t cell = p.defineDataBlock(n, 4);
        p.mem().write<float>(cell, v);
    }

    ObjC::ClassBuilder scr = r.defineClass("UIScreen", "NSObject");
    u.screen = scr.cls();
    scr.cm<&sc_main>("mainScreen").cm<&sc_screens>("screens");
    scr.m<&sc_bounds>("bounds", R + "@:").m<&sc_nativeBounds>("nativeBounds", R + "@:")
       .m<&sc_scale>("scale", "f@:").m<&sc_scale>("nativeScale", "f@:").m<&sc_brightness>("brightness", "f@:")
       .m<&sc_setBrightness>("setBrightness:", "v@:f").m<&sc_currentMode>("currentMode").m<&sc_currentMode>("preferredMode")
       .m<&sc_modes>("availableModes").m<&sc_setMode>("setCurrentMode:").m<&sc_setMode>("setOverscanCompensation:")
       .m<&sc_overscan>("overscanCompensation", "i@:").m<&sc_zeroFloat>("overscanCompensationPixelsPerInch", "f@:")
       .m<&sc_nil>("mirroredScreen")
       .m<&sc_displayLink>("displayLinkWithTarget:selector:", "@@:@:");
    supportMethod(p, scr, "UIScreen", "applicationFrame", [](Ctx& x) { callWrapped<&sc_appFrame>(x); }, SupportStatus::Approx,
        "Fixed 20pt status bar; with HVM_SAFE_AREA the player's safe-area insets also shrink it. Not the real safeAreaInsets API", R + "@:");
    ObjC::ClassBuilder mode = r.defineClass("UIScreenMode", "NSObject");
    mode.m<&sm_size>("size", S + "@:").m<&sm_aspect>("pixelAspectRatio", "f@:");
    u.mainScreen = r.createInstance(u.screen);
    r.makeImmortal(u.mainScreen);
    for (const char* n : {"UIScreenDidConnectNotification", "UIScreenDidDisconnectNotification", "UIScreenModeDidChangeNotification"}) {
        const uint32_t cell = p.defineDataBlock(std::string("_") + n, 4);
        p.mem().write<uint32_t>(cell, Foundation::constString(p, n));
    }

    ObjC::ClassBuilder vc = r.defineClass("UIViewController", "UIResponder");
    u.viewController = vc.cls();
    vc.m<&vc_init>("init").m<&vc_initWithNib>("initWithNibName:bundle:").m<&vc_initWithCoder>("initWithCoder:")
      .m<&vc_dealloc>("dealloc", "v@:").m<&vc_loadView>("loadView", "v@:").m<&vc_view>("view").m<&vc_setView>("setView:", "v@:@")
      .m<&vc_isViewLoaded>("isViewLoaded", "c@:").m<&vc_hook>("viewDidLoad", "v@:").m<&vc_hook>("viewDidUnload", "v@:")
      .m<&vc_viewWillAppear>("viewWillAppear:", "v@:c").m<&vc_hookBool>("viewDidAppear:", "v@:c").m<&vc_hookBool>("viewWillDisappear:", "v@:c")
      .m<&vc_hookBool>("viewDidDisappear:", "v@:c").m<&vc_hook>("viewWillLayoutSubviews", "v@:").m<&vc_hook>("viewDidLayoutSubviews", "v@:")
      .m<&vc_hook>("didReceiveMemoryWarning", "v@:").m<&vc_hook>("awakeFromNib", "v@:").m<&vc_title>("title").m<&vc_setTitle>("setTitle:", "v@:@")
      .m<&vc_nibName>("nibName").m<&vc_nibBundle>("nibBundle").m<&vc_parent>("parentViewController")
      .m<&vc_storyboard>("storyboard").m<&vc_setStoryboard>("_setStoryboard:", "v@:@").m<&vc_setParentPrivate>("_setParentViewController:", "v@:@")
      .m<&vc_presented>("presentedViewController").m<&vc_presented>("modalViewController").m<&vc_presenting>("presentingViewController")
      .m<&vc_shouldAutorotate>("shouldAutorotateToInterfaceOrientation:", "c@:i").m<&vc_yes>("shouldAutorotate", "c@:")
      .m<&vc_supported>("supportedInterfaceOrientations", "I@:").m<&vc_preferredOrientation>("preferredInterfaceOrientationForPresentation", "i@:")
      .m<&vc_interfaceOrientation>("interfaceOrientation", "i@:").m<&vc_wantsFull>("wantsFullScreenLayout", "c@:")
      .m<&vc_setWantsFull>("setWantsFullScreenLayout:", "v@:c").m<&vc_childVCs>("childViewControllers")
      .m<&vc_addChild>("addChildViewController:", "v@:@").m<&vc_removeFromParent>("removeFromParentViewController", "v@:")
      .m<&vc_hookObj>("willMoveToParentViewController:", "v@:@").m<&vc_hookObj>("didMoveToParentViewController:", "v@:@")
      .m<&vc_present>("presentViewController:animated:completion:", "v@:@c@?").m<&vc_presentModal>("presentModalViewController:animated:", "v@:@c")
      .m<&vc_dismiss>("dismissViewControllerAnimated:completion:", "v@:c@?").m<&vc_dismissModal>("dismissModalViewControllerAnimated:", "v@:c")
      .m<&vc_nextResponder>("nextResponder").m<&vc_navigationController>("navigationController")
      .m<&vc_tabBarController>("tabBarController").m<&vc_navigationItem>("navigationItem")
      .m<&vc_editButton>("editButtonItem").m<&vc_toggle>("_hvmToggleEditing:", "v@:@").m<&vc_edit>("setEditing:", "v@:c")
      .m<&vc_isEditing>("isEditing", "c@:").m<&vc_setEditing>("setEditing:animated:", "v@:cc")
      .m<&vc_zero>("modalTransitionStyle", "i@:").m<&vc_setInt>("setModalTransitionStyle:", "v@:i")
      .m<&vc_zero>("modalPresentationStyle", "i@:").m<&vc_setInt>("setModalPresentationStyle:", "v@:i")
      .m<&vc_zero>("preferredStatusBarStyle", "i@:").m<&vc_editing>("prefersStatusBarHidden", "c@:")
      .m<&vc_hook>("setNeedsStatusBarAppearanceUpdate", "v@:").m<&vc_popoverSize>("contentSizeForViewInPopover", S + "@:")
      .m<&vc_setPopoverSize>("setContentSizeForViewInPopover:", "v@:" + S)
      .m<&vc_modalInPopover>("isModalInPopover", "c@:").m<&vc_setModalInPopover>("setModalInPopover:", "v@:c")
      .m<&vc_hookObj>("setHidesBottomBarWhenPushed:", "v@:c")
      .m<&vc_segueTemplates>("storyboardSegueTemplates").m<&vc_setSegueTemplates>("_setStoryboardSegueTemplates:", "v@:@")
      .m<&vc_performSegue>("performSegueWithIdentifier:sender:", "v@:@@");
    // UIViewController's own base implementations: subclasses override them, and engines
    // look them up to copy their type encodings (Unity asserted when they were missing).
    const auto base = [&](const char* sel, auto fn, const char* types, const char* what) {
        supportMethod(p, vc, "UIViewController", sel, fn, SupportStatus::Real, what, types);
    };
    const auto noop = [](Ctx& x) { callWrapped<&vc_hook>(x); };
    base("shouldPerformSegueWithIdentifier:sender:", [](Ctx& x) { callWrapped<&vc_shouldPerformSegue>(x); }, "c@:@@", "UIKit's base returns YES");
    base("prepareForSegue:sender:", [](Ctx& x) { callWrapped<&vc_prepareForSegue>(x); }, "v@:@@", "UIKit's base does nothing");
    base("willRotateToInterfaceOrientation:duration:", noop, "v@:id", "UIKit's base does nothing");
    base("didRotateFromInterfaceOrientation:", noop, "v@:i", "UIKit's base does nothing");
    base("willAnimateRotationToInterfaceOrientation:duration:", noop, "v@:id", "UIKit's base does nothing");
    base("viewWillTransitionToSize:withTransitionCoordinator:", noop, "v@:{CGSize=ff}@",
         "UIKit's base forwards to child controllers; this one has none to forward to");
    base("preferredStatusBarUpdateAnimation", [](Ctx& x) { callWrapped<&vc_fade>(x); }, "i@:", "UIKit's default, UIStatusBarAnimationFade");
    base("prefersHomeIndicatorAutoHidden", [](Ctx& x) { callWrapped<&vc_editing>(x); }, "c@:", "UIKit's default, NO");
    base("preferredScreenEdgesDeferringSystemGestures", [](Ctx& x) { callWrapped<&vc_zero>(x); }, "I@:", "UIKit's default, UIRectEdgeNone");
    for (const char* sel : {"childViewControllerForStatusBarHidden", "childViewControllerForStatusBarStyle",
                            "childViewControllerForHomeIndicatorAutoHidden", "childViewControllerForScreenEdgesDeferringSystemGestures"})
        base(sel, [](Ctx& x) { callWrapped<&vc_nil>(x); }, "@@:", "UIKit's default, nil");
    base("setNeedsUpdateOfHomeIndicatorAutoHidden", noop, "v@:", "There is no home indicator to update");
    base("setNeedsUpdateOfScreenEdgesDeferringSystemGestures", noop, "v@:", "There are no system edge gestures to update");
}

void setViewFrame(Ctx& x, id view, const G::Rect& f) {
    LayerData& l = layerData(x, viewLayer(x, view));
    const G::Size old{l.bounds.w, l.bounds.h};
    layerSetFrame(x, viewLayer(x, view), f);
    boundsSizeChanged(x, view, old, {l.bounds.w, l.bounds.h});
}

} // namespace Hydrogen::Runtime::UIKit
