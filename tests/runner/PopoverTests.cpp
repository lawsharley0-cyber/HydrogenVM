// What iPad versions of games need: the small panels that open beside a button (Popover.cpp), where they go, what a tap
// does, and that the game hears of it; and a window from the game's file that fills the larger screen.
#include "runtime/Session.hpp"
#include "runtime/foundation/Foundation.hpp"
#include "runtime/uikit/UIKit.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;

namespace {

using Check = std::function<void(bool, const char*)>;
using ObjC::id;
using Graphics::Rect;
using UIKit::fbits;

struct Heard { int should = 0, did = 0, appeared = 0, disappeared = 0, pressed = 0, cancelled = 0; bool allow = true; float widthThen = 0; std::function<void(Ctx&, id)> asked; } heard;

// An iPad game with a button, held in one of the four ways.
struct Tablet {
    Process p;
    CPU::Cpu& cpu;
    Ctx x;
    ObjC::Runtime& r;
    UIKit::UIState& u;
    id window = 0, root = 0, view = 0, button = 0, page = 0, pageView = 0, delegate = 0;

    explicit Tablet(int orientation) : p(config()), cpu(p.mainThread().cpu), x{p, cpu, p.mem()}, r(ObjC::rt(p)), u(UIKit::ui(p)) {
        cpu.r[CPU::kSP] = p.heap().allocZeroed(65536) + 65536 - 256;
        heard = {};
        u.screenW = 768; u.screenH = 1024;
        u.statusBarOrientation = orientation;
        r.defineClass("PopoverPage", "UIViewController")
            .method("viewWillAppear:", [](Ctx& y) { ++heard.appeared; heard.widthThen = UIKit::getRect(y, id(ObjC::rt(y).send(y.cpu, y.cpu.r[0], "view")), "bounds").w; }, "v@:c")
            .method("viewWillDisappear:", [](Ctx&) { ++heard.disappeared; }, "v@:c");
        r.defineClass("PopoverDelegate", "NSObject")
            .method("popoverControllerShouldDismissPopover:", [](Ctx& y) { ++heard.should; if (heard.asked) heard.asked(y, y.cpu.r[2]); y.cpu.r[0] = heard.allow; }, "c@:@")
            .method("imagePickerControllerDidCancel:", [](Ctx&) { ++heard.cancelled; }, "v@:@")
            .method("popoverControllerDidDismissPopover:", [](Ctx&) { ++heard.did; }, "v@:@")
            .method("press:", [](Ctx&) { ++heard.pressed; }, "v@:@");
        const bool onSide = orientation >= 3;
        const float w = onSide ? 1024 : 768, h = onSide ? 768 : 1024;
        window = make("UIWindow", {0, 0, 768, 1024});
        root = make("UIViewController");
        view = make("UIView", {0, 0, w, h});
        send(root, "setView:", {view});
        send(window, "addSubview:", {view});
        auto& l = UIKit::layerData(x, UIKit::viewLayer(x, view));
        const float turn[] = {0, 0, 3.14159265f, 3.14159265f / 2, -3.14159265f / 2};
        l.transform = UIKit::from2D(Graphics::Affine::rotate(turn[orientation]));
        l.position = {384, 512};
        u.app = id(send(r.getClass("UIApplication"), "sharedApplication"));
        if (!u.app) u.app = make("UIApplication");
        delegate = make("PopoverDelegate");
        button = make("UIButton", {500, 100, 80, 40});
        send(button, "addTarget:action:forControlEvents:", {delegate, r.sel("press:"), 1u << 6});
        send(view, "addSubview:", {button});
        send(window, "makeKeyAndVisible");
        page = make("PopoverPage");
        pageView = make("UIView", {0, 0, 10, 10});
        send(page, "setView:", {pageView});
        send(page, "setContentSizeForViewInPopover:", {fbits(320), fbits(400)});
    }
    static ProcessConfig config() {
        ProcessConfig cfg;
        cfg.homePath = "/tmp/hvm-popover-tests";
        cfg.log = [](LogLevel, const std::string&) {};
        return cfg;
    }
    uint64_t send(id obj, const char* sel, std::initializer_list<uint32_t> args = {}) { return r.send(cpu, obj, sel, args); }
    uint32_t send32(id obj, const char* sel, std::initializer_list<uint32_t> args = {}) { return uint32_t(send(obj, sel, args)); }
    bool yes(id obj, const char* sel) { return (send(obj, sel) & 0xFF) != 0; }
    id alloc(const char* cls) { return id(send(r.getClass(cls), "alloc")); }
    id make(const char* cls) { return id(send(alloc(cls), "init")); }
    id make(const char* cls, Rect f) { return id(UIKit::sendRect(x, alloc(cls), r.sel("initWithFrame:"), f)); }
    id popover() {
        const id made = id(send(alloc("UIPopoverController"), "initWithContentViewController:", {page}));
        send(made, "setDelegate:", {delegate});
        return made;
    }
    void open(id popover, Rect from, uint32_t arrows) {
        send(popover, "presentPopoverFromRect:inView:permittedArrowDirections:animated:", {fbits(from.x), fbits(from.y), fbits(from.w), fbits(from.h), view, arrows, 0});
    }
    Rect on(id of, id in) {   // where one view is in another, in whichever window
        const uint32_t tmp = p.heap().allocZeroed(16);
        const Rect b = UIKit::getRect(x, of, "bounds");
        p.callGuest(cpu, r.lookupForSend(r.classOf(of), r.sel("convertRect:toView:")), {tmp, of, r.sel("convertRect:toView:"), fbits(b.x), fbits(b.y), fbits(b.w), fbits(b.h), in});
        const Rect found = CG::toG(CG::readStruct<CG::CGRect>(x, tmp));
        p.heap().free(tmp);
        return found;
    }
    // A finger on a place of the game's own view.
    void tap(float px, float py) {
        const Graphics::Point at = UIKit::layerToSuper(UIKit::layerData(x, UIKit::viewLayer(x, view))).apply({px, py});
        for (const TouchPhase phase : {TouchPhase::Began, TouchPhase::Ended}) {
            p.injectTouch(phase, at.x, at.y, 1);
            for (int i = 0; i < 4; ++i) Foundation::mainRunLoop(p).runOnce(cpu, 0.0);
            UIKit::runFrame(x, 0);
        }
    }
};
bool near(const Rect& a, const Rect& b) {
    return std::fabs(a.x - b.x) < 0.6f && std::fabs(a.y - b.y) < 0.6f && std::fabs(a.w - b.w) < 0.6f && std::fabs(a.h - b.h) < 0.6f;
}

void places(const Check& check) {
    bool below = true, appears = true, closes = true, button = true;
    for (const int way : {1, 2, 3, 4}) {
        Tablet t(way);
        const id p = t.popover();
        const size_t windows = t.u.windows.size();
        t.open(p, {500, 100, 80, 40}, 15);
        // 14 points below the button for the arrow, a frame of 7 around the content, and in the middle of it.
        const float left = 540 - 160;
        const Rect got = t.on(t.pageView, t.view);
        below = below && t.yes(p, "isPopoverVisible") && uint32_t(t.send(p, "popoverArrowDirection")) == 1 && near(got, {left, 100 + 40 + 14 + 7, 320, 400});
        if (!near(got, {left, 161, 320, 400})) std::printf("    held way %d: %.1f %.1f %.1f %.1f\n", way, got.x, got.y, got.w, got.h);
        appears = appears && heard.appeared == 1 && heard.widthThen == 320 && heard.disappeared == 0;
        t.tap(left + 30, 300);   // inside: nothing closes
        button = button && t.yes(p, "isPopoverVisible");
        t.tap(540, 120);         // the button is covered, so this closes the panel and doesn't press it
        button = button && heard.pressed == 0 && !t.yes(p, "isPopoverVisible");
        closes = closes && heard.should == 1 && heard.did == 1 && heard.disappeared == 1 && t.u.windows.size() == windows &&
                 !UIKit::viewWindow(t.x, t.pageView) && uint32_t(t.send(p, "popoverArrowDirection")) == 0xFFFFFFFFu;
        t.tap(540, 120);
        button = button && heard.pressed == 1;
    }
    check(below, "popover: it opens below its button, whichever way the iPad is held");
    check(appears, "popover: the page in it is told that it appears, and has its size by then");
    check(closes, "popover: a tap beside it asks the game, closes it and tells the game");
    check(button, "popover: a tap in it stays there, and one on the game beneath only closes it");
}

void sides(const Check& check) {
    Tablet t(1);
    const id p = t.popover();
    const auto at = [&](Rect from, uint32_t arrows) {
        t.open(p, from, arrows);
        const Rect r = t.on(t.pageView, t.view);
        const uint32_t arrow = uint32_t(t.send(p, "popoverArrowDirection"));
        t.send(p, "dismissPopoverAnimated:", {0});
        return std::pair{r, arrow};
    };
    const auto [above, a1] = at({300, 900, 60, 40}, 15);
    check(a1 == 2 && near(above, {330 - 160, 900 - 14 - 7 - 400, 320, 400}), "popover: above a button at the bottom");
    const auto [right, a2] = at({100, 500, 60, 40}, 4);
    check(a2 == 4 && near(right, {160 + 14 + 7, 520 - 200, 320, 400}), "popover: to the right when the game asks for that");
    const auto [left, a3] = at({600, 500, 60, 40}, 8);
    check(a3 == 8 && near(left, {600 - 14 - 7 - 320, 520 - 200, 320, 400}), "popover: to the left when the game asks for that");
    const auto [low, a7] = at({600, 980, 60, 40}, 8);
    check(a7 == 8 && near(low, {600 - 14 - 7 - 320, 1024 - 10 - 7 - 400, 320, 400}), "popover: beside a button at the very bottom it still is on the screen");
    check(heard.should == 0 && heard.did == 0, "popover: a game that closes it itself isn't told about it");
    // Too tall for either side: the larger one, cut to what is there.
    t.send(t.page, "setContentSizeForViewInPopover:", {fbits(320), fbits(1100)});
    const auto [cut, a4] = at({300, 400, 60, 40}, 3);
    check(a4 == 1 && near(cut, {170, 440 + 14 + 7, 320, 1024 - 10 - 7 - 461}), "popover: one that is too tall takes the side with more room and stays on the screen");
    // A game that fills the screen with its button: there is no side left.
    const auto [middle, a5] = at({0, 0, 768, 1024}, 15);
    check(a5 == 0xFFFFFFFFu && near(middle, {384 - 160, 17, 320, 1024 - 34}), "popover: in the middle when no side has room");
    t.send(p, "setPopoverContentSize:animated:", {fbits(200), fbits(100), 0});
    const auto [own, a6] = at({300, 400, 60, 40}, 15);
    check(a6 == 1 && near(own, {230, 461, 200, 100}), "popover: its own size comes before the one of its page");
}

void answers(const Check& check) {
    Tablet t(1);
    const id p = t.popover();
    const id turn = t.make("NSAutoreleasePool");   // each event of a game has one
    heard.allow = false;
    t.open(p, {500, 100, 80, 40}, 15);
    t.tap(50, 900);
    check(heard.should == 1 && heard.did == 0 && t.yes(p, "isPopoverVisible"), "popover: it stays open when the game says so");
    heard.allow = true;
    t.send(t.page, "setModalInPopover:", {1});
    t.tap(50, 900);
    check(heard.should == 1 && t.yes(p, "isPopoverVisible"), "popover: it stays open while its page needs an answer");
    t.send(t.page, "setModalInPopover:", {0});
    // The button beside it stays in use when the game asks for that.
    const id kept = Foundation::makeArray(t.x, {t.button});
    t.send(p, "setPassthroughViews:", {kept});
    t.tap(520, 110);
    check(heard.pressed == 1 && heard.should == 1 && t.yes(p, "isPopoverVisible"), "popover: a view that the game keeps in use still gets its taps");
    // Another page and another size while it is open.
    const id other = t.make("PopoverPage"), otherView = t.make("UIView", {0, 0, 10, 10});
    t.send(other, "setView:", {otherView});
    t.send(other, "setContentSizeForViewInPopover:", {fbits(240), fbits(200)});
    t.send(p, "setContentViewController:animated:", {other, 0});
    check(!UIKit::viewWindow(t.x, t.pageView) && near(t.on(otherView, t.view), {540 - 120, 161, 240, 200}), "popover: another page can take its place");
    t.send(p, "setPopoverContentSize:", {fbits(300), fbits(220)});
    check(near(t.on(otherView, t.view), {540 - 150, 161, 300, 220}), "popover: it can change its size while it is open");
    // A game that forgets it: nothing stays on the screen.
    t.send(turn, "drain");
    const size_t windows = t.u.windows.size();
    t.send(p, "release");
    check(t.u.windows.size() == windows - 1 && !UIKit::viewWindow(t.x, otherView), "popover: one that the game lets go of is gone from the screen");
}

// The page asks for its size late, or again.
void sizes(const Check& check) {
    Tablet t(1);
    t.r.defineClass("PopoverLatePage", "UIViewController")
        .method("loadView", [](Ctx& y) {
            const id self = y.cpu.r[0];
            const id view = id(UIKit::sendRect(y, id(ObjC::rt(y).send(y.cpu, ObjC::rt(y).getClass("UIView"), "alloc")), ObjC::rt(y).sel("initWithFrame:"), {0, 0, 10, 10}));
            ObjC::rt(y).send(y.cpu, self, "setView:", {view});
            ObjC::rt(y).send(y.cpu, self, "setContentSizeForViewInPopover:", {fbits(200), fbits(150)});
        }, "v@:");
    const id late = t.make("PopoverLatePage");
    const id p = id(t.send(t.alloc("UIPopoverController"), "initWithContentViewController:", {late}));
    t.open(p, {500, 100, 80, 40}, 15);
    const id lateView = id(t.send(late, "view"));
    check(near(t.on(lateView, t.view), {540 - 100, 161, 200, 150}), "popover: a page that says its size when it makes its view gets that size");
    t.send(late, "setContentSizeForViewInPopover:", {fbits(300), fbits(250)});
    check(near(t.on(lateView, t.view), {540 - 150, 161, 300, 250}), "popover: it grows with its page while it is open");
    // Another says it before it has a view. Asking for that view then must not make it again and again.
    static int loads;
    loads = 0;
    t.r.defineClass("PopoverEarlyPage", "UIViewController")
        .method("loadView", [](Ctx& y) {
            const id self = y.cpu.r[0];
            if (++loads > 5) return;
            ObjC::rt(y).send(y.cpu, self, "setContentSizeForViewInPopover:", {fbits(200), fbits(150)});
            const id view = id(UIKit::sendRect(y, id(ObjC::rt(y).send(y.cpu, ObjC::rt(y).getClass("UIView"), "alloc")), ObjC::rt(y).sel("initWithFrame:"), {0, 0, 10, 10}));
            ObjC::rt(y).send(y.cpu, self, "setView:", {view});
        }, "v@:");
    const id early = t.make("PopoverEarlyPage"), e = id(t.send(t.alloc("UIPopoverController"), "initWithContentViewController:", {early}));
    t.open(e, {500, 100, 80, 40}, 15);
    check(loads == 1 && near(t.on(id(t.send(early, "view")), t.view), {540 - 100, 161, 200, 150}), "popover: a page that says its size before it has a view is loaded once");
    t.send(e, "dismissPopoverAnimated:", {0});
    t.send(p, "setPopoverContentSize:", {fbits(100), fbits(100)});
    t.send(late, "setContentSizeForViewInPopover:", {fbits(300), fbits(250)});
    check(near(t.on(lateView, t.view), {540 - 50, 161, 100, 100}), "popover: a size of its own stays, whatever the page asks for");
    t.send(p, "dismissPopoverAnimated:", {0});

    const id nav = id(t.send(t.alloc("UINavigationController"), "initWithRootViewController:", {t.page}));
    const id q = id(t.send(t.alloc("UIPopoverController"), "initWithContentViewController:", {nav}));
    t.open(q, {500, 100, 80, 40}, 15);
    const id navView = id(t.send(nav, "view"));
    const bool first = near(t.on(navView, t.view), {540 - 160, 161, 320, 444});
    const id next = t.make("PopoverPage");
    t.send(next, "setView:", {t.make("UIView", {0, 0, 10, 10})});
    t.send(next, "setContentSizeForViewInPopover:", {fbits(240), fbits(200)});
    t.send(nav, "pushViewController:animated:", {next, 0});
    const bool second = near(t.on(navView, t.view), {540 - 120, 161, 240, 244});
    t.send(nav, "popViewControllerAnimated:", {0});
    check(first && second && near(t.on(navView, t.view), {540 - 160, 161, 320, 444}), "popover: it takes the size of whichever page its navigation shows");
}

// The game lets go of the popover while it is asked whether that may close.
void letGoOf(const Check& check) {
    Tablet t(1);
    const id p = t.popover();
    const size_t windows = t.u.windows.size();
    t.open(p, {500, 100, 80, 40}, 15);
    heard.asked = [](Ctx& y, id popover) { ObjC::rt(y).send(y.cpu, popover, "release"); };
    t.tap(50, 900);
    check(heard.should == 1 && heard.did == 1 && t.u.windows.size() == windows, "popover: a game may let go of it while it is asked");
    const id second = t.popover();
    t.open(second, {500, 100, 80, 40}, 15);
    heard.asked = [](Ctx& y, id popover) { ObjC::rt(y).send(y.cpu, popover, "dismissPopoverAnimated:", {0}); };
    t.tap(50, 900);
    check(heard.should == 2 && heard.did == 1 && !t.yes(second, "isPopoverVisible"), "popover: one that the game closes at that moment isn't closed twice");
    heard.asked = nullptr;

    // Or while its page is asked how large it wants to be.
    static id open;
    static int after;
    after = 0;
    t.r.defineClass("PopoverClosingPage", "UIViewController")
        .method("loadView", [](Ctx& y) {
            const id self = y.cpu.r[0], view = id(UIKit::sendRect(y, id(ObjC::rt(y).send(y.cpu, ObjC::rt(y).getClass("UIView"), "alloc")), ObjC::rt(y).sel("initWithFrame:"), {0, 0, 10, 10}));
            ObjC::rt(y).send(y.cpu, self, "setView:", {view});
            ObjC::rt(y).send(y.cpu, open, "dismissPopoverAnimated:", {0});
            ObjC::rt(y).send(y.cpu, open, "release");
        }, "v@:")
        .method("viewWillAppear:", [](Ctx&) { ++after; }, "v@:c");
    open = id(t.send(t.alloc("UIPopoverController"), "initWithContentViewController:", {t.make("PopoverClosingPage")}));
    const size_t before = t.u.windows.size();
    t.open(open, {500, 100, 80, 40}, 15);
    check(t.u.windows.size() == before && after == 0, "popover: a page may close it, and let go of it, while its view is made");
    // The same for one that takes another's place in an open panel.
    open = t.popover();
    t.open(open, {500, 100, 80, 40}, 15);
    const id closing = t.make("PopoverClosingPage");
    t.send(open, "setContentViewController:animated:", {closing, 0});
    check(t.u.windows.size() == before && after == 0 && !UIKit::viewWindow(t.x, id(t.send(closing, "view"))), "popover: also when it has just taken another page's place");
    // One that puts the first page back instead.
    static id firstPage;
    firstPage = t.page;
    t.r.defineClass("PopoverGivingWayPage", "UIViewController")
        .method("loadView", [](Ctx& y) {
            const id self = y.cpu.r[0], view = id(UIKit::sendRect(y, id(ObjC::rt(y).send(y.cpu, ObjC::rt(y).getClass("UIView"), "alloc")), ObjC::rt(y).sel("initWithFrame:"), {0, 0, 10, 10}));
            ObjC::rt(y).send(y.cpu, self, "setView:", {view});
            ObjC::rt(y).send(y.cpu, open, "setContentViewController:animated:", {firstPage, 0});
        }, "v@:");
    open = t.popover();
    t.open(open, {500, 100, 80, 40}, 15);
    const id giving = t.make("PopoverGivingWayPage");
    t.send(open, "setContentViewController:animated:", {giving, 0});
    check(UIKit::viewWindow(t.x, t.pageView) && !UIKit::viewWindow(t.x, id(t.send(giving, "view"))) && near(t.on(t.pageView, t.view), {540 - 160, 161, 320, 400}),
          "popover: a page may put another in its place while its view is made");
    t.send(open, "dismissPopoverAnimated:", {0});

    // Or while its navigation is asked which page it shows, when nothing else holds it any more.
    static bool goes;
    goes = false;
    t.r.defineClass("PopoverForgettingNavigation", "UINavigationController")
        .method("topViewController", [](Ctx& y) {
            if (std::exchange(goes, false)) ObjC::rt(y).send(y.cpu, open, "release");
            y.cpu.r[0] = firstPage;
        }, "@@:");
    const id opening = t.make("NSAutoreleasePool");
    open = id(t.send(t.alloc("UIPopoverController"), "initWithContentViewController:", {t.send32(t.alloc("PopoverForgettingNavigation"), "initWithRootViewController:", {t.page})}));
    t.open(open, {500, 100, 80, 40}, 15);
    t.send(opening, "drain");
    const bool shown = t.u.windows.size() == before + 1;
    const id asking = t.make("NSAutoreleasePool");
    goes = true;
    t.send(t.page, "setContentSizeForViewInPopover:", {fbits(200), fbits(100)});
    const bool whole = t.u.windows.size() == before + 1 && t.yes(open, "isPopoverVisible");   // until the end of this event
    t.send(asking, "drain");
    check(shown && whole && !goes && t.u.windows.size() == before, "popover: the game may let go of it while it is asked which page it shows");
}

// A photo picker in a popover: the phone shows its own, over everything.
void photos(const Check& check) {
    Tablet t(1);
    std::vector<UIKit::PhotoPickerRequest> asked;
    UIKit::setPhotoPickerObserver(t.p, [&](const UIKit::PhotoPickerRequest& q) { asked.push_back(q); });
    const auto answer = [&] {
        UIKit::submitPhotoPickerResult(t.p, asked.back().requestId, {});
        for (int i = 0; i < 4; ++i) Foundation::mainRunLoop(t.p).runOnce(t.cpu, 0.0);
    };
    const id picker = t.make("UIImagePickerController");
    t.send(picker, "setDelegate:", {t.delegate});
    const id p = id(t.send(t.alloc("UIPopoverController"), "initWithContentViewController:", {picker}));
    t.send(p, "setDelegate:", {t.delegate});
    t.open(p, {500, 100, 80, 40}, 15);
    const bool shows = asked.size() == 1 && asked[0].active && t.yes(p, "isPopoverVisible");
    answer();
    check(shows && heard.cancelled == 1 && heard.did == 1 && !t.yes(p, "isPopoverVisible") && !t.u.activePhotoPicker, "popover: a photo picker is closed when the player cancels, and the game hears of it");
    t.open(p, {500, 100, 80, 40}, 15);
    check(asked.back().active && asked.back().requestId != asked[0].requestId && t.yes(p, "isPopoverVisible"), "popover: it can be opened again after that");

    // The game closes it in its answer and opens the same picker again.
    heard.cancelled = heard.did = 0;
    static id again, from;
    again = p; from = t.view;
    t.r.defineClass("PopoverReopener", "NSObject").method("imagePickerControllerDidCancel:", [](Ctx& y) {
        ++heard.cancelled;
        ObjC::rt(y).send(y.cpu, again, "dismissPopoverAnimated:", {0});
        ObjC::rt(y).send(y.cpu, again, "presentPopoverFromRect:inView:permittedArrowDirections:animated:", {fbits(500), fbits(100), fbits(80), fbits(40), from, 15, 0});
    }, "v@:@");
    t.send(picker, "setDelegate:", {t.make("PopoverReopener")});
    answer();
    check(heard.cancelled == 1 && heard.did == 0 && asked.back().active && t.yes(p, "isPopoverVisible") && t.u.activePhotoPicker == picker,
          "popover: one that the game opens again in its answer stays open");
    t.send(picker, "setDelegate:", {t.delegate});

    // A page of the game's own takes its place, and the other way round.
    t.send(p, "setContentViewController:", {t.page});
    check(!asked.back().active && !t.u.activePhotoPicker && t.yes(p, "isPopoverVisible") && near(t.on(t.pageView, t.view), {540 - 160, 161, 320, 400}),
          "popover: a page of the game takes the photo picker's place");
    const size_t windows = t.u.windows.size();
    t.send(p, "setContentViewController:animated:", {picker, 0});
    check(asked.back().active && t.u.activePhotoPicker == picker && t.u.windows.size() == windows - 1 && !UIKit::viewWindow(t.x, t.pageView) && t.yes(p, "isPopoverVisible"),
          "popover: a photo picker takes the page's place");
    t.send(p, "dismissPopoverAnimated:", {0});
    check(!asked.back().active && !t.u.activePhotoPicker && heard.did == 0, "popover: the game can close the photo picker itself");
    UIKit::setPhotoPickerObserver(t.p, nullptr);
}

void fromBar(const Check& check) {
    Tablet t(3);
    const id item = id(t.send(t.alloc("UIBarButtonItem"), "initWithTitle:style:target:action:", {Foundation::makeString(t.x, "Menu"), 0, 0, 0}));
    const id p = t.popover();
    t.send(p, "presentPopoverFromBarButtonItem:permittedArrowDirections:animated:", {item, 15, 0});
    check(near(t.on(t.pageView, t.view), {512 - 160, 384 - 200, 320, 400}), "popover: from an item that is in no bar, in the middle");
    t.send(p, "dismissPopoverAnimated:", {0});
    const id bar = t.make("UINavigationBar", {0, 20, 1024, 44}), top = id(t.send(t.alloc("UINavigationItem"), "initWithTitle:", {0}));
    t.send(top, "setRightBarButtonItem:", {item});
    t.send(bar, "setItems:", {Foundation::makeArray(t.x, {top})});
    t.send(t.view, "addSubview:", {bar});
    t.send(p, "presentPopoverFromBarButtonItem:permittedArrowDirections:animated:", {item, 15, 0});
    check(uint32_t(t.send(p, "popoverArrowDirection")) == 1 && near(t.on(t.pageView, t.view), {1024 - 17 - 320, 20 + 37 + 14 + 7, 320, 400}), "popover: below the bar's button");
    t.send(p, "dismissPopoverAnimated:", {0});
    // In a navigation controller there is a bar above the page.
    const id nav = id(t.send(t.alloc("UINavigationController"), "initWithRootViewController:", {t.page}));
    const id inNav = id(t.send(t.alloc("UIPopoverController"), "initWithContentViewController:", {nav}));
    const uint32_t tmp = t.p.heap().allocZeroed(8);
    t.p.callGuest(t.cpu, t.r.lookupForSend(t.r.classOf(inNav), t.r.sel("popoverContentSize")), {tmp, inNav, t.r.sel("popoverContentSize")});
    const auto size = CG::readStruct<CG::CGSize>(t.x, tmp);
    check(size.width == 320 && size.height == 444, "popover: a page in a navigation controller has room for its bar");
}

// A file of Interface Builder (NIBArchive) with a 320x480 window and a view in it that grows with it, as most games for both
// devices have. `fill`: "Full Screen at Launch".
std::vector<uint8_t> windowFile(bool fill) {
    std::vector<uint8_t> b(50, 0);
    const std::string magic = "NIBArchive";
    std::copy(magic.begin(), magic.end(), b.begin());
    const auto u32 = [&](uint32_t n) { for (int i = 0; i < 4; ++i) b.push_back(uint8_t(n >> (i * 8))); };
    const auto var = [&](size_t n) { b.push_back(uint8_t(n | 0x80)); };
    const auto text = [&](const std::string& t) { b.insert(b.end(), t.begin(), t.end()); };
    const auto floats = [&](size_t key, std::initializer_list<float> v) {
        var(key); b.push_back(8); var(1 + v.size() * 4); b.push_back(6);
        for (float f : v) u32(fbits(f));
    };
    const auto ref = [&](size_t key, uint32_t object) { var(key); b.push_back(10); u32(object); };
    std::vector<uint32_t> head;
    head = {5, uint32_t(b.size())};
    for (const auto& o : {std::array<size_t, 3>{0, 0, 1}, {1, 1, 1}, {2, 2, 4}, {1, 6, 1}, {3, 7, 3}}) for (size_t n : o) var(n);   // class, first value, how many
    const std::vector<std::string> keys = {"UINibTopLevelObjectsKey", "NS.objects", "UIBounds", "UICenter", "UISubviews", "UIResizesToFullScreen", "UIAutoresizingMask"};
    head.insert(head.end(), {uint32_t(keys.size()), uint32_t(b.size())});
    for (const auto& k : keys) { var(k.size()); text(k); }
    head.insert(head.end(), {10, uint32_t(b.size())});
    ref(0, 1);
    ref(1, 2);
    floats(2, {0, 0, 320, 480}); floats(3, {160, 240}); ref(4, 3); var(5); b.push_back(fill ? 5 : 4);
    ref(1, 4);
    floats(2, {0, 0, 320, 480}); floats(3, {160, 240}); var(6); b.push_back(0); b.push_back(18);
    const std::vector<std::string> classes = {"NSObject", "NSArray", "UIWindow", "UIView"};
    head.insert(head.end(), {uint32_t(classes.size()), uint32_t(b.size())});
    for (const auto& c : classes) { var(c.size()); var(0); text(c); }
    for (size_t i = 0; i < head.size(); ++i) for (int k = 0; k < 4; ++k) b[18 + i * 4 + size_t(k)] = uint8_t(head[i] >> (k * 8));
    return b;
}

void windowOfAFile(const Check& check) {
    for (const bool fill : {true, false}) {
        Tablet t(1);
        const auto file = windowFile(fill);
        const uint32_t at = t.p.heap().alloc(file.size());
        std::copy(file.begin(), file.end(), reinterpret_cast<uint8_t*>(t.x.mem.base() + at));
        const id data = id(t.send(t.r.getClass("NSData"), "dataWithBytes:length:", {at, uint32_t(file.size())}));
        const id nib = id(t.send(t.r.getClass("UINib"), "nibWithData:bundle:", {data, 0}));
        const id all = id(t.send(nib, "instantiateWithOwner:options:", {0, 0}));
        const id window = all && uint32_t(t.send(all, "count")) == 1 ? id(t.send(all, "objectAtIndex:", {0})) : 0;
        const id inside = window ? id(t.send(id(t.send(window, "subviews")), "lastObject")) : 0;
        if (!inside) { check(false, "a window from the game's file"); continue; }
        check(near(UIKit::getRect(t.x, window, "frame"), {0, 0, 768, 1024}), "a window from the game's file fills the iPad's screen");
        if (fill) check(near(UIKit::getRect(t.x, inside, "frame"), {0, 0, 768, 1024}), "\"Full Screen at Launch\": the game's view grows with its window");
        else check(near(UIKit::getRect(t.x, inside, "frame"), {0, 0, 320, 480}), "without it the view keeps the size it was drawn with");
    }
}

} // namespace

int runPopoverTests(const std::function<void(bool, const char*)>& check) {
    places(check);
    sides(check);
    answers(check);
    fromBar(check);
    sizes(check);
    letGoOf(check);
    photos(check);
    windowOfAFile(check);
    return 0;
}
