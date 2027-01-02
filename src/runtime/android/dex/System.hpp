// "Boot into Android": the native methods under Android's own framework (android.app, android.view, android.widget ...),
// which then runs instead of HydrogenVM's. Resources are read, events kept and pictures shown here; the rest of the layer
// below the framework is Java (tools/android_system).
#pragma once
#include "runtime/android/dex/Machine.hpp"
#include "runtime/audio/Audio.hpp"

namespace Hydrogen::Runtime::Android {
struct ResDevice;
}

namespace Hydrogen::Runtime::Android::Dex {

class SystemNatives {
public:
    struct Host {
        std::string framework;                                          // the folder with Android's own resources
        std::function<ResDevice()> device;
        std::function<void(int level, const std::string& tag, const std::string& text)> log;
        std::function<void(uint32_t bitmap)> show;
        std::function<bool()> openGl;                                                     // Phone.openGl
        std::function<int()> version;                                                     // Phone.version
        std::function<void(bool portrait)> turn;
        std::function<void()> exit;
        std::function<void(const std::string& folder, const std::string& intent)> open;   // another app, in a program of its own
        std::function<std::string(const std::string& guestPath)> path;                     // where a file really is
        std::function<void(const std::string& what)> missing;
        std::function<int()> battery;                                                      // Phone.battery
        Audio::Mixer* mixer = nullptr;                                                     // what MediaPlayer plays on
        std::function<void(const std::string& folder)> load;                               // the classes of another app
        std::function<void(int32_t width, int32_t height)> fix;                            // Phone.fix
        std::function<bool()> hasMotor;                                                    // Phone.hasMotor, buzz and online
        std::function<void(std::vector<uint32_t> pattern, int from)> buzz;
        std::function<bool()> online;
    };
    explicit SystemNatives(Host host);
    ~SystemNatives();
    std::optional<Value> invoke(Machine& machine, std::u16string_view owner, std::u16string_view name, std::u16string_view signature,
                                bool isStatic, std::span<const Value> args);
    std::vector<uint8_t> asset(int32_t number);   // all of what an AssetManager has open

    struct State;
private:
    std::unique_ptr<State> state_;
};

} // namespace Hydrogen::Runtime::Android::Dex
