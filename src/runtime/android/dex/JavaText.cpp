#include "runtime/android/dex/JavaText.hpp"
#include "runtime/android/dex/Heap.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <iterator>
#include <limits>

namespace Hydrogen::Runtime::Android::Dex::JavaText {
namespace {

struct Row { uint16_t first, last; uint8_t kind; int32_t up, down; };
constexpr Row kTable[] = {
#include "runtime/android/dex/UnicodeTable.inc"
};

const Row* rowOf(uint32_t c) {
    const auto* at = std::upper_bound(std::begin(kTable), std::end(kTable), c, [](uint32_t value, const Row& row) { return value < row.first; });
    return at != std::begin(kTable) && c <= (at - 1)->last ? at - 1 : nullptr;
}

std::u16string plain(std::string_view text) { return {text.begin(), text.end()}; }

// `text` is what %.*e wrote.
std::u16string javaForm(std::string_view text) {
    std::string out(text.front() == '-' ? "-" : "");
    std::string digits;
    const size_t e = text.find('e');
    for (const char c : text.substr(0, e)) if (c >= '0' && c <= '9') digits += c;
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
    const int power = std::atoi(std::string(text.substr(e + 1)).c_str());
    if (power >= -3 && power < 7) {
        if (power < 0) out += "0." + std::string(size_t(-power - 1), '0') + digits;
        else {
            if (digits.size() < size_t(power) + 2) digits.append(size_t(power) + 2 - digits.size(), '0');
            out += digits.substr(0, size_t(power) + 1) + "." + digits.substr(size_t(power) + 1);
        }
    } else {
        out += digits.substr(0, 1) + "." + (digits.size() > 1 ? digits.substr(1) : "0") + "E" + std::to_string(power);
    }
    return plain(out);
}

template <typename T, typename Read>
std::u16string shortest(T value, int few, int most, Read read) {
    if (std::isnan(value)) return u"NaN";
    if (std::isinf(value)) return value < 0 ? u"-Infinity" : u"Infinity";
    if (value == 0) return std::signbit(value) ? u"-0.0" : u"0.0";
    char text[48];
    for (int digits = std::fpclassify(value) == FP_SUBNORMAL ? 2 : few;; ++digits) {
        std::snprintf(text, sizeof text, "%.*e", digits - 1, double(value));
        if (digits >= most || read(text) == value) return javaForm(text);
    }
}

// What %tY, %tH and the others write of a time, ms since 1970.
[[noreturn]] void fail(std::u16string_view type);
std::string date(int64_t ms, char part) {
    const int64_t second = (ms >= 0 ? ms : ms - 999) / 1000;
    const auto rest = int(ms - second * 1000);
    const std::time_t at = std::time_t(second);
    std::tm tm{};
    localtime_r(&at, &tm);
    char out[64];
    const auto number = [&](const char* spec, long long n) { std::snprintf(out, sizeof out, spec, n); return std::string(out); };
    const auto with = [&](const char* spec) { out[std::strftime(out, sizeof out, spec, &tm)] = 0; return std::string(out); };
    switch (part) {
        case 'H': return with("%H"); case 'I': return with("%I"); case 'M': return with("%M"); case 'S': return with("%S");
        case 'k': return number("%lld", tm.tm_hour); case 'l': return number("%lld", (tm.tm_hour + 11) % 12 + 1);
        case 'L': return number("%03lld", rest); case 'N': return number("%09lld", rest * 1'000'000LL);
        case 'p': return tm.tm_hour < 12 ? "am" : "pm";
        case 'z': return with("%z"); case 'Z': return with("%Z");
        case 's': return number("%lld", second); case 'Q': return number("%lld", ms);
        case 'B': return with("%B"); case 'b': case 'h': return with("%b"); case 'A': return with("%A"); case 'a': return with("%a");
        case 'Y': return number("%04lld", tm.tm_year + 1900LL); case 'C': return number("%02lld", (tm.tm_year + 1900LL) / 100); case 'y': return with("%y");
        case 'j': return with("%j"); case 'm': return with("%m"); case 'd': return with("%d"); case 'e': return number("%lld", tm.tm_mday);
        case 'R': return with("%H:%M"); case 'T': return with("%H:%M:%S"); case 'r': return with("%I:%M:%S ") + (tm.tm_hour < 12 ? "AM" : "PM");
        case 'D': return with("%m/%d/%y"); case 'F': return with("%Y-%m-%d"); case 'c': return with("%a %b %d %H:%M:%S %Z %Y");
        default: fail(u"Ljava/util/UnknownFormatConversionException;");
    }
}

[[noreturn]] void fail(std::u16string_view type) { throw JavaException{std::u16string(type)}; }

} // namespace

std::u16string fromUtf8(std::string_view text) {
    std::u16string out;
    for (size_t pos = 0; pos < text.size();) {
        const auto first = uint8_t(text[pos++]);
        uint32_t ch = first;
        unsigned count = 0;
        if ((first & 0xe0) == 0xc0) { ch &= 31; count = 1; }
        else if ((first & 0xf0) == 0xe0) { ch &= 15; count = 2; }
        else if ((first & 0xf8) == 0xf0) { ch &= 7; count = 3; }
        else if (first > 127) { out.push_back(0xfffd); continue; }
        for (unsigned n = 0; n < count; ++n) {
            if (pos == text.size() || (uint8_t(text[pos]) & 0xc0) != 0x80) { ch = 0xfffd; break; }
            ch = ch << 6 | (uint8_t(text[pos++]) & 63);
        }
        if (ch > 0x10ffff) ch = 0xfffd;
        if (ch > 0xffff) {
            ch -= 0x10000;
            out.push_back(char16_t(0xd800 + (ch >> 10)));
            ch = 0xdc00 + (ch & 1023);
        }
        out.push_back(char16_t(ch));
    }
    return out;
}

std::string toUtf8(std::u16string_view text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        uint32_t c = text[i];
        if ((c & 0xF800) == 0xD800) {   // half a pair becomes a question mark, as on Android
            if (c < 0xDC00 && i + 1 < text.size() && (text[i + 1] & 0xFC00) == 0xDC00) c = 0x10000 + ((c & 0x3FF) << 10) + (text[++i] & 0x3FF);
            else c = '?';
        }
        if (c < 0x80) out += char(c);
        else if (c < 0x800) { out += char(0xC0 | c >> 6); out += char(0x80 | (c & 63)); }
        else if (c < 0x10000) { out += char(0xE0 | c >> 12); out += char(0x80 | (c >> 6 & 63)); out += char(0x80 | (c & 63)); }
        else { out += char(0xF0 | c >> 18); out += char(0x80 | (c >> 12 & 63)); out += char(0x80 | (c >> 6 & 63)); out += char(0x80 | (c & 63)); }
    }
    return out;
}

