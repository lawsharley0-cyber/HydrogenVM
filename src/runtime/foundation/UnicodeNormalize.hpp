// HydrogenVM — Unicode normalization (UAX #15) for NSString and CFString:
// -precomposedStringWithCanonicalMapping and friends, and CFStringNormalize.
#pragma once
#include <string>

namespace Hydrogen::Runtime::Foundation {

// The numbering is CFStringNormalizationForm's: D 0, KD 1, C 2, KC 3.
enum class NormalizationForm { D = 0, KD = 1, C = 2, KC = 3 };

// UTF-16 in, UTF-16 out, through the host's Unicode engine (UnicodeNormalize.cpp). On a host
// error the text comes back unchanged.
std::u16string unicodeNormalize(const std::u16string& text, NormalizationForm form);

} // namespace Hydrogen::Runtime::Foundation
