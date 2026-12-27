// HydrogenVM — HostGL platform on OpenGLES.framework.
//
// Each guest EAGLContext gets a host EAGLContext of the same API in a shared
// EAGLSharegroup. The guest's drawable renderbuffer gets its storage from a host
// CAEAGLLayer sized in pixels, and presentRenderbuffer: is the real one: Core
// Animation shows the frame with no copy. The shell places that layer under the
// software-composited UIKit overlay (which leaves a transparent hole over it).
//
// OpenGL ES is deprecated on iOS but still present; if it ever disappears,
// makeEaglPlatform returns null and the software rasterizer is used.
#import "HostGLEAGL.h"
#import "HVMEngine.h"
#import <OpenGLES/EAGL.h>
#import <OpenGLES/EAGLDrawable.h>
#import <OpenGLES/ES2/gl.h>
#import <QuartzCore/QuartzCore.h>
#import <UIKit/UIKit.h>
#include <dlfcn.h>
#include <mutex>
#include <unordered_map>

NSString *const HVMGLLayerUnitTransformKey = @"hvmUnitTransform";
NSNotificationName const HVMGLLayerGeometryDidChangeNotification = @"HVMGLLayerGeometryDidChange";

namespace Hydrogen::App {
namespace {

namespace HG = Hydrogen::Runtime::HostGL;

// The whole game runs inside of one autorelease pool that is only emptied when it ends (HVMEngine.mm). What Apple's driver hands
// over with each context, drawable and frame would pile up in there, so every call has a pool of its own.
class EaglPlatform final : public HG::Platform {
public:
    explicit EaglPlatform(std::function<void(CALayer*)> onLayer) : onLayer_(std::move(onLayer)) {}

    bool init() {
        lib_ = dlopen("/System/Library/Frameworks/OpenGLES.framework/OpenGLES", RTLD_LAZY | RTLD_LOCAL);
        if (!lib_) return false;
        // Make sure contexts can actually be created on this OS.
        EAGLContext *probe = [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES2];
        return probe != nil;
    }

    const char *name() const override { return "OpenGLES.framework"; }

    void *createContext(int api, void *share, bool &desktop) override { @autoreleasepool {
        desktop = false;
        const EAGLRenderingAPI a = api == 1 ? kEAGLRenderingAPIOpenGLES1
                                 : api == 3 ? kEAGLRenderingAPIOpenGLES3 : kEAGLRenderingAPIOpenGLES2;
        EAGLContext *shareCtx = share ? (__bridge EAGLContext *)share : nil;
        EAGLContext *c = shareCtx ? [[EAGLContext alloc] initWithAPI:a sharegroup:shareCtx.sharegroup]
                                  : [[EAGLContext alloc] initWithAPI:a];
        if (!c && api == 3) c = shareCtx ? [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES2 sharegroup:shareCtx.sharegroup]
                                         : [[EAGLContext alloc] initWithAPI:kEAGLRenderingAPIOpenGLES2];
        if (!c) return nullptr;
        return (__bridge_retained void *)c;
    } }

    void destroyContext(void *ctx) override { @autoreleasepool {
        if (!ctx) return;
        EAGLContext *c = (__bridge_transfer EAGLContext *)ctx;
        if ([EAGLContext currentContext] == c) [EAGLContext setCurrentContext:nil];
        (void)c;
    } }

    bool makeCurrent(void *ctx) override { @autoreleasepool {
        return [EAGLContext setCurrentContext:ctx ? (__bridge EAGLContext *)ctx : nil];
    } }

    void *proc(void *, const char *name) override { return lib_ ? dlsym(lib_, name) : nullptr; }