std::u16string number(double value) { return shortest(value, 15, 17, [](const char* t) { return std::strtod(t, nullptr); }); }
std::u16string number(float value) { return shortest(value, 6, 9, [](const char* t) { return std::strtof(t, nullptr); }); }

double parse(std::u16string_view wide) {
    size_t from = 0, to = wide.size();
    while (from < to && wide[from] <= 0x20) ++from;
    while (to > from && wide[to - 1] <= 0x20) --to;
    std::string text;
    for (const char16_t c : wide.substr(from, to - from)) text += c < 0x80 ? char(c) : '?';
    const size_t sign = !text.empty() && (text[0] == '-' || text[0] == '+') ? 1 : 0;
    const std::string body = text.substr(sign);
    const double flip = sign && text[0] == '-' ? -1.0 : 1.0;
    if (body == "NaN") return std::numeric_limits<double>::quiet_NaN();
    if (body == "Infinity") return flip * std::numeric_limits<double>::infinity();
    const bool hex = body.size() > 1 && body[0] == '0' && (body[1] | 32) == 'x';
    if (body.size() > 1 && (((body.back() | 32) == 'f' || (body.back() | 32) == 'd')) && (!hex || (body.find('p') != body.npos || body.find('P') != body.npos))) text.pop_back();
    if (body.empty() || !((body[0] >= '0' && body[0] <= '9') || body[0] == '.')) fail(u"Ljava/lang/NumberFormatException;");
    char* end = nullptr;
    const double value = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size()) fail(u"Ljava/lang/NumberFormatException;");
    return value;
}

