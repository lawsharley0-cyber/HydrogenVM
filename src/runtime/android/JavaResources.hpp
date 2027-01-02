// A game's resources for the host's Java classes: Resources, themes, attributes, layouts.
#pragma once
#include "runtime/android/Jni.hpp"
#include "runtime/android/Resources.hpp"
#include <memory>

namespace Hydrogen::Runtime::Android {

// What a theme says about each attribute.
using ThemeValues = std::unordered_map<uint32_t, ResValue>;

class GameResources {
public:
    explicit GameResources(Process& process);
    const ResourceTable& table();                          // for the screen as it is now
    std::optional<std::vector<uint8_t>> file(const std::string& path) const;   // "res/layout/main.xml"
    std::shared_ptr<const std::vector<XmlEvent>> xml(const std::string& path);
    uint32_t themeOf(const std::string& activity) const;   // what the manifest gives it, or the application
    void apply(ThemeValues& theme, uint32_t style, bool force);
    // Attributes and references followed to the end. Null if there's nothing.
    ResValue resolve(const ThemeValues* theme, ResValue value);
    float density() const { return 2; }

private:
    Process& process_;
    std::string bundle_;
    std::unique_ptr<ResourceTable> table_;
    uint32_t applicationTheme_ = 0;
    std::unordered_map<std::string, uint32_t> activityThemes_;
    std::mutex mutex_;
    std::unordered_map<std::string, std::shared_ptr<const std::vector<XmlEvent>>> files_;
};

jobject newXmlParser(Jni& j, std::shared_ptr<const std::vector<XmlEvent>> events, size_t at = 0);
// The attributes of the tag that an AttributeSet object stands at, or nullptr.
const XmlEvent* attributesAt(Jni& j, jobject set);
jobject themeOf(Jni& j, Ctx& x, jobject context);
std::shared_ptr<ThemeValues> themeValues(Jni& j, jobject theme);
// The text of a value, as Android writes a number or a colour that is asked for as one.
std::string textOf(const ResValue& value, float density);
jobject colorList(Jni& j, Ctx& x, const ResValue& value, const ThemeValues* theme = nullptr);      // a ColorStateList; 0 if it isn't a colour or a selector of them
jobject drawableFrom(Jni& j, Ctx& x, const ResValue& value);   // 0 if it isn't one

void registerJavaResources(Jni& j);
void registerJavaViews(Jni& j);

} // namespace Hydrogen::Runtime::Android