    bool drawableStorage(void *ctx, uint32_t layerKey, int width, int height, bool &handled) override { @autoreleasepool {
        handled = true;
        EAGLContext *c = (__bridge EAGLContext *)ctx;
        // This runs on the game's GL thread. Every renderbufferStorage:fromDrawable: call sits in an
        // explicit CATransaction: in an implicit one off the main thread, Core Animation warns that
        // the call may be unsafe (the phone log showed it on every resize).
        if (!layerKey) {
            [CATransaction begin];
            BOOL ok = [c renderbufferStorage:GL_RENDERBUFFER fromDrawable:nil];
            [CATransaction commit];
            return ok;
        }
        CAEAGLLayer *layer = nil;
        bool created = false;
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = layers_.find(layerKey);
            if (it != layers_.end()) layer = (__bridge CAEAGLLayer *)it->second;
        }
        if (!layer) {
            layer = [CAEAGLLayer layer];
            layer.opaque = YES;
            layer.drawableProperties = @{kEAGLDrawablePropertyRetainedBacking: @NO,
                                         kEAGLDrawablePropertyColorFormat: kEAGLColorFormatRGBA8};
            std::lock_guard<std::mutex> lk(mu_);
            layers_[layerKey] = (__bridge_retained void *)layer;
            created = true;
        }
        // The drawable is sized in pixels: bounds in pixels at scale 1. The shell
        // scales the layer to the viewport with a transform.
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        layer.contentsScale = 1;
        layer.bounds = CGRectMake(0, 0, width, height);
        BOOL ok = [c renderbufferStorage:GL_RENDERBUFFER fromDrawable:layer];
        if (!ok && !created) {
            // Re-storing a layer that already backs a renderbuffer (a resize on rotation, or
            // the game recreating its renderbuffer) fails on Apple's driver: Temple Run, Tiny
            // Wings and PvZ then drew into a framebuffer with no colour storage. Detach and
            // retry; failing that, give this renderbuffer a fresh layer (the shell shows the
            // new one through onLayer_).
            [c renderbufferStorage:GL_RENDERBUFFER fromDrawable:nil];
            ok = [c renderbufferStorage:GL_RENDERBUFFER fromDrawable:layer];
            if (!ok) {
                CAEAGLLayer *fresh = [CAEAGLLayer layer];
                fresh.opaque = YES;
                fresh.drawableProperties = layer.drawableProperties;
                fresh.contentsScale = 1;
                fresh.bounds = CGRectMake(0, 0, width, height);
                // The new layer sits where the old one did until the emulator says otherwise;
                // without its placement the shell would show a landscape game unrotated.
                if (id placement = [layer valueForKey:HVMGLLayerUnitTransformKey]) [fresh setValue:placement forKey:HVMGLLayerUnitTransformKey];
                ok = [c renderbufferStorage:GL_RENDERBUFFER fromDrawable:fresh];
                if (ok) {
                    std::lock_guard<std::mutex> lk(mu_);
                    void *old = layers_[layerKey];
                    layers_[layerKey] = (__bridge_retained void *)fresh;
                    if (old) CFRelease(old);
                    layer = fresh;
                    created = true;
                }
            }
            while (glGetError() != GL_NO_ERROR) {}   // the failed attempts' errors are not the game's
        }
        [CATransaction commit];
        [CATransaction flush];
        if (created || ok) {
            auto notify = onLayer_;
            CALayer *shown = layer;
            dispatch_async(dispatch_get_main_queue(), ^{ if (notify) notify(shown); });
        }
        return ok;
    } }

    bool presentDirect(void *ctx, uint32_t) override { @autoreleasepool {
        EAGLContext *c = (__bridge EAGLContext *)ctx;
        const BOOL ok = [c presentRenderbuffer:GL_RENDERBUFFER];
        // The guest thread has no run loop, so its implicit Core Animation
        // transaction (which carries the new layer contents) is never committed
        // on its own: commit it now or the layer stays blank.
        [CATransaction flush];
        return ok;
    } }

    void layerGeometry(uint32_t layerKey, const float unit[6]) override {
        CAEAGLLayer *layer = nil;
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = layers_.find(layerKey);
            if (it != layers_.end()) layer = (__bridge CAEAGLLayer *)it->second;
        }
        if (!layer) return;
        const CGAffineTransform t = CGAffineTransformMake(unit[0], unit[1], unit[2], unit[3], unit[4], unit[5]);
        dispatch_async(dispatch_get_main_queue(), ^{
            [layer setValue:[NSValue valueWithCGAffineTransform:t] forKey:HVMGLLayerUnitTransformKey];
            [[NSNotificationCenter defaultCenter] postNotificationName:HVMGLLayerGeometryDidChangeNotification object:layer];
        });
    }

    void releaseLayer(uint32_t layerKey) override { @autoreleasepool {
        void *gone = nullptr;
        {
            std::lock_guard<std::mutex> lk(mu_);
            auto it = layers_.find(layerKey);
            if (it == layers_.end()) return;
            gone = it->second;
            layers_.erase(it);
        }
        CAEAGLLayer *layer = (__bridge_transfer CAEAGLLayer *)gone;
        auto notify = onLayer_;
        dispatch_async(dispatch_get_main_queue(), ^{
            [layer removeFromSuperlayer];
            if (notify) notify(nil);
        });
    } }

    ~EaglPlatform() override {
        std::lock_guard<std::mutex> lk(mu_);
        for (auto &[k, v] : layers_) {
            CAEAGLLayer *layer = (__bridge_transfer CAEAGLLayer *)v;
            dispatch_async(dispatch_get_main_queue(), ^{ [layer removeFromSuperlayer]; });
        }
        layers_.clear();
    }

private:
    void *lib_ = nullptr;
    std::function<void(CALayer *)> onLayer_;
    std::mutex mu_;
    std::unordered_map<uint32_t, void *> layers_;   // guest CAEAGLLayer -> retained host CAEAGLLayer
};

} // namespace

std::shared_ptr<HG::Platform> makeEaglPlatform(std::function<void(CALayer *)> onLayer) {
    auto p = std::make_shared<EaglPlatform>(std::move(onLayer));
    if (!p->init()) return nullptr;
    return p;
}

} // namespace Hydrogen::App