int64_t toLong(double v) { return std::isnan(v) ? 0 : v >= 0x1p63 ? INT64_MAX : v <= -0x1p63 ? INT64_MIN : int64_t(v); }
int32_t toInt(double v) { return std::isnan(v) ? 0 : v >= 0x1p31 ? INT32_MAX : v <= -0x1p31 ? INT32_MIN : int32_t(v); }

int kind(uint32_t c) {
    if (const Row* row = rowOf(c)) return row->kind;
    return c < 0x10000 || c > 0x10FFFF ? 0 : c >= 0xF0000 ? 18 : c >= 0x20000 && c < 0x32000 ? 5 : 28;   // beyond the table: ideographs, and pictures
}
uint32_t upper(uint32_t c) {
    if (c < 0x80) return c - 'a' < 26 ? c - 32 : c;
    const Row* row = rowOf(c);
    return row ? uint32_t(int32_t(c) + row->up) : c;
}
uint32_t lower(uint32_t c) {
    if (c < 0x80) return c - 'A' < 26 ? c + 32 : c;
    const Row* row = rowOf(c);
    return row ? uint32_t(int32_t(c) + row->down) : c;
}
bool isLetter(uint32_t c) { const int k = kind(c); return k >= 1 && k <= 5; }
bool isSpace(uint32_t c) { const int k = kind(c); return k >= 12 && k <= 14; }
bool isWhitespace(uint32_t c) { return (c >= 9 && c <= 13) || (c >= 0x1C && c <= 0x1F) || (isSpace(c) && c != 0xA0 && c != 0x2007 && c != 0x202F); }
int digit(uint32_t c, int radix) {
    if (radix < 2 || radix > 36) return -1;
    int value = -1;
    if (c >= 0xFF21 && c <= 0xFF5A) c -= 0xFF21 - 'A';   // the wide letters of Asian fonts
    if ((c | 32) >= 'a' && (c | 32) <= 'z') value = int(c | 32) - 'a' + 10;
    else if (const Row* row = rowOf(c); row && row->kind == 9) value = int(c - row->first) % 10;
    return value < radix ? value : -1;
}
int numericValue(uint32_t c) {
    if (const int value = digit(c, 36); value >= 0) return value;
    if (c >= 0x2160 && c <= 0x216B) return int(c - 0x215F);
    if (c >= 0x2170 && c <= 0x217B) return int(c - 0x216F);
    return -1;
}

std::u16string upper(std::u16string_view text, std::string_view language) {
    const bool dotted = language == "tr" || language == "az";
    std::u16string out;
    out.reserve(text.size());
    for (const char16_t c : text) {
        if (c == u'\u00DF') out += u"SS";
        else if (c == u'i' && dotted) out += u'\u0130';
        else out += char16_t(upper(uint32_t(c)));
    }
    return out;
}
std::u16string lower(std::u16string_view text, std::string_view language) {
    const bool dotted = language == "tr" || language == "az";
    std::u16string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        const char16_t c = text[i];
        if (c == u'\u0130') out += u'i';
        else if (c == u'I' && dotted) out += u'\u0131';
        else if (c == u'\u03A3' && i && isLetter(text[i - 1]) && (i + 1 == text.size() || !isLetter(text[i + 1]))) out += u'\u03C2';   // the sigma at a word's end
        else out += char16_t(lower(uint32_t(c)));
    }
    return out;
}

