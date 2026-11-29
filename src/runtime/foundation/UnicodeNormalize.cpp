// HydrogenVM — Unicode normalization through the host's Unicode engine, as NSString's other
// Unicode work does: CoreFoundation on Apple hosts, ICU on Linux and Android (libicu, API 31+).
#include "runtime/foundation/UnicodeNormalize.hpp"

#include <algorithm>
#include <cstdint>
#if defined(__APPLE__)
#include <CoreFoundation/CoreFoundation.h>
#else
#include <unicode/unorm2.h>
#endif

namespace Hydrogen::Runtime::Foundation {

std::u16string unicodeNormalize(const std::u16string& text, NormalizationForm form) {
    if (std::all_of(text.begin(), text.end(), [](char16_t c) { return c < 0x80; })) return text;   // ASCII is every form
    if (text.size() > size_t(INT32_MAX / 4)) return text;
#if defined(__APPLE__)
    CFMutableStringRef value = ::CFStringCreateMutable(kCFAllocatorDefault, 0);
    if (!value) return text;
    ::CFStringAppendCharacters(value, reinterpret_cast<const UniChar*>(text.data()), CFIndex(text.size()));
    ::CFStringNormalize(value, CFStringNormalizationForm(form));   // the same numbering
    const CFIndex length = ::CFStringGetLength(value);
    std::u16string out(size_t(length), u'\0');
    ::CFStringGetCharacters(value, CFRangeMake(0, length), reinterpret_cast<UniChar*>(out.data()));
    ::CFRelease(value);
    return out;
#else
    UErrorCode error = U_ZERO_ERROR;
    const UNormalizer2* normalizer = nullptr;
    switch (form) {
        case NormalizationForm::D: normalizer = unorm2_getNFDInstance(&error); break;
        case NormalizationForm::KD: normalizer = unorm2_getNFKDInstance(&error); break;
        case NormalizationForm::C: normalizer = unorm2_getNFCInstance(&error); break;
        case NormalizationForm::KC: normalizer = unorm2_getNFKCInstance(&error); break;
    }
    if (U_FAILURE(error) || !normalizer) return text;
    const auto* source = reinterpret_cast<const UChar*>(text.data());
    const int32_t sourceLength = int32_t(text.size());
    // Compatibility forms can grow a lot (one ligature becomes 18 letters): ask ICU for the size.
    std::u16string out(text.size() * 3 + 16, u'\0');
    int32_t length = unorm2_normalize(normalizer, source, sourceLength, reinterpret_cast<UChar*>(out.data()), int32_t(out.size()), &error);
    if (error == U_BUFFER_OVERFLOW_ERROR) {
        error = U_ZERO_ERROR;
        out.assign(size_t(length), u'\0');
        length = unorm2_normalize(normalizer, source, sourceLength, reinterpret_cast<UChar*>(out.data()), length, &error);
    }
    if (U_FAILURE(error)) return text;
    out.resize(size_t(length));
    return out;
#endif
}

} // namespace Hydrogen::Runtime::Foundation
