// java.util.regex.Pattern, java.util.regex.Matcher, and java.util.Locale for Dalvik execution.
#pragma once
#include "runtime/android/dex/CoreLang.hpp"
#include "runtime/android/dex/Heap.hpp"

#include <map>
#include <functional>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Hydrogen::Runtime::Android::Dex {

struct RegexGroup {
    bool matched = false;
    size_t start = 0;
    size_t end = 0;
};

struct HostRegexPattern {
    virtual ~HostRegexPattern() = default;
    virtual int32_t groupCount() const = 0;
    virtual bool matches(std::u16string_view input, std::vector<RegexGroup>& groups) const = 0;
    virtual bool find(std::u16string_view input, size_t startPos, std::vector<RegexGroup>& groups) const = 0;
    virtual std::u16string replace(std::u16string_view input, std::u16string_view replacement,
                                   bool firstOnly) const = 0;
};

// Implemented via ICU uregex on Linux and Foundation NSRegularExpression on Apple.
std::shared_ptr<const HostRegexPattern> compileHostRegex(std::u16string_view pattern, int32_t javaFlags);

class CoreRegex {
public:
    static bool hasClass(std::u16string_view descriptor);
    // What Locale.getDefault() answers. Set before the first class runs.
    // Locale.GERMANY and the like, one object each.
    std::optional<uint32_t> namedLocale(Heap& heap, std::u16string_view name);
    void setDefaultLocale(std::u16string language, std::u16string country) {
        phoneLocale_ = {std::move(language), std::move(country), u""};
    }

    std::optional<Value> invoke(Heap& heap, CoreLang& lang, std::u16string_view owner,
                                std::u16string_view name, std::u16string_view signature,
                                bool isStatic, std::span<const Value> args);

    static std::vector<std::u16string> splitString(std::u16string_view input,
                                                   std::u16string_view pattern, int32_t limit);
    static std::u16string replaceRegex(std::u16string_view input, std::u16string_view pattern,
                                       std::u16string_view replacement, bool firstOnly);

private:
    struct CompiledPattern {
        std::u16string source;
        int32_t flags = 0;
        std::shared_ptr<const HostRegexPattern> impl;
    };
    struct MatcherState {
        uint32_t patternRef = 0;
        std::u16string input;
        size_t searchPos = 0;
        bool hasMatch = false;
        std::vector<RegexGroup> groups;
        size_t copied = 0;   // up to where appendReplacement took the text
        size_t from = 0, to = std::u16string::npos;   // the part that region() chose
        size_t end() const { return std::min(to, input.size()); }
        void restart() { hasMatch = false; groups.clear(); copied = 0; searchPos = from; }
    };
    struct LocaleData {
        std::u16string language;
        std::u16string country;
        std::u16string variant;
    };

    std::mutex mutex_;
    std::unordered_map<uint32_t, CompiledPattern> patterns_;
    std::unordered_map<uint32_t, MatcherState> matchers_;
    std::unordered_map<uint32_t, LocaleData> locales_;
    uint32_t defaultLocale_ = 0;
    std::map<std::u16string, uint32_t, std::less<>> named_;
    LocaleData phoneLocale_{u"en", u"US", u""};
};

} // namespace Hydrogen::Runtime::Android::Dex