std::u16string format(std::u16string_view pattern, uint32_t count, const std::function<Argument(uint32_t)>& argument) {
    std::u16string out;
    uint32_t next = 0, last = UINT32_MAX;
    const auto isDigit = [&](size_t i) { return i < pattern.size() && pattern[i] >= u'0' && pattern[i] <= u'9'; };
    for (size_t i = 0; i < pattern.size(); ++i) {
        if (pattern[i] != u'%') { out += pattern[i]; continue; }
        ++i;
        uint32_t index = UINT32_MAX;
        size_t end = i;
        while (isDigit(end)) ++end;
        const auto numberAt = [&](size_t from, size_t to) {
            uint64_t n = 0;
            for (size_t k = from; k < to; ++k) n = std::min<uint64_t>(n * 10 + (pattern[k] - u'0'), 100'000);
            return uint32_t(n);
        };
        if (end > i && end < pattern.size() && pattern[end] == u'$') { index = numberAt(i, end) - 1; i = end + 1; }
        bool left = false, plus = false, space = false, zero = false, comma = false, bracket = false, other = false;
        for (bool more = true; more && i < pattern.size();) {
            switch (pattern[i]) {
                case u'-': left = true; break;
                case u'+': plus = true; break;
                case u' ': space = true; break;
                case u'0': zero = true; break;
                case u',': comma = true; break;
                case u'(': bracket = true; break;
                case u'#': other = true; break;
                case u'<': if (last == UINT32_MAX) fail(u"Ljava/util/MissingFormatArgumentException;"); index = last; break;
                default: more = false;
            }
            if (more) ++i;
        }
        int width = -1, precision = -1;
        for (end = i; isDigit(end);) ++end;
        if (end > i) { width = int(numberAt(i, end)); i = end; }
        if (i < pattern.size() && pattern[i] == u'.') {
            for (end = ++i; isDigit(end);) ++end;
            if (end == i) fail(u"Ljava/util/UnknownFormatConversionException;");
            precision = int(numberAt(i, end));
            i = end;
        }
        if (i >= pattern.size()) fail(u"Ljava/util/UnknownFormatConversionException;");
        if ((left || zero) && width < 0) fail(u"Ljava/util/MissingFormatWidthException;");
        if ((left && zero) || (plus && space)) fail(u"Ljava/util/IllegalFormatFlagsException;");
        const char16_t letter = pattern[i];
        const auto pad = [&](std::u16string text) {
            if (width > 0 && text.size() < size_t(width)) text.insert(left ? text.size() : 0, size_t(width) - text.size(), u' ');
            out += text;
        };
        if (letter == u'%') { pad(u"%"); continue; }
        if (letter == u'n') { out += u'\n'; continue; }
        const bool capitals = letter == u'S' || letter == u'B' || letter == u'H' || letter == u'C' || letter == u'X' || letter == u'E' || letter == u'G' || letter == u'A' || letter == u'T';
        const char16_t conversion = capitals ? char16_t(letter + 32) : letter;
        if (std::u16string_view(u"sbhcdoxfegat").find(conversion) == std::u16string_view::npos) fail(u"Ljava/util/UnknownFormatConversionException;");
        if (index == UINT32_MAX) index = next++;
        if (index >= count) fail(u"Ljava/util/MissingFormatArgumentException;");
        last = index;
        const Argument value = argument(index);
        using Kind = Argument::Kind;
        const auto finish = [&](std::u16string text) { pad(capitals ? upper(text) : std::move(text)); };
        const auto cut = [&](std::u16string text) { if (precision >= 0 && text.size() > size_t(precision)) text.resize(size_t(precision)); finish(std::move(text)); };
        if (conversion == u'b') { cut(value.kind == Kind::Null || (value.kind == Kind::Bool && !(value.bits & 1)) ? u"false" : u"true"); continue; }
        if (value.kind == Kind::Null) { cut(u"null"); continue; }
        if (conversion == u's') { cut(value.text()); continue; }
        if (conversion == u'h') { char hex[16]; std::snprintf(hex, sizeof hex, "%x", unsigned(value.hash())); cut(plain(hex)); continue; }
        if (conversion == u'c') {
            uint32_t c = uint32_t(value.bits);
            if (value.kind != Kind::Char && value.kind != Kind::Int && value.kind != Kind::Short && value.kind != Kind::Byte) fail(u"Ljava/util/IllegalFormatConversionException;");
            if (c > 0x10FFFF) fail(u"Ljava/util/IllegalFormatCodePointException;");
            finish(c < 0x10000 ? std::u16string(1, char16_t(c)) : std::u16string{char16_t(0xD7C0 + (c >> 10)), char16_t(0xDC00 | (c & 0x3FF))});
            continue;
        }
        if (conversion == u't') {
            const auto time = value.millis ? value.millis() : std::nullopt;
            if (!time || ++i >= pattern.size()) fail(u"Ljava/util/IllegalFormatConversionException;");
            finish(plain(date(*time, char(pattern[i]))));
            continue;
        }
        const bool whole = value.kind == Kind::Int || value.kind == Kind::Long || value.kind == Kind::Short || value.kind == Kind::Byte;
        bool negative = false;
        std::string digits;       // without the sign
        bool finite = true;
        if (conversion == u'd' || conversion == u'x' || conversion == u'o') {
            if (value.kind == Kind::Other) {   // a BigInteger
                digits = toUtf8(value.text());
                if (digits.find_first_not_of("-0123456789") != digits.npos || conversion != u'd') fail(u"Ljava/util/IllegalFormatConversionException;");
                if (digits.starts_with('-')) { negative = true; digits.erase(0, 1); }
            } else {
                if (!whole) fail(u"Ljava/util/IllegalFormatConversionException;");
                if (precision >= 0) fail(u"Ljava/util/IllegalFormatPrecisionException;");
                const int64_t n = value.kind == Kind::Long ? int64_t(value.bits) : int64_t(int32_t(uint32_t(value.bits)));
                char text[32];
                if (conversion == u'd') {
                    negative = n < 0;
                    std::snprintf(text, sizeof text, "%llu", negative ? 0ull - static_cast<unsigned long long>(n) : static_cast<unsigned long long>(n));
                } else {
                    const uint64_t bits = value.kind == Kind::Long ? uint64_t(n) : value.kind == Kind::Int ? uint32_t(n) : value.kind == Kind::Short ? uint16_t(n) : uint8_t(n);
                    std::snprintf(text, sizeof text, conversion == u'x' ? (other ? "0x%llx" : "%llx") : (other ? "0%llo" : "%llo"), static_cast<unsigned long long>(bits));
                }
                digits = text;
            }
        } else {
            double n;
            if (value.kind == Kind::Double) n = std::bit_cast<double>(value.bits);
            else if (value.kind == Kind::Float) n = double(std::bit_cast<float>(uint32_t(value.bits)));
            else if (value.kind == Kind::Other) n = parse(value.text());   // a BigDecimal
            else fail(u"Ljava/util/IllegalFormatConversionException;");
            finite = std::isfinite(n);
            if (!finite) {
                negative = n < 0;
                digits = std::isnan(n) ? "NaN" : "Infinity";
            } else {
                negative = std::signbit(n);
                if (precision < 0) precision = 6;
                char as = char(conversion);
                if (as == 'g') {   // in Java this chooses by size alone and keeps its zeros
                    if (precision == 0) precision = 1;
                    const double size = std::fabs(n);
                    const double rounded = size ? std::strtod([&] { char t[64]; std::snprintf(t, sizeof t, "%.*e", std::min(precision, 50) - 1, size); return std::string(t); }().c_str(), nullptr) : 0;
                    if (!size || (rounded >= 1e-4 && rounded < std::pow(10.0, precision))) {
                        as = 'f';
                        precision = size ? std::max(0, precision - 1 - int(std::floor(std::log10(rounded)))) : precision - 1;
                    } else { as = 'e'; --precision; }
                }
                const char spec[] = {'%', other ? '#' : '.', other ? '.' : '*', other ? '*' : as, other ? as : '\0', '\0'};
                const int length = std::snprintf(nullptr, 0, spec, precision, std::fabs(n));
                digits.resize(size_t(length) + 1);
                std::snprintf(digits.data(), digits.size(), spec, precision, std::fabs(n));
                digits.resize(size_t(length));
            }
        }
        if (comma && finite) {
            const size_t point = std::min(digits.find('.'), digits.size());
            for (size_t at = point; at > 3; at -= 3) digits.insert(at - 3, ",");
        }
        std::string front = negative ? (bracket ? "(" : "-") : plus ? "+" : space ? " " : "";
        const std::string back = negative && bracket ? ")" : "";
        if (zero && finite && front.size() + digits.size() + back.size() < size_t(width)) {
            const size_t at = digits.starts_with("0x") ? 2 : 0;
            digits.insert(at, size_t(width) - front.size() - digits.size() - back.size(), '0');
        }
        finish(plain(front + digits + back));
    }
    return out;
}

} // namespace Hydrogen::Runtime::Android::Dex::JavaText
