// UIPopoverController: the small panel that iPad apps open beside a button, for a menu or a list of levels. A tap
// beside it closes it. It has a window of its own above the one it was opened from, turned like the interface.
#include "UIKit.hpp"
#include <algorithm>
#include <cmath>

namespace Hydrogen::Runtime::UIKit {

using Foundation::autoreleased;

namespace {

const std::string kR = "{CGRect={CGPoint=ff}{CGSize=ff}}", kS = "{CGSize=ff}", kE = "{UIEdgeInsets=ffff}";
constexpr float kEdge = 10, kFrame = 7, kArrow = 14;   // to the screen's edge, around the content, and between the anchor and the panel
enum : uint32_t { kUp = 1, kDown = 2, kLeft = 4, kRight = 8, kAny = 15, kUnknown = 0xffffffff };   // UIPopoverArrowDirection

struct PopoverData : ObjC::HostObject {
    id content = 0, passthrough = 0;      // retained
    id delegate = 0;                      // not retained
    id window = 0, box = 0, cover = 0;    // window: retained while it is shown, with the other two in it
    bool visible = false, photoPicker = false, ownSize = false;
    bool placing = false, placeAgain = false;   // while `place` asks the game for its views and sizes
    uint32_t showing = 0;                 // which time it is that it is shown; 0: it isn't
    G::Size size;                         // what setPopoverContentSize: asked for
    G::Rect anchor;                       // on the screen
    uint32_t permitted = kAny, arrow = kUnknown;
    float level = 1;                      // of its window: above the one it was opened from
    UIEdgeInsets margins{kEdge, kEdge, kEdge, kEdge};
};
PopoverData& PD(Ctx& x, id p) { return rt(x).host<PopoverData>(p); }
struct Shown { explicit Shown(Process&) {} std::vector<id> all; uint32_t times = 0; };   // not retained: one that goes is hidden first
std::vector<id>& shown(Ctx& x) { return x.proc.service<Shown>().all; }
struct CoverData : ObjC::HostObject { id popover = 0; };   // not retained: a popover that goes takes its cover along

void setRetained(Ctx& x, id& slot, id v) { if (v) rt(x).retain(x.cpu, v); const id o = slot; slot = v; if (o) rt(x).release(x.cpu, o); }
id allocFrame(Ctx& x, Class cls, const G::Rect& f) { return id(sendRect(x, id(rt(x).send(x.cpu, cls, rt(x).selAlloc)), rt(x).sel("initWithFrame:"), f)); }
bool isPhotoPicker(Ctx& x, id controller) { return rt(x).isKindOf(controller, rt(x).getClass("UIImagePickerController")); }

G::Affine toScreen(Ctx& x, id view) {
    G::Affine t = viewToWindow(x, view);
    const id window = viewData(x, view).isWindow ? view : viewWindow(x, view);
    return window ? t.then(layerToSuper(layerData(x, viewLayer(x, window)))) : t;
}

G::Size wantedSize(Ctx& x, const PopoverData& d) {
    if (d.ownSize) return d.size;
    // A navigation controller is as large as the page it shows, and its bar.
    id page = d.content;
    float bar = 0;
    if (rt(x).isKindOf(page, rt(x).getClass("UINavigationController")))
        if (const id top = id(rt(x).send(x.cpu, page, "topViewController"))) { page = top; bar = 44; }
    G::Size s = getSize(x, page, rt(x).sel("contentSizeForViewInPopover"));
    s.h += bar;
    return s;
}

struct Place { G::Rect box; uint32_t arrow; };
// Where the panel goes: beside the anchor, on the first side that has room for all of it, else on the one with the most.
Place placeFor(const PopoverData& d, G::Size screen, const G::Rect& anchor, G::Size content) {
    const G::Rect room{d.margins.left, d.margins.top, screen.w - d.margins.left - d.margins.right, screen.h - d.margins.top - d.margins.bottom};
    const float w = std::clamp(content.w + 2 * kFrame, 60.0f, std::max(60.0f, room.w)), h = std::clamp(content.h + 2 * kFrame, 60.0f, std::max(60.0f, room.h));
    Place best{{room.x + (room.w - w) / 2, room.y + (room.h - h) / 2, w, h}, kUnknown};
    float bestShare = 0;
    for (const uint32_t side : {kUp, kDown, kLeft, kRight}) {
        if (!(d.permitted & side)) continue;
        // An arrow that points up belongs to a panel below the anchor.
        const float space = side == kUp ? room.maxY() - anchor.maxY() - kArrow : side == kDown ? anchor.y - kArrow - room.y
                          : side == kLeft ? room.maxX() - anchor.maxX() - kArrow : anchor.x - kArrow - room.x;
        const bool upright = side == kUp || side == kDown;
        const float need = upright ? h : w, share = std::min(1.0f, space / need);
        if (space < 60 || share <= bestShare) continue;
        bestShare = share;
        const float bw = upright ? w : std::min(w, space), bh = upright ? std::min(h, space) : h;
        const float midX = std::clamp(anchor.x + anchor.w / 2 - bw / 2, room.x, std::max(room.x, room.maxX() - bw));
        const float midY = std::clamp(anchor.y + anchor.h / 2 - bh / 2, room.y, std::max(room.y, room.maxY() - bh));
        best.arrow = side;
        best.box = side == kUp ? G::Rect{midX, anchor.maxY() + kArrow, bw, bh} : side == kDown ? G::Rect{midX, anchor.y - kArrow - bh, bw, bh}
                 : side == kLeft ? G::Rect{anchor.maxX() + kArrow, midY, bw, bh} : G::Rect{anchor.x - kArrow - bw, midY, bw, bh};
    }
    return best;
}

void placeContent(Ctx& x, PopoverData& d) {
    // A page may ask for another size as soon as it has its view, so the panel's is only looked at after that.
    const id view = id(rt(x).send(x.cpu, d.content, "view"));
    if (!d.box) return;
    const G::Rect box = layerFrame(layerData(x, viewLayer(x, d.box)));
    if (view)
        sendRect(x, view, rt(x).sel("setFrame:"), {kFrame, kFrame, box.w - 2 * kFrame, box.h - 2 * kFrame});
}

// Whatever the game does with it in between, such as letting go of it as soon as it hears that it closes.
void keepForNow(Ctx& x, id self) { autoreleased(x, rt(x).retain(x.cpu, self)); }

void placeOnce(Ctx& x, PopoverData& d) {
    auto& r = rt(x);
    const G::Rect cover = layerData(x, viewLayer(x, d.cover)).bounds;
    const G::Size wanted = wantedSize(x, d);
    if (!d.box) return;   // the game has closed it when it was asked
    const Place p = placeFor(d, {cover.w, cover.h}, toScreen(x, d.cover).inverted().applyRect(d.anchor), wanted);
    d.arrow = p.arrow;
    sendRect(x, d.box, r.sel("setFrame:"), p.box);
    // The arrow is a small square on its tip, half of it behind the panel.
    const id tip = viewData(x, d.cover).subviews.front();
    r.send(x.cpu, tip, "setHidden:", {p.arrow == kUnknown ? 1u : 0u});
    const G::Rect a = toScreen(x, d.cover).inverted().applyRect(d.anchor);
    const float ax = std::clamp(a.x + a.w / 2, p.box.x + 24, std::max(p.box.x + 24, p.box.maxX() - 24)), ay = std::clamp(a.y + a.h / 2, p.box.y + 24, std::max(p.box.y + 24, p.box.maxY() - 24));
    LayerData& l = layerData(x, viewLayer(x, tip));
    l.position = p.arrow == kUp ? G::Point{ax, p.box.y} : p.arrow == kDown ? G::Point{ax, p.box.maxY()} : p.arrow == kLeft ? G::Point{p.box.x, ay} : G::Point{p.box.maxX(), ay};
    placeContent(x, d);
    setNeedsComposite(x);
}
// Puts the panel, its arrow and its content where they belong. A page may ask for its size while it is being loaded, before
// it has a view: placing the panel then would load it again, and again. So that waits until this is done.
void place(Ctx& x, id self) {
    keepForNow(x, self);
    PopoverData& d = PD(x, self);
    d.placeAgain = true;
    if (d.placing) return;
    struct Placing { bool& on; ~Placing() { on = false; } } placing{d.placing = true};
    for (int turn = 0; d.box && d.placeAgain && turn < 4; ++turn) {   // a page that never makes up its mind stays as it is
        d.placeAgain = false;
        placeOnce(x, d);
    }
}

// Where it goes is in `d` already.
void show(Ctx& x, id self) {
    PopoverData& d = PD(x, self);
    if (!d.content) return;
    if (!d.visible) {
        shown(x).push_back(self);
        d.showing = ++x.proc.service<Shown>().times;
    }
    if (isPhotoPicker(x, d.content)) {   // the phone shows its own picker
        if (!d.visible) {
            d.visible = d.photoPicker = true;
            presentPhotoPicker(x, d.content);
        }
        return;
    }
    if (d.visible) { place(x, self); return; }
    auto& u = ui(x);
    auto& r = rt(x);
    x.proc.log(LogLevel::Info, "[Popover] " + r.className(r.classOf(d.content)));
    d.visible = true;
    const id win = allocFrame(x, u.window, {0, 0, u.screenW, u.screenH});
    setRetained(x, d.window, win);
    r.release(x.cpu, win);
    r.send(x.cpu, win, "setWindowLevel:", {fbits(d.level)});
    r.send(x.cpu, win, "setBackgroundColor:", {makeUIColor(x, {0, 0, 0, 0})});
    const int32_t turned = u.statusBarOrientation;   // 3 = LandscapeRight, as for alerts
    const bool onSide = turned >= 3;
    d.cover = allocFrame(x, r.getClass("__HVMPopoverCover"), {0, 0, onSide ? u.screenH : u.screenW, onSide ? u.screenW : u.screenH});
    r.host<CoverData>(d.cover).popover = self;
    r.send(x.cpu, d.cover, "setBackgroundColor:", {makeUIColor(x, {0, 0, 0, 0.12f})});
    if (turned != 1) {
        LayerData& l = layerData(x, viewLayer(x, d.cover));
        constexpr float kPi = 3.14159265f;
        l.transform = from2D(G::Affine::rotate(turned == 3 ? kPi / 2 : turned == 4 ? -kPi / 2 : kPi));
        l.position = {u.screenW / 2, u.screenH / 2};
    }
    r.send(x.cpu, win, "addSubview:", {d.cover});
    r.release(x.cpu, d.cover);
    const G::Color dark{0.11f, 0.13f, 0.18f, 0.97f};
    const id tip = allocFrame(x, u.view, {0, 0, 19, 19});
    r.send(x.cpu, tip, "setBackgroundColor:", {makeUIColor(x, dark)});
    r.send(x.cpu, tip, "setUserInteractionEnabled:", {0});
    layerData(x, viewLayer(x, tip)).transform = from2D(G::Affine::rotate(3.14159265f / 4));
    r.send(x.cpu, d.cover, "addSubview:", {tip});
    r.release(x.cpu, tip);
    d.box = allocFrame(x, u.view, {0, 0, 100, 100});
    r.send(x.cpu, d.box, "setBackgroundColor:", {makeUIColor(x, dark)});
    layerData(x, viewLayer(x, d.box)).cornerRadius = 9;
    r.send(x.cpu, d.cover, "addSubview:", {d.box});
    r.release(x.cpu, d.box);
    r.send(x.cpu, win, "setHidden:", {0});
    viewData(x, win).visible = true;
    if (std::find(u.windows.begin(), u.windows.end(), win) == u.windows.end()) u.windows.push_back(win);
    place(x, self);
    // Last, so that the content finds its size and a visible window when it is told that it appears.
    if (d.visible) if (const id view = id(r.send(x.cpu, d.content, "view"))) r.send(x.cpu, d.box, "addSubview:", {view});
}

void showAt(Ctx& x, id self, const G::Rect& anchorOnScreen, id presenter, uint32_t permitted) {
    PopoverData& d = PD(x, self);
    d.anchor = anchorOnScreen;
    d.permitted = permitted & kAny;
    d.level = presenter ? viewData(x, presenter).windowLevel + 1 : 1;
    show(x, self);
}

void hide(Ctx& x, id self) {
    PopoverData& d = PD(x, self);
    if (!d.visible) return;
    d.visible = false;
    d.showing = 0;
    std::erase(shown(x), self);
    d.arrow = kUnknown;
    if (d.photoPicker) { d.photoPicker = false; dismissPhotoPicker(x, d.content); return; }
    auto& u = ui(x);
    const id win = d.window;
    d.window = 0;
    rt(x).host<CoverData>(d.cover).popover = 0;
    d.cover = d.box = 0;
    if (const id view = rt(x).host<VCData>(d.content).view) rt(x).send(x.cpu, view, "removeFromSuperview");
    viewData(x, win).visible = false;
    std::erase(u.windows, win);
    autoreleased(x, win);
    setNeedsComposite(x);
}

bool delegateAnswers(Ctx& x, const PopoverData& d, const char* sel) { return d.delegate && rt(x).respondsTo(d.delegate, rt(x).sel(sel)); }
// The player has closed it, and the game hears of it. When the game does that itself, it doesn't.
void closedByPlayer(Ctx& x, id self) {
    keepForNow(x, self);
    PopoverData& d = PD(x, self);
    hide(x, self);
    if (delegateAnswers(x, d, "popoverControllerDidDismissPopover:")) rt(x).send(x.cpu, d.delegate, "popoverControllerDidDismissPopover:", {self});
}
// The player tapped beside it.
void tappedBeside(Ctx& x, id self) {
    keepForNow(x, self);
    PopoverData& d = PD(x, self);
    if (!d.visible || sendBool(x, d.content, "isModalInPopover")) return;
    if (delegateAnswers(x, d, "popoverControllerShouldDismissPopover:") && !sendBool(x, d.delegate, "popoverControllerShouldDismissPopover:", {self})) return;
    if (d.visible) closedByPlayer(x, self);
}

id pc_init(Ctx& x, id self, SEL, id content) {
    if (!content) { rt(x).release(x.cpu, self); return 0; }
    setRetained(x, PD(x, self).content, content);
    return self;
}
void pc_dealloc(Ctx& x, id self, SEL s) {
    if (PopoverData* d = rt(x).hostIf<PopoverData>(self)) {
        hide(x, self);
        setRetained(x, d->content, 0);
        setRetained(x, d->passthrough, 0);
    }
    rt(x).sendSuper(x.cpu, self, rt(x).getClass("NSObject"), s);
}
void pc_presentFromRect(Ctx& x, id self, SEL, CGRect rect, id view, uint32_t arrows, bool) {
    if (!view) return;
    showAt(x, self, toScreen(x, view).applyRect(CG::toG(rect)), viewData(x, view).isWindow ? view : viewWindow(x, view), arrows);
}
void pc_presentFromItem(Ctx& x, id self, SEL, id item, uint32_t arrows, bool) {
    G::Rect place;
    const id view = item ? barItemView(x, item, place) : 0;
    // An item that is in no bar has no place: the panel opens in the middle.
    showAt(x, self, view ? toScreen(x, view).applyRect(place) : G::Rect{}, view ? viewWindow(x, view) : ui(x).keyWindow, view ? arrows : 0);
}
void pc_dismiss(Ctx& x, id self, SEL, bool) { hide(x, self); }
bool pc_visible(Ctx& x, id self, SEL) { return PD(x, self).visible; }
uint32_t pc_arrow(Ctx& x, id self, SEL) { return PD(x, self).arrow; }
id pc_content(Ctx& x, id self, SEL) { return PD(x, self).content; }
void pc_setContentAnimated(Ctx& x, id self, SEL, id content, bool) {
    PopoverData& d = PD(x, self);
    if (!content || content == d.content) return;
    if (d.visible && (d.photoPicker || isPhotoPicker(x, content))) {   // the phone shows one of them, the game the other
        keepForNow(x, self);
        hide(x, self);
        setRetained(x, d.content, content);
        show(x, self);
        return;
    }
    if (d.box) if (const id old = rt(x).host<VCData>(d.content).view) rt(x).send(x.cpu, old, "removeFromSuperview");
    setRetained(x, d.content, content);
    if (!d.box) return;
    place(x, self);
    if (!d.box || d.content != content) return;   // the game has closed it meanwhile, or put something else in it
    if (const id view = id(rt(x).send(x.cpu, content, "view"))) rt(x).send(x.cpu, d.box, "addSubview:", {view});
}
void pc_setContent(Ctx& x, id self, SEL s, id content) { pc_setContentAnimated(x, self, s, content, false); }
void pc_size(Ctx& x, GuestPtr ret, id self, SEL) {
    const PopoverData& d = PD(x, self);
    const G::Size s = d.content ? wantedSize(x, d) : G::Size{};
    CG::writeStruct(x, ret, CGSize{s.w, s.h});
}
void pc_setSizeAnimated(Ctx& x, id self, SEL, CGSize s, bool) {
    PopoverData& d = PD(x, self);
    d.ownSize = s.width > 0 && s.height > 0;   // zero: back to what the content asks for
    d.size = {s.width, s.height};
    if (d.box) place(x, self);
}
void pc_setSize(Ctx& x, id self, SEL s, CGSize size) { pc_setSizeAnimated(x, self, s, size, false); }
id pc_delegate(Ctx& x, id self, SEL) { return PD(x, self).delegate; }
void pc_setDelegate(Ctx& x, id self, SEL, id d) { PD(x, self).delegate = d; }
id pc_passthrough(Ctx& x, id self, SEL) { return PD(x, self).passthrough; }
void pc_setPassthrough(Ctx& x, id self, SEL, id views) { setRetained(x, PD(x, self).passthrough, views); }
void pc_margins(Ctx& x, GuestPtr ret, id self, SEL) { CG::writeStruct(x, ret, PD(x, self).margins); }
void pc_setMargins(Ctx& x, id self, SEL, UIEdgeInsets m) { PD(x, self).margins = m; }

// ---- everything on the screen that isn't the panel
id cover_hitTest(Ctx& x, id self, SEL s, CGPoint p, id event) {
    const id hit = id(rt(x).sendSuper(x.cpu, self, ui(x).view, s, {fbits(p.x), fbits(p.y), event}));
    const id popover = rt(x).host<CoverData>(self).popover;
    if (hit != self || !popover || !PD(x, popover).passthrough) return hit;
    // The views that the game wants to keep in use while the panel is open.
    for (const id view : Foundation::arrayItems(x, PD(x, popover).passthrough)) {
        if (!viewWindow(x, view)) continue;
        const G::Point there = toScreen(x, view).inverted().apply(toScreen(x, self).apply(CG::toG(p)));
        if (const id inside = hitTest(x, view, there, event)) return inside;
    }
    return hit;
}
void cover_touchesEnded(Ctx& x, id self, SEL, id touches, id) {
    const id touch = id(rt(x).send(x.cpu, touches, "anyObject")), popover = rt(x).host<CoverData>(self).popover;
    // A touch inside that nobody wanted comes up here too.
    if (touch && popover && id(rt(x).send(x.cpu, touch, "view")) == self) tappedBeside(x, popover);
}

} // namespace

void popoverSizeChanged(Ctx& x, id controller) {
    for (const id self : std::vector<id>(shown(x))) {
        if (std::find(shown(x).begin(), shown(x).end(), self) == shown(x).end()) continue;   // the game has closed it meanwhile
        keepForNow(x, self);
        PopoverData& d = PD(x, self);
        if (!d.box || d.ownSize) continue;
        const bool navigates = rt(x).isKindOf(d.content, rt(x).getClass("UINavigationController"));
        if (d.content == controller || (navigates && id(rt(x).send(x.cpu, d.content, "topViewController")) == controller)) place(x, self);
    }
}

uint32_t popoverWithPicker(Ctx& x, id picker) {
    for (const id self : shown(x))
        if (const PopoverData& d = PD(x, self); d.photoPicker && d.content == picker) return d.showing;
    return 0;
}
void popoverPhotoChosen(Ctx& x, uint32_t showing) {
    for (const id self : std::vector<id>(shown(x)))
        if (showing && PD(x, self).showing == showing) return closedByPlayer(x, self);
}

void registerPopover(Process& p, ObjC::Runtime& r) {
    (void)p;
    r.defineClass("UIPopoverController", "NSObject")
        .m<&pc_init>("initWithContentViewController:").m<&pc_dealloc>("dealloc", "v@:")
        .m<&pc_presentFromRect>("presentPopoverFromRect:inView:permittedArrowDirections:animated:", "v@:" + kR + "@Ic")
        .m<&pc_presentFromItem>("presentPopoverFromBarButtonItem:permittedArrowDirections:animated:", "v@:@Ic")
        .m<&pc_dismiss>("dismissPopoverAnimated:", "v@:c").m<&pc_visible>("isPopoverVisible", "c@:")
        .m<&pc_arrow>("popoverArrowDirection", "I@:")
        .m<&pc_content>("contentViewController").m<&pc_setContent>("setContentViewController:", "v@:@")
        .m<&pc_setContentAnimated>("setContentViewController:animated:", "v@:@c")
        .m<&pc_size>("popoverContentSize", kS + "@:").m<&pc_setSize>("setPopoverContentSize:", "v@:" + kS)
        .m<&pc_setSizeAnimated>("setPopoverContentSize:animated:", "v@:" + kS + "c")
        .m<&pc_delegate>("delegate").m<&pc_setDelegate>("setDelegate:", "v@:@")
        .m<&pc_passthrough>("passthroughViews").m<&pc_setPassthrough>("setPassthroughViews:", "v@:@")
        .m<&pc_margins>("popoverLayoutMargins", kE + "@:").m<&pc_setMargins>("setPopoverLayoutMargins:", "v@:" + kE);
    r.defineClass("__HVMPopoverCover", "UIView")
        .m<&cover_hitTest>("hitTest:withEvent:", "@@:{CGPoint=ff}@").m<&cover_touchesEnded>("touchesEnded:withEvent:", "v@:@@");
}

} // namespace Hydrogen::Runtime::UIKit
