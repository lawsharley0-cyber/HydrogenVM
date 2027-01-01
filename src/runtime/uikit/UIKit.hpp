// HydrogenVM — UIKit / QuartzCore HLE: shared state and helpers.
//
// Model: every UIView owns a CALayer; the layer tree is the source of truth
// for geometry and appearance. Each frame (60 Hz, on the main run loop) the
// compositor redraws dirty layers (drawRect: / drawInContext:) into backing
// images and composites all visible windows into an RGBA framebuffer that is
// handed to the host app (or saved as a screenshot by the test runner).
#pragma once
#include <functional>
#include "CoreGraphics.hpp"
#include <array>
#include <deque>

namespace Hydrogen::Runtime::UIKit {

using Foundation::id;
using Foundation::SEL;
using Foundation::Class;
using Foundation::IMP;
using ObjC::rt;
namespace G = Graphics;
using CG::CGPoint;
using CG::CGSize;
using CG::CGRect;
using CG::CGAffineTransform;
using CG::UIEdgeInsets;

struct CATransform3D {
    float m11, m12, m13, m14, m21, m22, m23, m24, m31, m32, m33, m34, m41, m42, m43, m44;
    static constexpr bool kGuestStruct = true;
};
inline CATransform3D identity3D() { return {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}; }
inline G::Affine affineOf(const CATransform3D& t) { return {t.m11, t.m12, t.m21, t.m22, t.m41, t.m42}; }
inline CATransform3D from2D(const G::Affine& a) {
    CATransform3D t = identity3D();
    t.m11 = a.a; t.m12 = a.b; t.m21 = a.c; t.m22 = a.d; t.m41 = a.tx; t.m42 = a.ty;
    return t;
}

enum Gravity { kGravityResize, kGravityAspect, kGravityAspectFill, kGravityCenter, kGravityTop, kGravityBottom, kGravityLeft, kGravityRight,
               kGravityTopLeft, kGravityTopRight, kGravityBottomLeft, kGravityBottomRight };

// What a CAShapeLayer draws: a path in the layer's own coordinates.
struct ShapeData {
    id path = 0;                     // retained: the layer's own copy
    G::Color fill{0, 0, 0, 1}, stroke{0, 0, 0, 0};
    bool hasFill = true, hasStroke = false, evenOdd = false;
    float strokeStart = 0, strokeEnd = 1, lineWidth = 1, miterLimit = 10, dashPhase = 0;
    int lineCap = 0, lineJoin = 0;   // butt / miter
    id dashPattern = 0;              // retained NSArray of NSNumber, and the lengths read from it
    std::vector<float> dash;
};

struct LayerData : ObjC::HostObject {
    G::Rect bounds;
    G::Point position;
    G::Point anchor{0.5f, 0.5f};
    float zPosition = 0;
    CATransform3D transform = identity3D();
    CATransform3D sublayerTransform = identity3D();
    bool hidden = false, masksToBounds = false, opaque = false, needsDisplay = false, needsDisplayOnBoundsChange = false;
    bool geometryFlipped = false, doubleSided = true;
    float opacity = 1, cornerRadius = 0, borderWidth = 0, contentsScale = 1;
    G::Color background{0, 0, 0, 0}, border{0, 0, 0, 1};
    G::ImagePtr backgroundPattern;
    id contents = 0;                 // retained (CGImage)
    // CAGradientLayer: colors/locations as the app set them (retained arrays), the stops built
    // from them, and the axis in unit coordinates of the bounds.
    id gradientColors = 0, gradientLocations = 0;
    std::vector<std::pair<float, G::Color>> gradientStops;
    G::Point gradientStart{0.5f, 0.0f}, gradientEnd{0.5f, 1.0f};
    G::Rect contentsRect{0, 0, 1, 1}, contentsCenter{0, 0, 1, 1};
    int gravity = kGravityResize;
    bool magnifyNearest = false;
    id delegate = 0;                 // not retained
    id superlayer = 0;               // not retained
    id mask = 0;                     // retained: its alpha says how much of this layer and its sublayers shows
    uint32_t edgeAntialiasingMask = 15;
    std::unique_ptr<ShapeData> shape;   // CAShapeLayer only
    std::vector<id> sublayers;       // retained
    G::ImagePtr backing;             // result of -display
    id name = 0;                     // retained
    std::function<G::ImagePtr()> externalContents;   // CAEAGLLayer etc.: provides the current image
    // The host shows this layer itself (GPU-presented CAEAGLLayer): the compositor
    // leaves its area transparent so the host layer underneath shows through.
    bool hostPresented = false;
    bool everOnScreen = false;
    uint32_t pendingOffscreen = 0;
};

struct ViewData : ObjC::HostObject {
    id layer = 0;                    // retained
    id superview = 0;                // not retained
    std::vector<id> subviews;        // retained
    id viewController = 0;           // not retained: VC whose view this is
    id backgroundColor = 0;          // retained UIColor
    int32_t tag = 0;
    bool userInteraction = true, multipleTouch = false, exclusiveTouch = false, autoresizesSubviews = true, needsLayout = true;
    bool clearsContextBeforeDrawing = true;
    uint32_t autoresizingMask = 0;
    int32_t contentMode = 0;
    std::vector<id> gestureRecognizers;   // retained
    // window only
    bool isWindow = false, isKey = false, visible = false;
    float windowLevel = 0;
    id rootViewController = 0;       // retained
};

struct VCData : ObjC::HostObject {
    id view = 0;                     // retained
    id nibName = 0, nibBundle = 0, title = 0;   // retained
    id parent = 0, presented = 0, presenting = 0;   // presented: retained
    std::vector<id> children;        // retained
    bool editing = false;
    id navigationItem = 0, tabBarItem = 0, editItem = 0;     // retained
    id storyboard = 0;               // retained; set by the storyboard that loaded it
    id segueTemplates = 0;           // retained NSArray of UIStoryboardSegueTemplate, from the nib
    id externalObjects = 0;          // retained: a storyboard view nib's UpstreamPlaceholder-N objects
    bool appeared = false, wantsFullScreen = false;
    // The app sent viewWillAppear: itself to this parentless controller before its view was on
    // screen: it drives the appearance callbacks, and vcAppearance leaves the controller alone.
    bool appearanceByApp = false;
    int32_t legacyOrientation = 1;   // what rotateLegacyControllers last laid this controller out for
    bool legacyAsked = false;        // rotateLegacyControllers asked whether it accepts the launch orientation
    int32_t modalStyle = 0;
    CGSize popoverSize{320, 1100};   // contentSizeForViewInPopover / preferredContentSize; UIKit cuts it to the screen
    bool modalInPopover = false;     // a tap beside the popover doesn't close it
};

struct TextInputRequest;
struct PhotoPickerRequest;
struct DocumentPickerRequest;
struct MovieRequest;

// Per-process UIKit state.
struct UIState {
    explicit UIState(Process& p) : proc(p) {}
    Process& proc;
    // classes
    Class responder = 0, view = 0, window = 0, viewController = 0, application = 0, screen = 0, device = 0, layer = 0,
          color = 0, font = 0, image = 0, touch = 0, event = 0, label = 0, imageView = 0, control = 0, button = 0,
          displayLink = 0, nib = 0, nibDecoder = 0, proxy = 0, outletConn = 0, eventConn = 0, gesture = 0;
    id app = 0, appDelegate = 0, mainScreen = 0, currentDevice = 0;
    std::vector<id> windows;         // not retained (windows retain themselves while visible)
    id keyWindow = 0;
    // screen (points)
    float screenW = 320, screenH = 480, scale = 2;
    // Safe-area insets in portrait-framebuffer points (issue #281, mode 4). Approximation: they
    // shrink applicationFrame, the status bar and the root view; they are not safeAreaInsets.
    float safeTop = 0, safeLeft = 0, safeBottom = 0, safeRight = 0;
    // "Fill the screen" (HVM_VIRTUAL_SCREEN_HEIGHT): the screen the game would have had (naturalH)
    // and, until its drawn content goes past that height, the band of the taller screen that is
    // shown (shownY, naturalH tall). A game made only for the shorter screen is shown like it, not
    // with an empty strip; the first frame whose content reaches beyond it shows the whole screen.
    bool fillActive = false, fillConfirmed = false;
    float naturalH = 0, shownY = 0;
    bool fillCropped() const { return fillActive && !fillConfirmed; }
    float shownH() const { return fillCropped() ? naturalH : screenH; }
    bool statusBarHidden = false;
    int32_t statusBarOrientation = 1;   // UIInterfaceOrientationPortrait
    int32_t initialOrientation = 1;
    bool orientationSetByApp = false;   // the app chose one with setStatusBarOrientation:
    // Info.plist lists only landscape orientations. Such an app is never shown in portrait
    // (iOS 6+ intersects the app's list with what a view controller accepts).
    bool plistLandscapeOnly = false;
    // Info.plist MinimumOSVersion is below 3.0: the app predates automatic rotation of a
    // launch-landscape view (rotateLegacyControllers).
    bool builtForIOS2 = false;
    // beginGeneratingDeviceOrientationNotifications was called: on the next frame, post the
    // UIDeviceOrientationDidChangeNotification iOS sends once the device's orientation is known.
    bool deviceOrientationNotePending = false;
    // framebuffer
    G::Image framebuffer;
    double lastFrame = 0;
    uint64_t frames = 0;
    bool needsComposite = true;
    std::chrono::steady_clock::time_point lastComposite{};
    bool launched = false;
    // The main nib's "Visible at Launch" windows: iOS shows them after didFinishLaunching
    // returns, not while the nib loads (Osmos drew from layoutSubviews before its launch code ran).
    bool deferLaunchWindows = false;
    std::vector<id> launchWindows;
    // display links
    struct Link { id obj; id target; SEL sel; int interval; bool paused; int counter; };
    std::vector<Link> links;
    bool unlockLogged = false;   // "Unlock frame rate" said once that it overrode an interval
    // touches
    struct TouchRec { id touch; id view; uint32_t hostId; };
    std::vector<TouchRec> activeTouches;
    std::mutex inputMu;
    struct HostTouch { int phase; float x, y; uint32_t id; double time, phoneTime; };   // time: as the game sees it
    std::deque<HostTouch> pendingTouches;
    // accelerometer
    float accel[3] = {0, 0, -1};
    bool accelFromHost = false;   // until the host reports, gravity follows the interface orientation
    id firstResponder = 0;
    std::unordered_map<std::string, id> imageCache;   // imageNamed: (retained)
    id ignoringEvents = 0;
    int ignoreCount = 0;
    std::vector<id> eaglLayers;
    // on-screen keyboard (#303)
    std::function<void(const TextInputRequest&)> textInputObserver;   // guarded by inputMu
    std::function<void(const PhotoPickerRequest&)> photoPickerObserver; // guarded by inputMu
    std::function<void(const DocumentPickerRequest&)> documentPickerObserver;
    id activeDocumentPicker = 0;
    uint64_t documentRequestId = 0;
    bool documentResultDelivered = false;
    // Host video playback (HostMovie.cpp). All guarded by inputMu.
    std::function<void(const MovieRequest&)> movieObserver;
    uint64_t activeMovieId = 0;
    std::function<void(Ctx&, bool)> movieOnEnd;
    id activePhotoPicker = 0; // retained until dismissal
    uint64_t photoRequestId = 0;
    bool photoResultDelivered = false;
    uint64_t textFocusId = 0;   // bumped each time a text field becomes first responder
    uint64_t textAckSeq = 0;    // the host edit sequence number the guest has processed
};
UIState& ui(Process& p);

// ---- on-screen keyboard. A focused UITextField/UITextView publishes a TextInputRequest to the host (which shows
// a native keyboard); custom UIKeyInput responders use incremental events. submitTextInput runs on the guest's main run loop.
struct TextInputRequest {
    bool active = false;                   // false = the keyboard should be dismissed
    uint64_t focusId = 0;                  // which focus this request belongs to; events must echo it
    uint64_t ackSeq = 0;                   // last host edit (TextInputEvent::seq) the guest has processed
    std::string text, placeholder;
    int32_t keyboardType = 0, returnKeyType = 0, autocapitalization = 0, autocorrection = 0;
    bool secure = false, multiline = false;
    // Custom UIKeyInput responders own their text/caret. Send incremental
    // protocol messages rather than replacing a UIKit TextFieldData string.
    bool keyInput = false, hasText = false;
};
struct TextInputEvent {
    enum Kind { SetText, Return, Dismiss, InsertText, DeleteBackward } kind;
    std::string text;                      // SetText: full field text; InsertText: original protocol payload
    uint64_t focusId = 0;                  // from the request being answered; events for an older focus are dropped
    uint64_t seq = 0;                      // host edit counter, echoed back as TextInputRequest::ackSeq
};
void setTextInputObserver(Process& p, std::function<void(const TextInputRequest&)> observer);
void submitTextInput(Process& p, TextInputEvent ev);
void customKeyboardFocus(Ctx& x, id responder, bool active);
// Import-only document selection. Host paths are copied into the guest sandbox.
struct DocumentPickerRequest { bool active = false; uint64_t requestId = 0; std::vector<std::string> types; };
void setDocumentPickerObserver(Process& p, std::function<void(const DocumentPickerRequest&)> observer);
void submitDocumentPickerResult(Process& p, uint64_t requestId, std::string sourcePath);
bool presentDocumentPicker(Ctx& x, id controller);
void dismissDocumentPicker(Ctx& x, id controller);
void registerDocumentPicker(Process& p, ObjC::Runtime& r);

// Native photo selection; callbacks carry an epoch unique across process instances.
struct PhotoPickerRequest { bool active = false; uint64_t requestId = 0; };
void setPhotoPickerObserver(Process& p, std::function<void(const PhotoPickerRequest&)> observer);
void submitPhotoPickerResult(Process& p, uint64_t requestId, std::vector<uint8_t> imageData);
bool presentPhotoPicker(Ctx& x, id controller);
void dismissPhotoPicker(Ctx& x, id controller);
void registerPhotoPicker(Process& p, ObjC::Runtime& r);
// Video. The runtime decodes no video itself: a movie the guest plays (MPMoviePlayerController,
// or an AVPlayer on a video file) is handed to the host, which shows it over the game and says
// when it ended. With no host observer, or a file the host cannot see, the caller keeps its old
// behaviour (the movie "finishes" at once).
struct MovieRequest { bool active = false; uint64_t requestId = 0; std::string hostPath; };
void setMovieObserver(Process& p, std::function<void(const MovieRequest&)> observer);
// The host finished (or could not play, or the player skipped) the movie it was given.
void movieFinished(Process& p, uint64_t requestId);
// Asks the host to play a file. Returns the request id, or 0 if the host cannot play it. onEnd
// runs exactly once, on the guest's main thread, however the movie ends: with true when the host
// reports the end, with false when the guest stopped it or another movie replaced it. Whatever
// the caller keeps alive for the movie is released there.
uint64_t startHostMovie(Ctx& x, const std::string& hostPath, std::function<void(Ctx&, bool finished)> onEnd);
// The guest stopped the movie itself: the host removes it, and onEnd(false) runs before this returns.
void stopHostMovie(Ctx& x, uint64_t requestId);
// Whether a guest file URL names a video file the host could play; fills its host path.
bool hostMovieFile(Ctx& x, id url, std::string& hostPath);

inline UIState& ui(Ctx& x) { return ui(x.proc); }

// ---- layers (QuartzCore.cpp)
LayerData& layerData(Ctx& x, id layer);
id newLayer(Ctx& x, Class cls = 0);                           // +1
void layerAddSublayer(Ctx& x, id parent, id child, long index = -1);
void layerRemoveFromSuperlayer(Ctx& x, id layer);
G::Rect layerFrame(const LayerData& l);
void layerSetFrame(Ctx& x, id layer, const G::Rect& f);
// layer-space → superlayer-space transform
G::Affine layerToSuper(const LayerData& l);
void setNeedsComposite(Ctx& x);
// Draw everything; returns true if the framebuffer changed.
bool compositeFrame(Ctx& x);
void runFrame(Ctx& x, double now);                              // display links + layout + display + composite + present

// ---- views (UIView.cpp)
ViewData& viewData(Ctx& x, id view);
id viewLayer(Ctx& x, id view);
void setViewFrame(Ctx& x, id view, const G::Rect& f);   // -[UIView setFrame:], which resizes what is in the view too
bool layerOnScreen(Ctx& x, id layer);   // in a visible window, not hidden or transparent
id viewWindow(Ctx& x, id view);
G::Affine viewToWindow(Ctx& x, id view);                         // view bounds space → window space
G::Point convertPoint(Ctx& x, G::Point p, id from, id to);       // nil = window (or screen for windows)
id hitTest(Ctx& x, id view, G::Point p, id event);
void layoutIfNeeded(Ctx& x, id view);
void layoutPass(Ctx& x);                                         // all windows
void viewDidMoveToWindowRecursive(Ctx& x, id view, id window);
id viewControllerOfView(Ctx& x, id view);

// ---- colours / fonts / images (Graphics.cpp)
G::Color uiColor(Ctx& x, id color);
G::ImagePtr uiColorPattern(Ctx& x, id color);                    // colorWithPatternImage:
float uiColorPatternScale(Ctx& x, id color);
id makeUIColor(Ctx& x, G::Color c);                              // autoreleased
G::FontDesc uiFont(Ctx& x, id font);
id makeUIFont(Ctx& x, const G::FontDesc& f);                     // autoreleased
id systemFont(Ctx& x, float size, bool bold = false);
struct ImgData : ObjC::HostObject {
    G::ImagePtr image;
    float scale = 1;
    int32_t orientation = 0;
    id cgImage = 0;                  // retained, lazily created
    UIEdgeInsets caps{0, 0, 0, 0};
    bool resizable = false;
    int32_t renderingMode = 0;
    std::vector<id> frames;          // animated images (retained)
    double duration = 0;
};
ImgData* uiImage(Ctx& x, id img);
id makeUIImage(Ctx& x, G::ImagePtr img, float scale);            // autoreleased
id imageCGImage(Ctx& x, id uiimage);
G::Size imageSize(Ctx& x, id uiimage);                           // points
void drawUIImage(Ctx& x, id ctx, id uiimage, const G::Rect& r, float alpha, G::BlendMode m = G::BlendMode::Normal);
std::string textOf(Ctx& x, id str);
G::Size measureText(Ctx& x, const std::string& s, const G::FontDesc& f, float maxWidth, int maxLines, int lineBreak);
std::vector<std::string> glExtensions(Ctx& x);   // of the OpenGL ES context (OpenGLES.cpp)
bool offersPvrtc(Process& p);
G::Size drawText(Ctx& x, id ctx, const std::string& s, const G::FontDesc& f, const G::Rect& r, G::Color c, int lineBreak, int alignment, int maxLines);

// ---- events (UIApplication.cpp)
void deliverPendingInput(Ctx& x);
void runApplicationLoop(Ctx& x, double until);                  // the app's main loop: default run loop mode

// ---- message helpers
uint64_t sendRect(Ctx& x, id self, SEL s, const G::Rect& r);
uint64_t sendPoint(Ctx& x, id self, SEL s, const G::Point& p);
// Applies HVM_VIRTUAL_SCREEN_HEIGHT and HVM_SAFE_AREA (set by the player per launch from the per-app
// settings; issue #281 modes 3 and 4). Absent or invalid values leave the screen unchanged.
void applyGuestScreenEnv(Ctx& x);
G::Rect getRect(Ctx& x, id self, const char* sel);               // calls a CGRect-returning method (stret)
G::Size getSize(Ctx& x, id self, SEL s, std::initializer_list<uint32_t> args = {});
inline uint32_t fbits(float f) { uint32_t b; std::memcpy(&b, &f, 4); return b; }
inline float bitsf(uint32_t b) { float f; std::memcpy(&f, &b, 4); return f; }
bool sendBool(Ctx& x, id self, const char* sel, std::initializer_list<uint32_t> args = {});

void registerQuartzCore(Process& p, ObjC::Runtime& r);
void registerUIGraphics(Process& p, ObjC::Runtime& r);
// NSCoder's geometry decoders (decodeCGRectForKey: and the rest) on another coder class. UINibDecoder
// has its own, as UIKit's does, so an app's NSCoder category that replaces them (iPhoto parses a
// string) cannot change how nibs load.
void addCoderGeometry(ObjC::ClassBuilder& b);
void registerUIView(Process& p, ObjC::Runtime& r);
void registerUIControls(Process& p, ObjC::Runtime& r);
void registerUIApplication(Process& p, ObjC::Runtime& r);
void registerNib(Process& p, ObjC::Runtime& r);
void registerGestures(Process& p, ObjC::Runtime& r);
void registerPlatformStubs(Process& p, ObjC::Runtime& r);
void registerAVWriter(Process& p, ObjC::Runtime& r);
void registerOpenGLES(Process& p, ObjC::Runtime& r);
void registerUIWidgets(Process& p, ObjC::Runtime& r);
void registerPopover(Process& p, ObjC::Runtime& r);
void popoverSizeChanged(Ctx& x, id controller);   // what is shown in a popover asks for another size now, or another page took its place
uint32_t popoverWithPicker(Ctx& x, id picker);    // the popover that a photo picker is in now, by the time it was opened; 0: none
void popoverPhotoChosen(Ctx& x, uint32_t showing);   // the player is done with that one, unless the game has closed it already
// The view that shows a bar button item (0: it is in no bar) and the item's place in it.
id barItemView(Ctx& x, id item, G::Rect& place);
void registerGameKit(Process& p, ObjC::Runtime& r);
void registerMiscFrameworks(Process& p, ObjC::Runtime& r);
void registerGLKit(Process& p, ObjC::Runtime& r);
void registerLegacySdks(Process& p, ObjC::Runtime& r);
void applyLegacySdkOverrides(Process& p, ObjC::Runtime& r);

// NIB loading (Nib.cpp): returns the top-level objects (autoreleased array) or 0.
id loadNib(Ctx& x, const std::string& name, id bundle, id owner, id externalObjects);
// iOS settles the interface orientation after launch, not when setRootViewController:
// is called. Unless the app picked one itself, switch to the app's own (Info.plist)
// orientation once the key window's root view controller accepts it.
// `rotation` is true for +attemptRotationToDeviceOrientation, which (unlike the
// one-time settle after launch) respects a controller's shouldAutorotate == NO.
void reevaluateRootOrientation(Ctx& x, const char* cause, bool rotation = false);
// iOS 3-5 apps without a rootViewController: the controller whose view is a window's first
// subview rotates (with willRotate/didRotate callbacks) to the interface orientation.
// refusedOnly: turn only a controller that refuses the orientation the app is in (a window being shown).
enum class LegacyTurn { Any, RefusedOnly, Launch };   // `RefusedOnly`: only controllers that don't accept the orientation there is
void rotateLegacyControllers(Ctx& x, const char* cause, LegacyTurn which = LegacyTurn::Any);
// What UIAccelerometer reports: the host's reading, or until there is one, gravity for a
// device held upright in the current interface orientation.
std::array<double, 3> restingGravity(const UIState& u);
int32_t orientationFromString(const std::string& name);   // Info.plist name -> UIInterfaceOrientation
bool nibExists(Ctx& x, const std::string& name);
// "<name>.storyboardc/" for a UIStoryboard (where its controllers' view nibs live), or "".
std::string storyboardNibDir(Ctx& x, id storyboard);

} // namespace Hydrogen::Runtime::UIKit
