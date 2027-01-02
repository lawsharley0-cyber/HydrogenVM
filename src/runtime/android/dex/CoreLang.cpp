#include "runtime/android/dex/CoreLang.hpp"
#include "runtime/android/dex/JavaText.hpp"
#include "runtime/android/dex/TextCodec.hpp"
#include "runtime/android/dex/DexFile.hpp"
#include "runtime/GuestClock.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <thread>
#include <vector>

namespace Hydrogen::Runtime::Android::Dex {
namespace {
// Character.getDirectionality, from the character's kind and the blocks of the scripts that are written from the right.
int32_t directionality(uint32_t c, int kind) {
    if (kind == 0) return -1;
    if (c >= 0x202A && c <= 0x202E) { static constexpr int8_t kMarks[] = {14, 16, 18, 15, 17}; return kMarks[c - 0x202A]; }
    if (c == 0x200E) return 0;
    if (c == 0x200F) return 1;
    if (kind == 6 || kind == 7) return 8;                                              // marks on a letter
    if (c >= '0' && c <= '9') return 3;
    if ((c >= 0x660 && c <= 0x669) || c == 0x66B || c == 0x66C) return 6;
    const bool letter = (kind >= 1 && kind <= 5) || (kind >= 8 && kind <= 10);
    if (letter || kind == 24) {
        if ((c >= 0x590 && c <= 0x5FF) || (c >= 0x7C0 && c <= 0x85F) || (c >= 0xFB1D && c <= 0xFB4F) || (c >= 0x10800 && c <= 0x10FFF)) return 1;
        if ((c >= 0x600 && c <= 0x7BF && !(c >= 0x6F0 && c <= 0x6F9)) || (c >= 0x8A0 && c <= 0x8FF) || (c >= 0xFB50 && c <= 0xFDFF) || (c >= 0xFE70 && c <= 0xFEFE)) return 2;
        if (c >= 0x6F0 && c <= 0x6F9) return 3;
    }
    if (letter) return 0;
    if (c == '\n' || c == '\r' || (c >= 0x1C && c <= 0x1E) || c == 0x85 || c == 0x2029) return 10;
    if (c == '\t' || c == 0x0B || c == 0x1F) return 11;
    if (c == '+' || c == '-' || c == 0x2212) return 4;
    if (c == '#' || c == '%' || c == 0xB0 || c == 0xB1 || c == 0x2030 || kind == 26) return 5;
    if (c == ',' || c == '.' || c == '/' || c == ':' || c == 0xA0) return 7;
    if (c == 0x0C || kind == 12 || kind == 13) return 12;
    return kind == 15 || kind == 16 ? 9 : 13;
}

Value word(uint32_t bits) { return {ValueKind::Word, bits}; }
Value wide(uint64_t bits) { return {ValueKind::Wide, bits}; }
Value ref(uint32_t id) { return {ValueKind::Reference, id}; }
Value f32(float v) { return {ValueKind::Word, std::bit_cast<uint32_t>(v)}; }
Value f64(double v) { return {ValueKind::Wide, std::bit_cast<uint64_t>(v)}; }

int32_t asInt(Value v) { return std::bit_cast<int32_t>(uint32_t(v.bits)); }
int64_t asLong(Value v) { return std::bit_cast<int64_t>(v.bits); }
float asFloat(Value v) { return std::bit_cast<float>(uint32_t(v.bits)); }
double asDouble(Value v) { return std::bit_cast<double>(v.bits); }
uint32_t asRef(Value v) { return uint32_t(v.bits); }

std::u16string utf8ToU16(std::string_view text) {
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
            ch = (ch << 6) | (uint8_t(text[pos++]) & 63);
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

std::string u16ToUtf8(std::u16string_view text) { return JavaText::toUtf8(text); }

int64_t parseSignedLong(std::u16string_view text, int radix, int64_t minVal, int64_t maxVal) {
    if (text.empty() || radix < 2 || radix > 36)
        throw JavaException{u"Ljava/lang/NumberFormatException;"};
    size_t i = 0;
    bool negative = false;
    if (text[0] == u'-') {
        negative = true;
        i = 1;
    } else if (text[0] == u'+') {
        i = 1;
    }
    if (i == text.size()) throw JavaException{u"Ljava/lang/NumberFormatException;"};
    // Accumulate as negative to handle INT64_MIN cleanly without signed overflow.
    const int64_t limit = negative ? minVal : -maxVal;
    const int64_t multmin = limit / radix;
    int64_t result = 0;
    for (; i < text.size(); ++i) {
        const int d = JavaText::digit(text[i], radix);
        if (d < 0) throw JavaException{u"Ljava/lang/NumberFormatException;"};
        if (result < multmin) throw JavaException{u"Ljava/lang/NumberFormatException;"};
        result *= radix;
        if (result < limit + d) throw JavaException{u"Ljava/lang/NumberFormatException;"};
        result -= d;
    }
    return negative ? result : -result;
}

std::u16string formatSignedLong(int64_t value, int radix) {
    if (radix < 2 || radix > 36) radix = 10;
    constexpr char16_t kDigits[] = u"0123456789abcdefghijklmnopqrstuvwxyz";
    const bool negative = value < 0;
    uint64_t mag = negative ? (0ULL - uint64_t(value)) : uint64_t(value);
    std::u16string out;
    do {
        out.push_back(kDigits[mag % uint64_t(radix)]);
        mag /= uint64_t(radix);
    } while (mag != 0);
    if (negative) out.push_back(u'-');
    std::reverse(out.begin(), out.end());
    return out;
}

std::u16string formatUnsignedHex(uint64_t value) {
    constexpr char16_t kDigits[] = u"0123456789abcdef";
    std::u16string out;
    do {
        out.push_back(kDigits[value & 0xf]);
        value >>= 4;
    } while (value != 0);
    std::reverse(out.begin(), out.end());
    return out;
}

std::u16string formatFloat(float v) { return JavaText::number(v); }
std::u16string formatDouble(double v) { return JavaText::number(v); }
double parseJavaDouble(std::u16string_view text) { return JavaText::parse(text); }

template <typename T>
int32_t javaFloatCompare(T a, T b) {
    const bool aNan = std::isnan(a), bNan = std::isnan(b);
    if (aNan && bNan) return 0;
    if (aNan) return 1;
    if (bNan) return -1;
    if (a < b) return -1;
    if (a > b) return 1;
    const bool aNeg = std::signbit(a), bNeg = std::signbit(b);
    if (aNeg == bNeg) return 0;
    return aNeg ? -1 : 1;
}

uint32_t reverseBytes32(uint32_t x) {
    return ((x & 0x000000ffu) << 24) | ((x & 0x0000ff00u) << 8) |
           ((x & 0x00ff0000u) >> 8) | ((x & 0xff000000u) >> 24);
}

uint64_t reverseBytes64(uint64_t x) {
    return (uint64_t(reverseBytes32(uint32_t(x))) << 32) | uint64_t(reverseBytes32(uint32_t(x >> 32)));
}

bool isBoxedClass(std::u16string_view d) {
    return d == u"Ljava/lang/Integer;" || d == u"Ljava/lang/Long;" ||
           d == u"Ljava/lang/Float;" || d == u"Ljava/lang/Double;" ||
           d == u"Ljava/lang/Short;" || d == u"Ljava/lang/Byte;" ||
           d == u"Ljava/lang/Boolean;" || d == u"Ljava/lang/Character;" ||
           d == u"Ljava/lang/Number;";
}

bool isThrowableClass(std::u16string_view d) {
    return d == u"Ljava/lang/Throwable;" || d == u"Ljava/lang/Exception;" ||
           d == u"Ljava/lang/RuntimeException;" || d == u"Ljava/lang/Error;" ||
           d == u"Ljava/lang/IllegalArgumentException;" || d == u"Ljava/lang/IllegalStateException;" ||
           d == u"Ljava/lang/IndexOutOfBoundsException;" || d == u"Ljava/lang/NullPointerException;" ||
           d == u"Ljava/lang/UnsupportedOperationException;" || d == u"Ljava/lang/ClassCastException;" ||
           d == u"Ljava/lang/InterruptedException;" || d == u"Ljava/lang/NumberFormatException;" ||
           d == u"Ljava/lang/ArrayIndexOutOfBoundsException;" || d == u"Ljava/lang/StringIndexOutOfBoundsException;" ||
           d == u"Ljava/lang/ArithmeticException;" || d == u"Ljava/lang/AssertionError;" ||
           d == u"Ljava/io/IOException;" || d == u"Ljava/io/FileNotFoundException;" ||
           d == u"Ljava/io/EOFException;" || d == u"Ljava/io/UTFDataFormatException;" ||
           d == u"Ljava/io/InterruptedIOException;" || d == u"Ljava/io/CharConversionException;" ||
           d == u"Ljava/io/UnsupportedEncodingException;" || d == u"Ljava/net/URISyntaxException;" ||
           d == u"Ljava/net/MalformedURLException;" || d == u"Ljava/nio/file/NoSuchFileException;" ||
           d == u"Ljava/util/NoSuchElementException;" || d == u"Ljava/util/ConcurrentModificationException;" ||
           d == u"Ljava/util/MissingResourceException;" || d == u"Ljava/util/concurrent/CancellationException;" ||
           d == u"Ljava/util/concurrent/ExecutionException;" || d == u"Ljava/util/concurrent/TimeoutException;" ||
           d == u"Ljava/lang/reflect/InvocationTargetException;" || d == u"Ljava/lang/ReflectiveOperationException;";
}

} // namespace

bool CoreLang::hasClass(std::u16string_view d) {
    return isBoxedClass(d) || isThrowableClass(d) ||
           d == u"Ljava/lang/Object;" || d == u"Ljava/lang/String;" ||
           d == u"Ljava/lang/CharSequence;" || d == u"Ljava/lang/Comparable;" ||
           d == u"Ljava/lang/StringBuilder;" || d == u"Ljava/lang/StringBuffer;" ||
           d == u"Ljava/lang/System;" || d == u"Ljava/lang/Runtime;" ||
           d == u"Ljava/lang/Enum;" || d == u"Ljava/lang/Cloneable;" ||
           d == u"Ljava/io/Serializable;" || d == u"Ljava/lang/Iterable;" ||
           d == u"Ljava/lang/Runnable;";
}

uint32_t CoreLang::box(Heap& heap, std::u16string_view type, uint64_t bits) {
    // As on Android: true and false are two objects, and a small whole number is always the same one.
    const auto small = int64_t(type == u"Ljava/lang/Long;" ? int64_t(bits) : int64_t(int32_t(uint32_t(bits))));
    const int group = type == u"Ljava/lang/Integer;" ? 0 : type == u"Ljava/lang/Long;" ? 1 : type == u"Ljava/lang/Short;" ? 2 :
                      type == u"Ljava/lang/Byte;" ? 3 : type == u"Ljava/lang/Character;" ? 4 : type == u"Ljava/lang/Boolean;" ? 5 : -1;
    std::atomic<uint32_t>* kept = group >= 0 && small >= -128 && small < 128 ? &small_[size_t(group) * 256 + size_t(small + 128)] : nullptr;
    if (kept)
        if (const uint32_t had = kept->load(std::memory_order_acquire)) return had;
    const uint32_t made = heap.object(std::u16string(type));
    heap.hold(made, bits);
    if (!kept) return made;
    uint32_t none = 0;
    return kept->compare_exchange_strong(none, made) ? made : none;
}

std::optional<uint64_t> CoreLang::boxedValue(const Heap& heap, uint32_t reference) {
    if (!reference || !isBoxedClass(heap.typeOf(reference))) return std::nullopt;
    return heap.held(reference);
}

std::u16string CoreLang::charSequenceText(Heap& heap, uint32_t reference) {
    if (!reference) return u"null";
    const auto type = heap.typeOf(reference);
    if (type == u"Ljava/lang/String;") return heap.string(reference);
    if (type == u"Ljava/lang/StringBuilder;" || type == u"Ljava/lang/StringBuffer;") {
        std::lock_guard lock(mutex_);
        if (const auto it = builders_.find(reference); it != builders_.end()) return it->second;
        return {};
    }
    return formatObject(heap, reference);
}

void CoreLang::setBuilderText(uint32_t reference, std::u16string text) {
    if (!reference) return;
    std::lock_guard lock(mutex_);
    builders_[reference] = std::move(text);
}

std::u16string CoreLang::formatObject(Heap& heap, uint32_t reference) {
    if (!reference || !textOf_ || heap.typeOf(reference) == u"Ljava/lang/String;") return plainText(heap, reference);
    {
        std::lock_guard lock(mutex_);
        if (isBoxedClass(heap.typeOf(reference)) || builders_.contains(reference)) return plainTextLocked(heap, reference);
    }
    return textOf_(reference);
}

std::u16string CoreLang::plainText(Heap& heap, uint32_t reference) {
    if (reference && heap.typeOf(reference) == u"Ljava/lang/String;") return heap.string(reference);
    std::lock_guard lock(mutex_);
    return plainTextLocked(heap, reference);
}

std::u16string CoreLang::plainTextLocked(Heap& heap, uint32_t reference) {
    if (!reference) return u"null";
    const auto type = heap.typeOf(reference);
    if (type == u"Ljava/lang/StringBuilder;" || type == u"Ljava/lang/StringBuffer;") {
        if (const auto it = builders_.find(reference); it != builders_.end()) return it->second;
        return {};
    }
    if (const auto it = enums_.find(reference); it != enums_.end() && it->second.nameRef)
        return heap.string(it->second.nameRef);
    if (const auto val = boxedValue(heap, reference)) {
        if (type == u"Ljava/lang/Integer;") return formatSignedLong(std::bit_cast<int32_t>(uint32_t(*val)), 10);
        if (type == u"Ljava/lang/Long;") return formatSignedLong(std::bit_cast<int64_t>(*val), 10);
        if (type == u"Ljava/lang/Short;") return formatSignedLong(int16_t(uint16_t(*val)), 10);
        if (type == u"Ljava/lang/Byte;") return formatSignedLong(int8_t(uint8_t(*val)), 10);
        if (type == u"Ljava/lang/Boolean;") return (*val & 1u) ? u"true" : u"false";
        if (type == u"Ljava/lang/Character;") return std::u16string(1, char16_t(*val));
        if (type == u"Ljava/lang/Float;") return formatFloat(std::bit_cast<float>(uint32_t(*val)));
        if (type == u"Ljava/lang/Double;") return formatDouble(std::bit_cast<double>(*val));
    }
    std::u16string cls = type;
    if (cls.size() > 2 && cls.front() == u'L' && cls.back() == u';') {
        cls = cls.substr(1, cls.size() - 2);
        for (auto& c : cls) if (c == u'/') c = u'.';
    }
    return cls + u"@" + formatUnsignedHex(reference);
}

std::optional<Value> CoreLang::staticField(Heap& heap, std::u16string_view owner,
                                           std::u16string_view name, std::u16string_view sig) {
    if (owner == u"Ljava/lang/Boolean;" && sig == u"Ljava/lang/Boolean;") {
        if (name == u"TRUE") return ref(box(heap, owner, 1));
        if (name == u"FALSE") return ref(box(heap, owner, 0));
    }
    if (owner == u"Ljava/lang/Integer;" && sig == u"I") {
        if (name == u"MAX_VALUE") return word(uint32_t(INT32_MAX));
        if (name == u"MIN_VALUE") return word(uint32_t(INT32_MIN));
    }
    if (owner == u"Ljava/lang/Long;" && sig == u"J") {
        if (name == u"MAX_VALUE") return wide(uint64_t(INT64_MAX));
        if (name == u"MIN_VALUE") return wide(uint64_t(INT64_MIN));
    }
    if (owner == u"Ljava/lang/Short;" && sig == u"S") {
        if (name == u"MAX_VALUE") return word(uint32_t(INT16_MAX));
        if (name == u"MIN_VALUE") return word(uint32_t(int32_t(INT16_MIN)));
    }
    if (owner == u"Ljava/lang/Byte;" && sig == u"B") {
        if (name == u"MAX_VALUE") return word(uint32_t(INT8_MAX));
        if (name == u"MIN_VALUE") return word(uint32_t(int32_t(INT8_MIN)));
    }
    if (owner == u"Ljava/lang/Character;" && sig == u"C") {
        if (name == u"MAX_VALUE") return word(0xFFFFu);
        if (name == u"MIN_VALUE") return word(0u);
    }
    if (owner == u"Ljava/lang/Float;" && sig == u"F") {
        if (name == u"MAX_VALUE") return word(std::bit_cast<uint32_t>(std::numeric_limits<float>::max()));
        if (name == u"MIN_VALUE") return word(1u);
        if (name == u"NaN") return word(0x7FC00000u);
        if (name == u"POSITIVE_INFINITY") return word(0x7F800000u);
        if (name == u"NEGATIVE_INFINITY") return word(0xFF800000u);
    }
    if (owner == u"Ljava/lang/Double;" && sig == u"D") {
        if (name == u"MAX_VALUE") return wide(std::bit_cast<uint64_t>(std::numeric_limits<double>::max()));
        if (name == u"MIN_VALUE") return wide(1ULL);
        if (name == u"NaN") return wide(0x7FF8000000000000ULL);
        if (name == u"POSITIVE_INFINITY") return wide(0x7FF0000000000000ULL);
        if (name == u"NEGATIVE_INFINITY") return wide(0xFFF0000000000000ULL);
    }
    if (owner == u"Ljava/util/Collections;") {
        if (name == u"EMPTY_LIST" && sig == u"Ljava/util/List;") return ref(heap.object(u"Ljava/util/ArrayList;"));
        if (name == u"EMPTY_SET" && sig == u"Ljava/util/Set;") return ref(heap.object(u"Ljava/util/HashSet;"));
        if (name == u"EMPTY_MAP" && sig == u"Ljava/util/Map;") return ref(heap.object(u"Ljava/util/HashMap;"));
    }
    if (owner == u"Ljava/io/File;") {
        if (name == u"separator" && sig == u"Ljava/lang/String;") return ref(heap.newString(u"/"));
        if (name == u"separatorChar" && sig == u"C") return word(uint32_t(u'/'));
        if (name == u"pathSeparator" && sig == u"Ljava/lang/String;") return ref(heap.newString(u":"));
        if (name == u"pathSeparatorChar" && sig == u"C") return word(uint32_t(u':'));
    }
    return std::nullopt;
}

std::optional<Value> CoreLang::boxedMethod(Heap& heap, std::u16string_view owner,
                                           std::u16string_view name, std::u16string_view sig,
                                           bool isStatic, std::span<const Value> args) {
    // Static methods first.
    if (isStatic) {
        if (name == u"decode" && args.size() == 1 && sig.starts_with(u"(Ljava/lang/String;)")) {
            if (!asRef(args[0])) throw JavaException{u"Ljava/lang/NullPointerException;"};
            std::u16string text = heap.string(asRef(args[0]));   // 255, -0xFF, #ff or 0377
            const size_t sign = text.starts_with(u'-') || text.starts_with(u'+') ? 1 : 0;
            int radix = 10;
            if (text.compare(sign, 2, u"0x") == 0 || text.compare(sign, 2, u"0X") == 0) { radix = 16; text.erase(sign, 2); }
            else if (text.compare(sign, 1, u"#") == 0) { radix = 16; text.erase(sign, 1); }
            else if (text.size() > sign + 1 && text[sign] == u'0') { radix = 8; text.erase(sign, 1); }
            if (text.size() > sign && (text[sign] == u'-' || text[sign] == u'+')) throw JavaException{u"Ljava/lang/NumberFormatException;"};
            const int bits = owner == u"Ljava/lang/Long;" ? 64 : owner == u"Ljava/lang/Integer;" ? 32 : owner == u"Ljava/lang/Short;" ? 16 : 8;
            const int64_t most = int64_t(~uint64_t(0) >> (65 - bits)), value = parseSignedLong(text, radix, -most - 1, most);
            return ref(box(heap, owner, bits == 64 ? uint64_t(value) : uint64_t(uint32_t(int32_t(value)))));
        }
        if (owner == u"Ljava/lang/Long;") {
            if (name == u"numberOfLeadingZeros" && sig == u"(J)I" && args.size() == 1)
                return word(uint32_t(std::countl_zero(args[0].bits)));
            if (name == u"numberOfTrailingZeros" && sig == u"(J)I" && args.size() == 1)
                return word(uint32_t(std::countr_zero(args[0].bits)));
            if (name == u"bitCount" && sig == u"(J)I" && args.size() == 1)
                return word(uint32_t(std::popcount(args[0].bits)));
            if (name == u"reverseBytes" && sig == u"(J)J" && args.size() == 1)
                return wide(reverseBytes64(args[0].bits));
            if (name == u"highestOneBit" && sig == u"(J)J" && args.size() == 1)
                return wide(args[0].bits ? (1ULL << (63 - std::countl_zero(args[0].bits))) : 0ULL);
            if (name == u"lowestOneBit" && sig == u"(J)J" && args.size() == 1)
                return wide(args[0].bits & (0ULL - args[0].bits));
            if (name == u"compare" && sig == u"(JJ)I" && args.size() == 2) {
                const int64_t a = asLong(args[0]), b = asLong(args[1]);
                return word(uint32_t(a < b ? -1 : (a > b ? 1 : 0)));
            }
            if (name == u"toString" && sig == u"(J)Ljava/lang/String;" && args.size() == 1)
                return ref(heap.newString(formatSignedLong(asLong(args[0]), 10)));
            if (name == u"toString" && sig == u"(JI)Ljava/lang/String;" && args.size() == 2)
                return ref(heap.newString(formatSignedLong(asLong(args[0]), asInt(args[1]))));
            if (name == u"toHexString" && sig == u"(J)Ljava/lang/String;" && args.size() == 1)
                return ref(heap.newString(formatUnsignedHex(args[0].bits)));
            if (name == u"rotateLeft" && sig == u"(JI)J" && args.size() == 2)
                return wide(std::rotl(args[0].bits, asInt(args[1]) & 63));
            if (name == u"rotateRight" && sig == u"(JI)J" && args.size() == 2)
                return wide(std::rotr(args[0].bits, asInt(args[1]) & 63));
            if (name == u"signum" && sig == u"(J)I" && args.size() == 1) {
                const int64_t v = std::bit_cast<int64_t>(args[0].bits);
                return word(uint32_t(v < 0 ? -1 : (v > 0 ? 1 : 0)));
            }
            if (name == u"parseLong" && sig == u"(Ljava/lang/String;)J" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NumberFormatException;"};
                return wide(uint64_t(parseSignedLong(heap.string(s), 10, INT64_MIN, INT64_MAX)));
            }
            if (name == u"parseLong" && sig == u"(Ljava/lang/String;I)J" && args.size() == 2) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NumberFormatException;"};
                return wide(uint64_t(parseSignedLong(heap.string(s), asInt(args[1]), INT64_MIN, INT64_MAX)));
            }
            if (name == u"valueOf" && sig == u"(J)Ljava/lang/Long;" && args.size() == 1) {
                return ref(box(heap, u"Ljava/lang/Long;", args[0].bits));
            }
            if (name == u"valueOf" && sig == u"(Ljava/lang/String;)Ljava/lang/Long;" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NumberFormatException;"};
                const int64_t v = parseSignedLong(heap.string(s), 10, INT64_MIN, INT64_MAX);
                return ref(box(heap, u"Ljava/lang/Long;", uint64_t(v)));
            }
        }
        if (owner == u"Ljava/lang/Integer;") {
            if (name == u"numberOfLeadingZeros" && sig == u"(I)I" && args.size() == 1)
                return word(uint32_t(std::countl_zero(uint32_t(args[0].bits))));
            if (name == u"numberOfTrailingZeros" && sig == u"(I)I" && args.size() == 1)
                return word(uint32_t(std::countr_zero(uint32_t(args[0].bits))));
            if (name == u"bitCount" && sig == u"(I)I" && args.size() == 1)
                return word(uint32_t(std::popcount(uint32_t(args[0].bits))));
            if (name == u"reverseBytes" && sig == u"(I)I" && args.size() == 1)
                return word(reverseBytes32(uint32_t(args[0].bits)));
            if (name == u"rotateLeft" && sig == u"(II)I" && args.size() == 2)
                return word(std::rotl(uint32_t(args[0].bits), asInt(args[1]) & 31));
            if (name == u"rotateRight" && sig == u"(II)I" && args.size() == 2)
                return word(std::rotr(uint32_t(args[0].bits), asInt(args[1]) & 31));
            if (name == u"signum" && sig == u"(I)I" && args.size() == 1) {
                const int32_t v = asInt(args[0]);
                return word(uint32_t(v < 0 ? -1 : (v > 0 ? 1 : 0)));
            }
            if (name == u"highestOneBit" && sig == u"(I)I" && args.size() == 1) {
                const uint32_t u = uint32_t(args[0].bits);
                return word(u ? (1u << (31 - std::countl_zero(u))) : 0u);
            }
            if (name == u"lowestOneBit" && sig == u"(I)I" && args.size() == 1) {
                const uint32_t u = uint32_t(args[0].bits);
                return word(u & (0u - u));
            }
            if (name == u"compare" && sig == u"(II)I" && args.size() == 2) {
                const int32_t a = asInt(args[0]), b = asInt(args[1]);
                return word(uint32_t(a < b ? -1 : (a > b ? 1 : 0)));
            }
            if (name == u"toString" && sig == u"(I)Ljava/lang/String;" && args.size() == 1)
                return ref(heap.newString(formatSignedLong(asInt(args[0]), 10)));
            if (name == u"toString" && sig == u"(II)Ljava/lang/String;" && args.size() == 2)
                return ref(heap.newString(formatSignedLong(asInt(args[0]), asInt(args[1]))));
            if (name == u"toHexString" && sig == u"(I)Ljava/lang/String;" && args.size() == 1)
                return ref(heap.newString(formatUnsignedHex(uint32_t(args[0].bits))));
            if (name == u"parseInt" && sig == u"(Ljava/lang/String;)I" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NumberFormatException;"};
                return word(uint32_t(int32_t(parseSignedLong(heap.string(s), 10, INT32_MIN, INT32_MAX))));
            }
            if (name == u"parseInt" && sig == u"(Ljava/lang/String;I)I" && args.size() == 2) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NumberFormatException;"};
                return word(uint32_t(int32_t(parseSignedLong(heap.string(s), asInt(args[1]), INT32_MIN, INT32_MAX))));
            }
            if (name == u"valueOf" && sig == u"(I)Ljava/lang/Integer;" && args.size() == 1) {
                return ref(box(heap, u"Ljava/lang/Integer;", uint32_t(args[0].bits)));
            }
            if (name == u"valueOf" && sig == u"(Ljava/lang/String;)Ljava/lang/Integer;" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NumberFormatException;"};
                const int32_t v = int32_t(parseSignedLong(heap.string(s), 10, INT32_MIN, INT32_MAX));
                return ref(box(heap, u"Ljava/lang/Integer;", uint32_t(v)));
            }
        }
        if (owner == u"Ljava/lang/Float;") {
            if (name == u"floatToIntBits" && sig == u"(F)I" && args.size() == 1) {
                const uint32_t bits = uint32_t(args[0].bits);
                return word(std::isnan(std::bit_cast<float>(bits)) ? 0x7fc00000u : bits);
            }
            if (name == u"floatToRawIntBits" && sig == u"(F)I" && args.size() == 1)
                return word(uint32_t(args[0].bits));
            if (name == u"intBitsToFloat" && sig == u"(I)F" && args.size() == 1)
                return word(uint32_t(args[0].bits));
            if (name == u"isNaN" && sig == u"(F)Z" && args.size() == 1)
                return word(std::isnan(asFloat(args[0])) ? 1u : 0u);
            if (name == u"isInfinite" && sig == u"(F)Z" && args.size() == 1)
                return word(std::isinf(asFloat(args[0])) ? 1u : 0u);
            if (name == u"compare" && sig == u"(FF)I" && args.size() == 2)
                return word(uint32_t(javaFloatCompare(asFloat(args[0]), asFloat(args[1]))));
            if (name == u"parseFloat" && sig == u"(Ljava/lang/String;)F" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NullPointerException;"};
                return f32(float(parseJavaDouble(heap.string(s))));
            }
            if (name == u"toString" && sig == u"(F)Ljava/lang/String;" && args.size() == 1)
                return ref(heap.newString(formatFloat(asFloat(args[0]))));
            if (name == u"valueOf" && sig == u"(F)Ljava/lang/Float;" && args.size() == 1) {
                return ref(box(heap, u"Ljava/lang/Float;", uint32_t(args[0].bits)));
            }
            if (name == u"valueOf" && sig == u"(Ljava/lang/String;)Ljava/lang/Float;" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NullPointerException;"};
                const float v = float(parseJavaDouble(heap.string(s)));
                return ref(box(heap, u"Ljava/lang/Float;", std::bit_cast<uint32_t>(v)));
            }
        }
        if (owner == u"Ljava/lang/Double;") {
            if (name == u"doubleToLongBits" && sig == u"(D)J" && args.size() == 1) {
                const uint64_t bits = args[0].bits;
                return wide(std::isnan(std::bit_cast<double>(bits)) ? 0x7ff8000000000000ULL : bits);
            }
            if (name == u"doubleToRawLongBits" && sig == u"(D)J" && args.size() == 1)
                return wide(args[0].bits);
            if (name == u"longBitsToDouble" && sig == u"(J)D" && args.size() == 1)
                return wide(args[0].bits);
            if (name == u"isNaN" && sig == u"(D)Z" && args.size() == 1)
                return word(std::isnan(asDouble(args[0])) ? 1u : 0u);
            if (name == u"isInfinite" && sig == u"(D)Z" && args.size() == 1)
                return word(std::isinf(asDouble(args[0])) ? 1u : 0u);
            if (name == u"compare" && sig == u"(DD)I" && args.size() == 2)
                return word(uint32_t(javaFloatCompare(asDouble(args[0]), asDouble(args[1]))));
            if (name == u"parseDouble" && sig == u"(Ljava/lang/String;)D" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NullPointerException;"};
                return f64(parseJavaDouble(heap.string(s)));
            }
            if (name == u"toString" && sig == u"(D)Ljava/lang/String;" && args.size() == 1)
                return ref(heap.newString(formatDouble(asDouble(args[0]))));
            if (name == u"valueOf" && sig == u"(D)Ljava/lang/Double;" && args.size() == 1) {
                return ref(box(heap, u"Ljava/lang/Double;", args[0].bits));
            }
            if (name == u"valueOf" && sig == u"(Ljava/lang/String;)Ljava/lang/Double;" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NullPointerException;"};
                const double v = parseJavaDouble(heap.string(s));
                return ref(box(heap, u"Ljava/lang/Double;", std::bit_cast<uint64_t>(v)));
            }
        }
        if (owner == u"Ljava/lang/Boolean;" && name == u"compare" && sig == u"(ZZ)I" && args.size() == 2) {
            const int a = (args[0].bits & 1) ? 1 : 0, b = (args[1].bits & 1) ? 1 : 0;
            return word(uint32_t(a - b));
        }
        if (owner == u"Ljava/lang/Byte;" && name == u"compare" && sig == u"(BB)I" && args.size() == 2) {
            return word(uint32_t(int32_t(int8_t(args[0].bits)) - int32_t(int8_t(args[1].bits))));
        }
        if (owner == u"Ljava/lang/Character;" && name == u"compare" && sig == u"(CC)I" && args.size() == 2) {
            return word(uint32_t(int32_t(uint16_t(args[0].bits)) - int32_t(uint16_t(args[1].bits))));
        }
        if (owner == u"Ljava/lang/Short;") {
            if (name == u"compare" && sig == u"(SS)I" && args.size() == 2)
                return word(uint32_t(int32_t(int16_t(args[0].bits)) - int32_t(int16_t(args[1].bits))));
            if (name == u"parseShort" && sig == u"(Ljava/lang/String;)S" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NumberFormatException;"};
                return word(uint32_t(int32_t(int16_t(parseSignedLong(heap.string(s), 10, INT16_MIN, INT16_MAX)))));
            }
            if (name == u"parseShort" && sig == u"(Ljava/lang/String;I)S" && args.size() == 2) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NumberFormatException;"};
                return word(uint32_t(int32_t(int16_t(parseSignedLong(heap.string(s), asInt(args[1]), INT16_MIN, INT16_MAX)))));
            }
            if (name == u"toString" && sig == u"(S)Ljava/lang/String;" && args.size() == 1)
                return ref(heap.newString(formatSignedLong(int16_t(uint16_t(args[0].bits)), 10)));
            if (name == u"valueOf" && sig == u"(S)Ljava/lang/Short;" && args.size() == 1) {
                return ref(box(heap, u"Ljava/lang/Short;", uint32_t(int32_t(int16_t(uint16_t(args[0].bits))))));
            }
            if (name == u"valueOf" && sig == u"(Ljava/lang/String;)Ljava/lang/Short;" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NumberFormatException;"};
                const int16_t v = int16_t(parseSignedLong(heap.string(s), 10, INT16_MIN, INT16_MAX));
                return ref(box(heap, u"Ljava/lang/Short;", uint32_t(int32_t(v))));
            }
        }
        if (owner == u"Ljava/lang/Byte;") {
            if (name == u"parseByte" && sig == u"(Ljava/lang/String;)B" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                if (!s) throw JavaException{u"Ljava/lang/NumberFormatException;"};
                return word(uint32_t(int32_t(int8_t(parseSignedLong(heap.string(s), 10, INT8_MIN, INT8_MAX)))));
            }
            if (name == u"toString" && sig == u"(B)Ljava/lang/String;" && args.size() == 1)
                return ref(heap.newString(formatSignedLong(int8_t(uint8_t(args[0].bits)), 10)));
            if (name == u"valueOf" && sig == u"(B)Ljava/lang/Byte;" && args.size() == 1) {
                return ref(box(heap, u"Ljava/lang/Byte;", uint32_t(int32_t(int8_t(uint8_t(args[0].bits))))));
            }
        }
        if (owner == u"Ljava/lang/Boolean;") {
            if (name == u"parseBoolean" && sig == u"(Ljava/lang/String;)Z" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                if (!s) return word(0);
                std::u16string text = heap.string(s);
                text = JavaText::lower(text);
                return word(text == u"true" ? 1u : 0u);
            }
            if (name == u"toString" && sig == u"(Z)Ljava/lang/String;" && args.size() == 1)
                return ref(heap.newString((args[0].bits & 1u) ? u"true" : u"false"));
            if (name == u"valueOf" && sig == u"(Z)Ljava/lang/Boolean;" && args.size() == 1) {
                return ref(box(heap, u"Ljava/lang/Boolean;", args[0].bits & 1u));
            }
            if (name == u"valueOf" && sig == u"(Ljava/lang/String;)Ljava/lang/Boolean;" && args.size() == 1) {
                const uint32_t s = asRef(args[0]);
                bool truth = false;
                if (s) {
                    std::u16string text = heap.string(s);
                    text = JavaText::lower(text);
                    truth = (text == u"true");
                }
                return ref(box(heap, u"Ljava/lang/Boolean;", truth ? 1u : 0u));
            }
        }
        if (owner == u"Ljava/lang/Character;") {
            if (name == u"valueOf" && sig == u"(C)Ljava/lang/Character;" && args.size() == 1) {
                return ref(box(heap, u"Ljava/lang/Character;", uint16_t(args[0].bits)));
            }
            if (name == u"toString" && sig == u"(C)Ljava/lang/String;" && args.size() == 1)
                return ref(heap.newString(std::u16string(1, char16_t(args[0].bits))));
            if (sig.starts_with(u"([CI") && args.size() >= 2 && (name.starts_with(u"codePoint") || name == u"offsetByCodePoints")) {
                // In a part of an array: codePointAt(a, i[, end]), codePointBefore(a, i[, start]), codePointCount(a, from, n), offsetByCodePoints(a, from, n, i, by)
                const uint32_t array = asRef(args[0]);
                if (!array) throw JavaException{u"Ljava/lang/NullPointerException;"};
                const int64_t size = heap.length(array), i = asInt(args[1]), third = args.size() > 2 ? asInt(args[2]) : 0;
                const bool counts = name == u"codePointCount", moves = name == u"offsetByCodePoints", before = name == u"codePointBefore";
                const int64_t from = counts || moves ? i : before ? third : 0;
                const int64_t end = counts || moves ? i + third : !before && args.size() > 2 ? third : size;
                if (from < 0 || end > size || from > end) throw JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
                std::u16string part;
                for (int64_t at = from; at < end; ++at) part.push_back(char16_t(heap.element(array, int32_t(at)).bits));
                const Value text = ref(heap.newString(std::move(part)));
                const auto as = [](int64_t n) { return word(uint32_t(int32_t(n))); };
                if (counts) return stringMethod(heap, name, u"(II)I", false, std::array{text, as(0), as(end - from)});
                if (!moves) return stringMethod(heap, name, u"(I)I", false, std::array{text, as(i - from)});
                const auto moved = args.size() == 5 ? stringMethod(heap, name, u"(II)I", false, std::array{text, as(asInt(args[3]) - from), args[4]}) : std::nullopt;
                return moved ? std::optional(as(asInt(*moved) + from)) : moved;
            }
            if (!args.empty() && (sig.starts_with(u"(C") || sig.starts_with(u"(I"))) {
                const uint32_t c = sig[1] == u'C' ? uint16_t(args[0].bits) : uint32_t(args[0].bits);
                const int kind = JavaText::kind(c);
                const bool letter = JavaText::isLetter(c), decimal = kind == 9;
                if (args.size() == 2) {
                    if (name == u"digit") return word(uint32_t(JavaText::digit(c, asInt(args[1]))));
                    if (name == u"forDigit") {
                        const int32_t digit = std::bit_cast<int32_t>(c), radix = asInt(args[1]);
                        return word(radix < 2 || radix > 36 || digit < 0 || digit >= radix ? 0u : uint32_t(digit < 10 ? '0' + digit : 'a' + digit - 10));
                    }
                } else if (args.size() == 1) {
                    if (name == u"isDigit") return word(decimal);
                    if (name == u"isLetter") return word(letter);
                    if (name == u"isLetterOrDigit") return word(letter || decimal);
                    if (name == u"isWhitespace") return word(JavaText::isWhitespace(c));
                    if (name == u"isSpace") return word(c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f');
                    if (name == u"isSpaceChar") return word(JavaText::isSpace(c));
                    if (name == u"isUpperCase") return word(kind == 1);
                    if (name == u"isLowerCase") return word(kind == 2);
                    if (name == u"isTitleCase") return word(kind == 3);
                    if (name == u"isDefined") return word(kind != 0);
                    if (name == u"getType") return word(uint32_t(kind));
                    if (name == u"getDirectionality") return word(uint32_t(directionality(c, kind)));
                    if (name == u"getNumericValue") return word(uint32_t(JavaText::numericValue(c)));
                    if (name == u"toLowerCase") return word(JavaText::lower(c));
                    if (name == u"toUpperCase" || name == u"toTitleCase") return word(JavaText::upper(c));
                    if (name == u"isBmpCodePoint") return word(c < 0x10000);
                    if (name == u"highSurrogate") return word(uint16_t(0xD7C0 + (c >> 10)));
                    if (name == u"lowSurrogate") return word(0xDC00 | (c & 0x3FF));
                    if (name == u"reverseBytes") return word(uint16_t(c << 8 | c >> 8));
                    const bool starts = letter || kind == 10;
                    const bool goesOn = starts || decimal || kind == 6 || kind == 8 || kind == 23;
                    const bool ignorable = c < 9 || (c >= 0x0E && c <= 0x1B) || (c >= 0x7F && c <= 0x9F) || kind == 16;
                    if (name == u"isIdentifierIgnorable") return word(ignorable);
                    if (name == u"isJavaIdentifierStart") return word(starts || kind == 26 || kind == 23);
                    if (name == u"isJavaIdentifierPart") return word(goesOn || kind == 26 || ignorable);
                    if (name == u"isUnicodeIdentifierStart") return word(starts);
                    if (name == u"isUnicodeIdentifierPart") return word(goesOn || ignorable);
                }
            }
        }
        return std::nullopt;
    }

    // Instance methods on boxed wrappers and Number.
    if (args.empty()) return std::nullopt;
    const uint32_t self = asRef(args[0]);
    if (!self) throw JavaException{u"Ljava/lang/NullPointerException;"};
    const auto actual = heap.typeOf(self);

    if (name == u"<init>" && args.size() == 2) {
        uint64_t stored = 0;
        if (owner == u"Ljava/lang/Integer;" && sig == u"(I)V") stored = uint32_t(args[1].bits);
        else if (owner == u"Ljava/lang/Long;" && sig == u"(J)V") stored = args[1].bits;
        else if (owner == u"Ljava/lang/Long;" && sig == u"(Ljava/lang/String;)V") {
            const uint32_t s = asRef(args[1]);
            if (!s) throw JavaException{u"Ljava/lang/NumberFormatException;"};
            stored = uint64_t(parseSignedLong(heap.string(s), 10, INT64_MIN, INT64_MAX));
        } else if (owner == u"Ljava/lang/Integer;" && sig == u"(Ljava/lang/String;)V") {
            const uint32_t s = asRef(args[1]);
            if (!s) throw JavaException{u"Ljava/lang/NumberFormatException;"};
            stored = uint32_t(int32_t(parseSignedLong(heap.string(s), 10, INT32_MIN, INT32_MAX)));
        } else if (owner == u"Ljava/lang/Float;" && sig == u"(F)V") stored = uint32_t(args[1].bits);
        else if (owner == u"Ljava/lang/Double;" && sig == u"(D)V") stored = args[1].bits;
        else if (owner == u"Ljava/lang/Short;" && sig == u"(S)V") stored = uint32_t(int32_t(int16_t(uint16_t(args[1].bits))));
        else if (owner == u"Ljava/lang/Byte;" && sig == u"(B)V") stored = uint32_t(int32_t(int8_t(uint8_t(args[1].bits))));
        else if (owner == u"Ljava/lang/Boolean;" && sig == u"(Z)V") stored = args[1].bits & 1u;
        else if (owner == u"Ljava/lang/Character;" && sig == u"(C)V") stored = uint16_t(args[1].bits);
        else if (owner == u"Ljava/lang/Float;" && sig == u"(D)V") stored = std::bit_cast<uint32_t>(float(asDouble(args[1])));
        else if (sig == u"(Ljava/lang/String;)V") {
            const uint32_t s = asRef(args[1]);
            const auto text = s ? heap.string(s) : std::u16string();
            if (owner == u"Ljava/lang/Boolean;") stored = JavaText::lower(text) == u"true";
            else if (owner == u"Ljava/lang/Float;" || owner == u"Ljava/lang/Double;") {
                if (!s) throw JavaException{u"Ljava/lang/NullPointerException;"};
                const double v = parseJavaDouble(text);
                stored = owner == u"Ljava/lang/Float;" ? std::bit_cast<uint32_t>(float(v)) : std::bit_cast<uint64_t>(v);
            } else if (owner == u"Ljava/lang/Short;") stored = uint32_t(int32_t(parseSignedLong(text, 10, INT16_MIN, INT16_MAX)));
            else if (owner == u"Ljava/lang/Byte;") stored = uint32_t(int32_t(parseSignedLong(text, 10, INT8_MIN, INT8_MAX)));
            else return std::nullopt;
        } else return std::nullopt;
        heap.hold(self, stored);
        return Value{ValueKind::Void};
    }

    uint64_t raw = 0;
    {
        std::lock_guard lock(mutex_);
        if (const auto v = boxedValue(heap, self)) raw = *v;
    }
    auto asDoubleVal = [&]() -> double {
        if (actual == u"Ljava/lang/Integer;") return double(std::bit_cast<int32_t>(uint32_t(raw)));
        if (actual == u"Ljava/lang/Long;") return double(std::bit_cast<int64_t>(raw));
        if (actual == u"Ljava/lang/Short;") return double(int16_t(uint16_t(raw)));
        if (actual == u"Ljava/lang/Byte;") return double(int8_t(uint8_t(raw)));
        if (actual == u"Ljava/lang/Float;") return double(std::bit_cast<float>(uint32_t(raw)));
        if (actual == u"Ljava/lang/Double;") return std::bit_cast<double>(raw);
        return 0.0;
    };
    auto asLongVal = [&]() -> int64_t {
        if (actual == u"Ljava/lang/Integer;") return int64_t(std::bit_cast<int32_t>(uint32_t(raw)));
        if (actual == u"Ljava/lang/Long;") return std::bit_cast<int64_t>(raw);
        if (actual == u"Ljava/lang/Short;") return int64_t(int16_t(uint16_t(raw)));
        if (actual == u"Ljava/lang/Byte;") return int64_t(int8_t(uint8_t(raw)));
        if (actual == u"Ljava/lang/Float;") return JavaText::toLong(std::bit_cast<float>(uint32_t(raw)));
        if (actual == u"Ljava/lang/Double;") return JavaText::toLong(std::bit_cast<double>(raw));
        return 0;
    };

    const bool real = actual == u"Ljava/lang/Float;" || actual == u"Ljava/lang/Double;";
    if (real && (name == u"intValue" || name == u"shortValue" || name == u"byteValue")) {
        const int32_t whole = JavaText::toInt(asDoubleVal());
        return word(uint32_t(name == u"intValue" ? whole : name == u"shortValue" ? int32_t(int16_t(whole)) : int32_t(int8_t(whole))));
    }
    if (name == u"intValue" && sig == u"()I") return word(uint32_t(int32_t(asLongVal())));
    if (name == u"longValue" && sig == u"()J") return wide(uint64_t(asLongVal()));
    if (name == u"shortValue" && sig == u"()S") return word(uint32_t(int32_t(int16_t(asLongVal()))));
    if (name == u"byteValue" && sig == u"()B") return word(uint32_t(int32_t(int8_t(asLongVal()))));
    if (name == u"floatValue" && sig == u"()F")
        return f32(actual == u"Ljava/lang/Float;" ? std::bit_cast<float>(uint32_t(raw)) : float(asDoubleVal()));
    if (name == u"doubleValue" && sig == u"()D") return f64(asDoubleVal());
    if (name == u"booleanValue" && sig == u"()Z") return word(uint32_t(raw & 1u));
    if (name == u"charValue" && sig == u"()C") return word(uint16_t(raw));
    if (name == u"isNaN" && sig == u"()Z") {
        if (actual == u"Ljava/lang/Float;") return word(std::isnan(std::bit_cast<float>(uint32_t(raw))) ? 1u : 0u);
        if (actual == u"Ljava/lang/Double;") return word(std::isnan(std::bit_cast<double>(raw)) ? 1u : 0u);
    }
    if (name == u"isInfinite" && sig == u"()Z") {
        if (actual == u"Ljava/lang/Float;") return word(std::isinf(std::bit_cast<float>(uint32_t(raw))) ? 1u : 0u);
        if (actual == u"Ljava/lang/Double;") return word(std::isinf(std::bit_cast<double>(raw)) ? 1u : 0u);
    }
    if (name == u"toString" && sig == u"()Ljava/lang/String;")
        return ref(heap.newString(plainText(heap, self)));
    if (name == u"compareTo" && args.size() == 2) {
        const uint32_t other = asRef(args[1]);
        if (!other) throw JavaException{u"Ljava/lang/NullPointerException;"};
        if (heap.typeOf(other) != actual) throw JavaException{u"Ljava/lang/ClassCastException;"};
        const auto otherVal = boxedValue(heap, other).value_or(0);
        if (actual == u"Ljava/lang/Float;") {
            const float a = std::bit_cast<float>(uint32_t(raw)), b = std::bit_cast<float>(uint32_t(otherVal));
            return word(uint32_t(a < b ? -1 : (a > b ? 1 : 0)));
        }
        if (actual == u"Ljava/lang/Double;") {
            const double a = std::bit_cast<double>(raw), b = std::bit_cast<double>(otherVal);
            return word(uint32_t(a < b ? -1 : (a > b ? 1 : 0)));
        }
        if (actual == u"Ljava/lang/Long;") {
            const int64_t a = std::bit_cast<int64_t>(raw), b = std::bit_cast<int64_t>(otherVal);
            return word(uint32_t(a < b ? -1 : (a > b ? 1 : 0)));
        }
        if (actual == u"Ljava/lang/Character;" || actual == u"Ljava/lang/Boolean;") {
            return word(uint32_t(raw < otherVal ? -1 : (raw > otherVal ? 1 : 0)));
        }
        const int32_t a = std::bit_cast<int32_t>(uint32_t(raw)), b = std::bit_cast<int32_t>(uint32_t(otherVal));
        return word(uint32_t(a < b ? -1 : (a > b ? 1 : 0)));
    }
    if (name == u"equals" && sig == u"(Ljava/lang/Object;)Z" && args.size() == 2) {
        const uint32_t other = asRef(args[1]);
        if (!other || heap.typeOf(other) != actual) return word(0);
        const auto otherVal = boxedValue(heap, other).value_or(0);
        if (actual == u"Ljava/lang/Float;") {
            const uint32_t a = std::isnan(std::bit_cast<float>(uint32_t(raw))) ? 0x7fc00000u : uint32_t(raw);
            const uint32_t b = std::isnan(std::bit_cast<float>(uint32_t(otherVal))) ? 0x7fc00000u : uint32_t(otherVal);
            return word(a == b ? 1u : 0u);
        }
        if (actual == u"Ljava/lang/Double;") {
            const uint64_t a = std::isnan(std::bit_cast<double>(raw)) ? 0x7ff8000000000000ULL : raw;
            const uint64_t b = std::isnan(std::bit_cast<double>(otherVal)) ? 0x7ff8000000000000ULL : otherVal;
            return word(a == b ? 1u : 0u);
        }
        return word(raw == otherVal ? 1u : 0u);
    }
    if (name == u"hashCode" && sig == u"()I") {
        if (actual == u"Ljava/lang/Long;" || actual == u"Ljava/lang/Double;")
            return word(uint32_t(raw ^ (raw >> 32)));
        if (actual == u"Ljava/lang/Boolean;") return word((raw & 1u) ? 1231u : 1237u);
        return word(uint32_t(raw));
    }
    return std::nullopt;
}

JavaText::Argument CoreLang::argument(Heap& heap, uint32_t object) {
    using Kind = JavaText::Argument::Kind;
    JavaText::Argument made;
    if (!object) return made;
    const auto& type = heap.typeOf(object);
    made.kind = type == u"Ljava/lang/Integer;" ? Kind::Int : type == u"Ljava/lang/Long;" ? Kind::Long : type == u"Ljava/lang/Float;" ? Kind::Float :
                type == u"Ljava/lang/Double;" ? Kind::Double : type == u"Ljava/lang/Short;" ? Kind::Short : type == u"Ljava/lang/Byte;" ? Kind::Byte :
                type == u"Ljava/lang/Character;" ? Kind::Char : type == u"Ljava/lang/Boolean;" ? Kind::Bool : Kind::Other;
    if (made.kind != Kind::Other) made.bits = heap.held(object);
    made.text = [this, &heap, object] { return formatObject(heap, object); };
    made.millis = [this, object, kind = made.kind, bits = made.bits]() -> std::optional<int64_t> {
        if (kind == Kind::Long) return int64_t(bits);
        return kind == Kind::Other && millisOf_ ? millisOf_(object) : std::nullopt;
    };
    made.hash = [this, object] { return hashOf_ ? hashOf_(object) : int32_t(object); };
    return made;
}

// The character set that the last argument of a method of String names: UTF-8 if it has none.
std::string CoreLang::charsetIn(std::u16string_view signature, Value last) const {
    const bool byName = signature.find(u"Ljava/lang/String;)") != signature.npos;
    if (!byName && signature.find(u"Ljava/nio/charset/Charset;)") == signature.npos) return "UTF-8";
    if (!asRef(last)) throw JavaException{u"Ljava/lang/NullPointerException;"};
    std::string name = charsetOf_ ? charsetOf_(asRef(last), byName) : "UTF-8";
    if (name.empty()) throw JavaException{u"Ljava/io/UnsupportedEncodingException;"};
    return name;
}

std::optional<Value> CoreLang::stringMethod(Heap& heap, std::u16string_view name,
                                            std::u16string_view sig, bool isStatic,
                                            std::span<const Value> args) {
    if (isStatic) {
        if (name == u"valueOf" && args.size() == 1) {
            if (sig == u"(C)Ljava/lang/String;")
                return ref(heap.newString(std::u16string(1, char16_t(args[0].bits))));
            if (sig == u"(I)Ljava/lang/String;")
                return ref(heap.newString(formatSignedLong(asInt(args[0]), 10)));
            if (sig == u"(J)Ljava/lang/String;")
                return ref(heap.newString(formatSignedLong(asLong(args[0]), 10)));
            if (sig == u"(F)Ljava/lang/String;")
                return ref(heap.newString(formatFloat(asFloat(args[0]))));
            if (sig == u"(D)Ljava/lang/String;")
                return ref(heap.newString(formatDouble(asDouble(args[0]))));
            if (sig == u"(Z)Ljava/lang/String;")
                return ref(heap.newString((args[0].bits & 1u) ? u"true" : u"false"));
            if (sig == u"(Ljava/lang/Object;)Ljava/lang/String;")
                return ref(heap.newString(formatObject(heap, asRef(args[0]))));
            if (sig == u"([C)Ljava/lang/String;") {
                const uint32_t arr = asRef(args[0]);
                if (!arr) throw JavaException{u"Ljava/lang/NullPointerException;"};
                const uint32_t n = heap.length(arr);
                std::u16string out;
                out.reserve(n);
                for (uint32_t i = 0; i < n; ++i) out.push_back(char16_t(heap.element(arr, int32_t(i)).bits));
                return ref(heap.newString(std::move(out)));
            }
        }
        if (((name == u"valueOf" || name == u"copyValueOf") && sig == u"([CII)Ljava/lang/String;" && args.size() == 3) ||
            (name == u"copyValueOf" && sig == u"([C)Ljava/lang/String;" && args.size() == 1)) {
            const uint32_t from = asRef(args[0]);
            if (!from) throw JavaException{u"Ljava/lang/NullPointerException;"};
            const int64_t size = heap.length(from), start = args.size() == 3 ? asInt(args[1]) : 0, count = args.size() == 3 ? asInt(args[2]) : size;
            if (start < 0 || count < 0 || start + count > size) throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
            std::u16string out;
            for (int64_t i = start; i < start + count; ++i) out.push_back(char16_t(heap.element(from, int32_t(i)).bits));
            return ref(heap.newString(std::move(out)));
        }
        if (name == u"format" &&
            ((sig == u"(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;" && args.size() == 2) ||
             (sig == u"(Ljava/util/Locale;Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;" && args.size() == 3))) {
            const uint32_t fmtRef = asRef(args[args.size() - 2]);
            const uint32_t arrRef = asRef(args[args.size() - 1]);
            if (!fmtRef) throw JavaException{u"Ljava/lang/NullPointerException;"};
            return ref(heap.newString(JavaText::format(heap.string(fmtRef), arrRef ? heap.length(arrRef) : 0, [&](uint32_t i) {
                return argument(heap, asRef(heap.element(arrRef, int32_t(i))));
            })));
        }
        return std::nullopt;
    }

    if (args.empty()) return std::nullopt;
    const uint32_t self = asRef(args[0]);
    if (!self) throw JavaException{u"Ljava/lang/NullPointerException;"};

    if (name == u"<init>") {
        if (sig == u"()V") { heap.setString(self, {}); return Value{ValueKind::Void}; }
        if (sig == u"(Ljava/lang/String;)V" && args.size() == 2) {
            const uint32_t src = asRef(args[1]);
            if (!src) throw JavaException{u"Ljava/lang/NullPointerException;"};
            heap.setString(self, heap.string(src));
            return Value{ValueKind::Void};
        }
        if (sig == u"([C)V" && args.size() == 2) {
            const uint32_t arr = asRef(args[1]);
            if (!arr) throw JavaException{u"Ljava/lang/NullPointerException;"};
            const uint32_t n = heap.length(arr);
            std::u16string out;
            out.reserve(n);
            for (uint32_t i = 0; i < n; ++i) out.push_back(char16_t(heap.element(arr, int32_t(i)).bits));
            heap.setString(self, std::move(out));
            return Value{ValueKind::Void};
        }
        if (sig == u"([III)V" && args.size() == 4) {   // from code points
            const uint32_t arr = asRef(args[1]);
            if (!arr) throw JavaException{u"Ljava/lang/NullPointerException;"};
            const int32_t off = asInt(args[2]), cnt = asInt(args[3]);
            if (off < 0 || cnt < 0 || int64_t(off) + cnt > int64_t(heap.length(arr))) throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
            std::u16string out;
            for (int32_t i = 0; i < cnt; ++i) {
                const auto point = uint32_t(heap.element(arr, off + i).bits);
                if (point > 0x10ffff) throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
                if (point >= 0x10000) out += char16_t(0xd7c0 + (point >> 10));
                out += char16_t(point < 0x10000 ? point : 0xdc00 | (point & 0x3ff));
            }
            heap.setString(self, std::move(out));
            return Value{ValueKind::Void};
        }
        if (sig == u"([CII)V" && args.size() == 4) {
            const uint32_t arr = asRef(args[1]);
            if (!arr) throw JavaException{u"Ljava/lang/NullPointerException;"};
            const int32_t off = asInt(args[2]), cnt = asInt(args[3]);
            const int64_t len = int64_t(heap.length(arr));
            if (off < 0 || cnt < 0 || int64_t(off) + int64_t(cnt) > len)
                throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
            std::u16string out;
            out.reserve(size_t(cnt));
            for (int32_t i = 0; i < cnt; ++i) out.push_back(char16_t(heap.element(arr, off + i).bits));
            heap.setString(self, std::move(out));
            return Value{ValueKind::Void};
        }
        if ((sig == u"([B)V" || sig == u"([BLjava/nio/charset/Charset;)V" || sig == u"([BLjava/lang/String;)V") &&
            args.size() >= 2) {
            const uint32_t arr = asRef(args[1]);
            if (!arr) throw JavaException{u"Ljava/lang/NullPointerException;"};
            const uint32_t n = heap.length(arr);
            std::string bytes(n, '\0');
            for (uint32_t i = 0; i < n; ++i) bytes[i] = char(uint8_t(heap.element(arr, int32_t(i)).bits));
            heap.setString(self, TextCodec::decode(bytes, charsetIn(sig, args.back())));
            return Value{ValueKind::Void};
        }
        if (sig == u"([BI)V" || sig == u"([BIII)V") {   // the old way: a byte is a character, and the int its upper half
            const uint32_t arr = asRef(args[1]);
            if (!arr) throw JavaException{u"Ljava/lang/NullPointerException;"};
            const int64_t len = int64_t(heap.length(arr)), off = args.size() > 3 ? asInt(args[3]) : 0, cnt = args.size() > 4 ? asInt(args[4]) : len;
            if (off < 0 || cnt < 0 || off + cnt > len) throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
            std::u16string out;
            for (int64_t i = 0; i < cnt; ++i) out.push_back(char16_t(asInt(args[2]) << 8 | uint8_t(heap.element(arr, int32_t(off + i)).bits)));
            heap.setString(self, std::move(out));
            return Value{ValueKind::Void};
        }
        if ((sig == u"([BII)V" || sig == u"([BIILjava/nio/charset/Charset;)V" || sig == u"([BIILjava/lang/String;)V") &&
            args.size() >= 4) {
            const uint32_t arr = asRef(args[1]);
            if (!arr) throw JavaException{u"Ljava/lang/NullPointerException;"};
            const int32_t off = asInt(args[2]), cnt = asInt(args[3]);
            const int64_t len = int64_t(heap.length(arr));
            if (off < 0 || cnt < 0 || int64_t(off) + int64_t(cnt) > len)
                throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
            std::string bytes(size_t(cnt), '\0');
            for (int32_t i = 0; i < cnt; ++i) bytes[size_t(i)] = char(uint8_t(heap.element(arr, off + i).bits));
            heap.setString(self, TextCodec::decode(bytes, charsetIn(sig, args.back())));
            return Value{ValueKind::Void};
        }
        return std::nullopt;
    }

    const std::u16string text = heap.string(self);
    if (name == u"length" && sig == u"()I") return word(uint32_t(text.size()));
    if (name == u"isEmpty" && sig == u"()Z") return word(text.empty() ? 1u : 0u);
    if (name == u"toString" && sig == u"()Ljava/lang/String;") return ref(self);
    if (name == u"charAt" && sig == u"(I)C" && args.size() == 2) {
        const int32_t i = asInt(args[1]);
        if (i < 0 || size_t(i) >= text.size()) throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
        return word(text[size_t(i)]);
    }
    if (name == u"codePointAt" || name == u"codePointBefore" || name == u"codePointCount" || name == u"offsetByCodePoints") {
        const auto pair = [&](int64_t at) {   // are at and the one after it one character (an emoji)?
            return at >= 0 && at + 1 < int64_t(text.size()) && (text[size_t(at)] & 0xFC00) == 0xD800 && (text[size_t(at) + 1] & 0xFC00) == 0xDC00;
        };
        const auto at = [&](int64_t i) {
            return word(pair(i) ? uint32_t((text[size_t(i)] - 0xD800) << 10) + (text[size_t(i) + 1] - 0xDC00u) + 0x10000u : uint32_t(text[size_t(i)]));
        };
        const int64_t size = int64_t(text.size()), i = args.size() > 1 ? asInt(args[1]) : -1;
        if (name == u"codePointAt" && sig == u"(I)I") {
            if (i < 0 || i >= size) throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
            return at(i);
        }
        if (name == u"codePointBefore" && sig == u"(I)I") {
            if (i < 1 || i > size) throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
            return at(pair(i - 2) ? i - 2 : i - 1);
        }
        if (sig == u"(II)I" && args.size() == 3) {
            const int64_t n = asInt(args[2]);
            int64_t from = i;
            if (name == u"codePointCount") {
                if (i < 0 || n > size || i > n) throw JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
                uint32_t count = 0;
                for (; from < n; ++count) from += pair(from) && from + 1 < n ? 2 : 1;
                return word(count);
            }
            if (i < 0 || i > size) throw JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
            for (int64_t left = n; left != 0; left += left > 0 ? -1 : 1) {
                if (left > 0 ? from >= size : from <= 0) throw JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
                from += left > 0 ? (pair(from) ? 2 : 1) : pair(from - 2) ? -2 : -1;
            }
            return word(uint32_t(from));
        }
    }
    if (name == u"hashCode" && sig == u"()I") {
        uint32_t h = 0;
        for (char16_t c : text) h = h * 31u + uint32_t(c);
        return word(h);
    }
    if (name == u"equals" && sig == u"(Ljava/lang/Object;)Z" && args.size() == 2) {
        const uint32_t other = asRef(args[1]);
        if (!other || heap.typeOf(other) != u"Ljava/lang/String;") return word(0);
        return word(text == heap.string(other) ? 1u : 0u);
    }
    if (name == u"equalsIgnoreCase" && sig == u"(Ljava/lang/String;)Z" && args.size() == 2) {
        const uint32_t other = asRef(args[1]);
        if (!other) return word(0);
        const auto rhs = heap.string(other);
        if (text.size() != rhs.size()) return word(0);
        for (size_t i = 0; i < text.size(); ++i)
            if (text[i] != rhs[i] && JavaText::lower(JavaText::upper(uint32_t(text[i]))) != JavaText::lower(JavaText::upper(uint32_t(rhs[i])))) return word(0);
        return word(1);
    }
    if (name == u"compareTo" && (sig == u"(Ljava/lang/String;)I" || sig == u"(Ljava/lang/Object;)I") && args.size() == 2) {
        const uint32_t other = asRef(args[1]);
        if (!other) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const auto rhs = heap.string(other);
        const size_t lim = std::min(text.size(), rhs.size());
        for (size_t i = 0; i < lim; ++i)
            if (text[i] != rhs[i]) return word(uint32_t(int32_t(text[i]) - int32_t(rhs[i])));
        return word(uint32_t(int32_t(text.size()) - int32_t(rhs.size())));
    }
    if (name == u"concat" && sig == u"(Ljava/lang/String;)Ljava/lang/String;" && args.size() == 2) {
        const uint32_t other = asRef(args[1]);
        if (!other) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const auto rhs = heap.string(other);
        if (rhs.empty()) return ref(self);
        return ref(heap.newString(text + rhs));
    }
    if (name == u"contains" && sig == u"(Ljava/lang/CharSequence;)Z" && args.size() == 2) {
        const uint32_t other = asRef(args[1]);
        if (!other) throw JavaException{u"Ljava/lang/NullPointerException;"};
        return word(text.find(charSequenceText(heap, other)) != std::u16string::npos ? 1u : 0u);
    }
    if (name == u"startsWith" && sig == u"(Ljava/lang/String;)Z" && args.size() == 2) {
        const uint32_t other = asRef(args[1]);
        if (!other) throw JavaException{u"Ljava/lang/NullPointerException;"};
        return word(text.starts_with(heap.string(other)) ? 1u : 0u);
    }
    if (name == u"startsWith" && sig == u"(Ljava/lang/String;I)Z" && args.size() == 3) {
        const uint32_t other = asRef(args[1]);
        if (!other) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const int32_t off = asInt(args[2]);
        const auto prefix = heap.string(other);
        if (off < 0 || size_t(off) > text.size()) return word(0);
        return word(std::u16string_view(text).substr(size_t(off)).starts_with(prefix) ? 1u : 0u);
    }
    if (name == u"endsWith" && sig == u"(Ljava/lang/String;)Z" && args.size() == 2) {
        const uint32_t other = asRef(args[1]);
        if (!other) throw JavaException{u"Ljava/lang/NullPointerException;"};
        return word(text.ends_with(heap.string(other)) ? 1u : 0u);
    }
    if (name == u"regionMatches" &&
        (sig == u"(ILjava/lang/String;II)Z" || sig == u"(ZILjava/lang/String;II)Z")) {
        const bool ignoreCase = (sig == u"(ZILjava/lang/String;II)Z");
        const size_t base = ignoreCase ? 2 : 1;
        if (args.size() != base + 4) return std::nullopt;
        const bool ic = ignoreCase && asInt(args[1]) != 0;
        const int32_t toffset = asInt(args[base]);
        const uint32_t otherRef = asRef(args[base + 1]);
        const int32_t ooffset = asInt(args[base + 2]);
        const int32_t len = asInt(args[base + 3]);
        if (!otherRef) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const auto other = heap.string(otherRef);
        if (toffset < 0 || ooffset < 0 ||
            int64_t(toffset) + len > int64_t(text.size()) ||
            int64_t(ooffset) + len > int64_t(other.size())) {
            return word(0);
        }
        for (int32_t i = 0; i < len; ++i) {
            char16_t a = text[size_t(toffset + i)];
            char16_t b = other[size_t(ooffset + i)];
            if (ic) {
                a = char16_t(JavaText::lower(JavaText::upper(uint32_t(a))));
                b = char16_t(JavaText::lower(JavaText::upper(uint32_t(b))));
            }
            if (a != b) return word(0);
        }
        return word(1);
    }
    if (name == u"indexOf" && sig == u"(I)I" && args.size() == 2) {
        const int32_t ch = asInt(args[1]);
        if (ch < 0 || ch > 0xffff) return word(uint32_t(-1));
        const auto pos = text.find(char16_t(ch));
        return word(pos == std::u16string::npos ? uint32_t(-1) : uint32_t(pos));
    }
    if (name == u"indexOf" && sig == u"(II)I" && args.size() == 3) {
        const int32_t ch = asInt(args[1]);
        const int32_t from = std::max(0, asInt(args[2]));
        if (ch < 0 || ch > 0xffff || size_t(from) >= text.size()) return word(uint32_t(-1));
        const auto pos = text.find(char16_t(ch), size_t(from));
        return word(pos == std::u16string::npos ? uint32_t(-1) : uint32_t(pos));
    }
    if (name == u"indexOf" && sig == u"(Ljava/lang/String;)I" && args.size() == 2) {
        const uint32_t other = asRef(args[1]);
        if (!other) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const auto pos = text.find(heap.string(other));
        return word(pos == std::u16string::npos ? uint32_t(-1) : uint32_t(pos));
    }
    if (name == u"indexOf" && sig == u"(Ljava/lang/String;I)I" && args.size() == 3) {
        const uint32_t other = asRef(args[1]);
        if (!other) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const int32_t from = std::max(0, asInt(args[2]));
        if (size_t(from) > text.size()) return word(uint32_t(-1));
        const auto pos = text.find(heap.string(other), size_t(from));
        return word(pos == std::u16string::npos ? uint32_t(-1) : uint32_t(pos));
    }
    if (name == u"lastIndexOf" && sig == u"(I)I" && args.size() == 2) {
        const int32_t ch = asInt(args[1]);
        if (ch < 0 || ch > 0xffff) return word(uint32_t(-1));
        const auto pos = text.rfind(char16_t(ch));
        return word(pos == std::u16string::npos ? uint32_t(-1) : uint32_t(pos));
    }
    if (name == u"lastIndexOf" && (sig == u"(Ljava/lang/String;)I" || sig == u"(Ljava/lang/String;I)I")) {
        const uint32_t other = asRef(args[1]);
        if (!other) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const int32_t from = args.size() == 3 ? asInt(args[2]) : int32_t(text.size());
        const auto pos = from < 0 ? std::u16string::npos : text.rfind(heap.string(other), size_t(from));
        return word(pos == std::u16string::npos ? uint32_t(-1) : uint32_t(pos));
    }
    if (name == u"lastIndexOf" && sig == u"(II)I" && args.size() == 3) {
        const int32_t ch = asInt(args[1]);
        const int32_t from = asInt(args[2]);
        if (ch < 0 || ch > 0xffff || from < 0 || text.empty()) return word(uint32_t(-1));
        const auto pos = text.rfind(char16_t(ch), size_t(from));
        return word(pos == std::u16string::npos ? uint32_t(-1) : uint32_t(pos));
    }
    if (name == u"substring" && sig == u"(I)Ljava/lang/String;" && args.size() == 2) {
        const int32_t begin = asInt(args[1]);
        if (begin < 0 || size_t(begin) > text.size())
            throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
        return ref(begin == 0 ? self : heap.newString(text.substr(size_t(begin))));
    }
    if ((name == u"substring" && sig == u"(II)Ljava/lang/String;") ||
        (name == u"subSequence" && sig == u"(II)Ljava/lang/CharSequence;")) {
        const int32_t begin = asInt(args[1]), end = asInt(args[2]);
        if (begin < 0 || end < begin || size_t(end) > text.size())
            throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
        return ref(heap.newString(text.substr(size_t(begin), size_t(end - begin))));
    }
    if (name == u"toCharArray" && sig == u"()[C") {
        const uint32_t arr = heap.array(u"[C", int32_t(text.size()));
        for (size_t i = 0; i < text.size(); ++i) heap.setElement(arr, int32_t(i), word(text[i]));
        return ref(arr);
    }
    if (name == u"getChars" && sig == u"(II[CI)V" && args.size() == 5) {
        const int32_t srcBegin = asInt(args[1]), srcEnd = asInt(args[2]), dstBegin = asInt(args[4]);
        const uint32_t dst = asRef(args[3]);
        if (!dst) throw JavaException{u"Ljava/lang/NullPointerException;"};
        if (srcBegin < 0 || srcEnd > int32_t(text.size()) || srcBegin > srcEnd || dstBegin < 0)
            throw JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
        for (int32_t i = srcBegin; i < srcEnd; ++i)
            heap.setElement(dst, dstBegin + (i - srcBegin), word(text[size_t(i)]));
        return Value{ValueKind::Void};
    }
    if (name == u"getBytes" && sig == u"(II[BI)V" && args.size() == 5) {   // the low half of each letter
        const int32_t from = asInt(args[1]), to = asInt(args[2]), at = asInt(args[4]);
        const uint32_t out = asRef(args[3]);
        if (from < 0 || to > int32_t(text.size()) || from > to) throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
        if (!out) throw JavaException{u"Ljava/lang/NullPointerException;"};
        if (at < 0 || int64_t(at) + to - from > int64_t(heap.length(out))) throw JavaException{u"Ljava/lang/ArrayIndexOutOfBoundsException;"};
        for (int32_t i = from; i < to; ++i) heap.setElement(out, at + (i - from), word(uint32_t(int32_t(int8_t(text[size_t(i)])))));
        return Value{ValueKind::Void};
    }
    if (name == u"trim" && sig == u"()Ljava/lang/String;") {
        size_t s = 0, e = text.size();
        while (s < e && text[s] <= 0x20) ++s;
        while (e > s && text[e - 1] <= 0x20) --e;
        return ref((s == 0 && e == text.size()) ? self : heap.newString(text.substr(s, e - s)));
    }
    if ((name == u"toLowerCase" || name == u"toUpperCase") && (sig == u"()Ljava/lang/String;" || sig == u"(Ljava/util/Locale;)Ljava/lang/String;")) {
        if (args.size() == 2 && !asRef(args[1])) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const std::string language = args.size() == 2 && languageOf_ ? languageOf_(asRef(args[1])) : std::string();
        auto changed = name == u"toLowerCase" ? JavaText::lower(text, language) : JavaText::upper(text, language);
        return ref(changed == text ? self : heap.newString(std::move(changed)));
    }
    if (name == u"replace" && sig == u"(CC)Ljava/lang/String;" && args.size() == 3) {
        const char16_t from = char16_t(args[1].bits), to = char16_t(args[2].bits);
        std::u16string out = text;
        for (auto& c : out) if (c == from) c = to;
        return ref(heap.newString(std::move(out)));
    }
    if (name == u"replace" && sig == u"(Ljava/lang/CharSequence;Ljava/lang/CharSequence;)Ljava/lang/String;" &&
        args.size() == 3) {
        const uint32_t targetRef = asRef(args[1]), replRef = asRef(args[2]);
        if (!targetRef || !replRef) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const auto target = charSequenceText(heap, targetRef);
        const auto repl = charSequenceText(heap, replRef);
        std::u16string out;
        if (target.empty()) {
            out += repl;
            for (char16_t c : text) { out.push_back(c); out += repl; }
        } else {
            size_t pos = 0;
            while (true) {
                const auto found = text.find(target, pos);
                if (found == std::u16string::npos) { out.append(text, pos, std::u16string::npos); break; }
                out.append(text, pos, found - pos);
                out += repl;
                pos = found + target.size();
            }
        }
        return ref(heap.newString(std::move(out)));
    }
    if (name == u"getBytes" && (sig == u"()[B" || sig == u"(Ljava/nio/charset/Charset;)[B" || sig == u"(Ljava/lang/String;)[B")) {
        const std::string bytes = TextCodec::encode(text, charsetIn(sig, args.back()));
        const uint32_t arr = heap.array(u"[B", int32_t(bytes.size()));
        for (size_t i = 0; i < bytes.size(); ++i)
            heap.setElement(arr, int32_t(i), word(uint32_t(int32_t(int8_t(bytes[i])))));
        return ref(arr);
    }
    return std::nullopt;
}

std::optional<Value> CoreLang::builderMethod(Heap& heap, std::u16string_view name,
                                             std::u16string_view sig, std::span<const Value> args) {
    if (args.empty()) return std::nullopt;
    const uint32_t self = asRef(args[0]);
    if (!self) throw JavaException{u"Ljava/lang/NullPointerException;"};

    if (name == u"<init>") {
        std::u16string initial;
        if (sig == u"(I)V" && args.size() == 2) {
            if (asInt(args[1]) < 0) throw JavaException{u"Ljava/lang/NegativeArraySizeException;"};
        } else if (sig == u"(Ljava/lang/String;)V" && args.size() == 2) {
            const uint32_t s = asRef(args[1]);
            if (!s) throw JavaException{u"Ljava/lang/NullPointerException;"};
            initial = heap.string(s);
        } else if (sig == u"(Ljava/lang/CharSequence;)V" && args.size() == 2) {
            const uint32_t s = asRef(args[1]);
            if (!s) throw JavaException{u"Ljava/lang/NullPointerException;"};
            initial = charSequenceText(heap, s);
        } else if (sig != u"()V") {
            return std::nullopt;
        }
        std::lock_guard lock(mutex_);
        builders_[self] = std::move(initial);
        return Value{ValueKind::Void};
    }

    // What append(x) and insert(at, x) put in, by the kind of x.
    const auto piece = [&](std::u16string_view kinds, size_t at) -> std::optional<std::u16string> {
        const auto chars = [&](uint32_t from, uint32_t count) {
            const uint32_t arr = asRef(args[at]);
            if (!arr) throw JavaException{u"Ljava/lang/NullPointerException;"};
            if (uint64_t(from) + count > heap.length(arr)) throw JavaException{u"Ljava/lang/ArrayIndexOutOfBoundsException;"};
            std::u16string out;
            out.reserve(count);
            for (uint32_t i = 0; i < count; ++i) out.push_back(char16_t(heap.element(arr, int32_t(from + i)).bits));
            return out;
        };
        if (kinds == u"Ljava/lang/String;" || kinds == u"Ljava/lang/CharSequence;" || kinds == u"Ljava/lang/StringBuffer;")
            return charSequenceText(heap, asRef(args[at]));
        if (kinds == u"Ljava/lang/Object;") return formatObject(heap, asRef(args[at]));
        if (kinds == u"Ljava/lang/CharSequence;II") {
            const auto all = charSequenceText(heap, asRef(args[at]));
            const int32_t start = asInt(args[at + 1]), end = asInt(args[at + 2]);
            if (start < 0 || end < start || size_t(end) > all.size()) throw JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
            return all.substr(size_t(start), size_t(end - start));
        }
        if (kinds == u"C") return std::u16string(1, char16_t(args[at].bits));
        if (kinds == u"I") return formatSignedLong(asInt(args[at]), 10);
        if (kinds == u"J") return formatSignedLong(asLong(args[at]), 10);
        if (kinds == u"F") return formatFloat(asFloat(args[at]));
        if (kinds == u"D") return formatDouble(asDouble(args[at]));
        if (kinds == u"Z") return (args[at].bits & 1u) ? u"true" : u"false";
        if (kinds == u"[C") return chars(0, asRef(args[at]) ? heap.length(asRef(args[at])) : 0);
        if (kinds == u"[CII") return chars(uint32_t(asInt(args[at + 1])), uint32_t(asInt(args[at + 2])));
        return std::nullopt;
    };
    const auto kinds = sig.substr(1, sig.find(u')') - 1);
    if (name == u"append") {
        const auto text = piece(kinds, 1);
        if (!text) return std::nullopt;
        std::lock_guard lock(mutex_);
        builders_[self] += *text;
        return ref(self);
    }
    if (name == u"appendCodePoint" && args.size() == 2) {
        const uint32_t c = uint32_t(args[1].bits);
        if (c > 0x10FFFF) throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
        std::lock_guard lock(mutex_);
        auto& buf = builders_[self];
        if (c >= 0x10000) { buf.push_back(char16_t(0xD7C0 + (c >> 10))); buf.push_back(char16_t(0xDC00 | (c & 0x3FF))); }
        else buf.push_back(char16_t(c));
        return ref(self);
    }
    if (name == u"insert" && kinds.starts_with(u'I') && args.size() >= 3) {
        const int32_t offset = asInt(args[1]);
        const auto text = piece(kinds.substr(1), 2);
        if (!text) return std::nullopt;
        std::lock_guard lock(mutex_);
        auto& buf = builders_[self];
        if (offset < 0 || size_t(offset) > buf.size())
            throw JavaException{kinds.starts_with(u"ILjava/lang/CharSequence") ? u"Ljava/lang/IndexOutOfBoundsException;" : u"Ljava/lang/StringIndexOutOfBoundsException;"};
        buf.insert(size_t(offset), *text);
        return ref(self);
    }

    std::lock_guard lock(mutex_);
    auto& buf = builders_[self];
    if (name == u"length" && sig == u"()I") return word(uint32_t(buf.size()));
    if (name == u"setLength" && sig == u"(I)V" && args.size() == 2) {
        const int32_t n = asInt(args[1]);
        if (n < 0) throw JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
        buf.resize(size_t(n), u'\0');
        return Value{ValueKind::Void};
    }
    if (name == u"charAt" && sig == u"(I)C" && args.size() == 2) {
        const int32_t i = asInt(args[1]);
        if (i < 0 || size_t(i) >= buf.size()) throw JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
        return word(buf[size_t(i)]);
    }
    if (name == u"setCharAt" && sig == u"(IC)V" && args.size() == 3) {
        const int32_t i = asInt(args[1]);
        if (i < 0 || size_t(i) >= buf.size()) throw JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
        buf[size_t(i)] = char16_t(args[2].bits);
        return Value{ValueKind::Void};
    }
    if (name == u"delete" && sig.starts_with(u"(II)") && args.size() == 3) {
        const int32_t start = asInt(args[1]);
        const int32_t end = std::min(asInt(args[2]), int32_t(buf.size()));
        if (start < 0 || size_t(start) > buf.size() || start > end)
            throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
        buf.erase(size_t(start), size_t(end - start));
        return ref(self);
    }
    if (name == u"replace" && sig.starts_with(u"(IILjava/lang/String;)") && args.size() == 4) {
        const int32_t start = asInt(args[1]), end = std::min(asInt(args[2]), int32_t(buf.size()));
        if (start < 0 || size_t(start) > buf.size() || start > end) throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
        if (!asRef(args[3])) throw JavaException{u"Ljava/lang/NullPointerException;"};
        buf.replace(size_t(start), size_t(end - start), heap.string(asRef(args[3])));
        return ref(self);
    }
    if (name == u"reverse") {
        std::reverse(buf.begin(), buf.end());
        for (size_t i = 0; i + 1 < buf.size(); ++i)   // a pair stays a pair
            if ((buf[i] & 0xFC00) == 0xDC00 && (buf[i + 1] & 0xFC00) == 0xD800) { std::swap(buf[i], buf[i + 1]); ++i; }
        return ref(self);
    }
    if (name == u"capacity" && sig == u"()I") return word(uint32_t(std::max<size_t>(buf.capacity(), 16)));
    if (name == u"ensureCapacity" && sig == u"(I)V" && args.size() == 2) {
        if (const int32_t least = asInt(args[1]); least > 0 && least < 1 << 24 && size_t(least) > buf.capacity()) buf.reserve(size_t(least));
        return Value{ValueKind::Void};
    }
    if (name == u"trimToSize" && sig == u"()V") { buf.shrink_to_fit(); return Value{ValueKind::Void}; }
    if (name == u"deleteCharAt" && sig.starts_with(u"(I)") && args.size() == 2) {
        const int32_t i = asInt(args[1]);
        if (i < 0 || size_t(i) >= buf.size()) throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
        buf.erase(size_t(i), 1);
        return ref(self);
    }
    if (name == u"substring" && sig == u"(I)Ljava/lang/String;" && args.size() == 2) {
        const int32_t start = asInt(args[1]);
        if (start < 0 || size_t(start) > buf.size()) throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
        return ref(heap.newString(buf.substr(size_t(start))));
    }
    if (((name == u"substring" && sig == u"(II)Ljava/lang/String;") || (name == u"subSequence" && sig == u"(II)Ljava/lang/CharSequence;")) && args.size() == 3) {
        const int32_t start = asInt(args[1]), end = asInt(args[2]);
        if (start < 0 || end < start || size_t(end) > buf.size())
            throw JavaException{u"Ljava/lang/StringIndexOutOfBoundsException;"};
        return ref(heap.newString(buf.substr(size_t(start), size_t(end - start))));
    }
    if (name == u"toString" && sig == u"()Ljava/lang/String;")
        return ref(heap.newString(buf));
    // What only reads is the same as with a string: indexOf, lastIndexOf, getChars, codePointAt and so on.
    if (name == u"indexOf" || name == u"lastIndexOf" || name == u"getChars") {
        std::vector<Value> same(args.begin(), args.end());
        same[0] = ref(heap.newString(buf));
        return stringMethod(heap, name, sig, false, same);
    }
    return std::nullopt;
}

std::u16string CoreLang::signatureOf(std::u16string_view owner, std::u16string_view name, std::u16string_view params) {
    const std::u16string key = std::u16string(name) + std::u16string(params);
    const auto known = [&](std::initializer_list<std::pair<std::u16string_view, std::u16string_view>> all) -> std::u16string {
        for (const auto& [method, returns] : all) if (method == key) return std::u16string(params) + std::u16string(returns);
        return {};
    };
    constexpr std::u16string_view kText = u"Ljava/lang/String;";
    if (owner == kText) {
        if (name == u"valueOf" && params.size() == 3 && std::u16string_view(u"ZCIJFD").find(params[1]) != std::u16string_view::npos) return std::u16string(params) + std::u16string(kText);
        return known({{u"valueOf(Ljava/lang/Object;)", kText}, {u"length()", u"I"}, {u"charAt(I)", u"C"}, {u"toString()", kText}, {u"trim()", kText}, {u"isEmpty()", u"Z"},
                      {u"toLowerCase()", kText}, {u"toUpperCase()", kText}, {u"substring(I)", kText}, {u"substring(II)", kText}, {u"concat(Ljava/lang/String;)", kText},
                      {u"indexOf(Ljava/lang/String;)", u"I"}, {u"startsWith(Ljava/lang/String;)", u"Z"}, {u"endsWith(Ljava/lang/String;)", u"Z"}, {u"equals(Ljava/lang/Object;)", u"Z"},
                      {u"compareTo(Ljava/lang/String;)", u"I"}, {u"hashCode()", u"I"}, {u"getBytes()", u"[B"}, {u"toCharArray()", u"[C"},
                      {u"format(Ljava/lang/String;[Ljava/lang/Object;)", kText}});
    }
    static constexpr struct { std::u16string_view box, word; char16_t letter; } kBoxes[] = {
        {u"Ljava/lang/Integer;", u"Int", u'I'}, {u"Ljava/lang/Long;", u"Long", u'J'}, {u"Ljava/lang/Float;", u"Float", u'F'}, {u"Ljava/lang/Double;", u"Double", u'D'},
        {u"Ljava/lang/Short;", u"Short", u'S'}, {u"Ljava/lang/Byte;", u"Byte", u'B'}, {u"Ljava/lang/Boolean;", u"Boolean", u'Z'}, {u"Ljava/lang/Character;", u"Char", u'C'}};
    for (const auto& box : kBoxes) {
        if (owner != box.box) continue;
        const std::u16string letter(1, box.letter);
        if (key == u"valueOf(" + letter + u")") return std::u16string(params) + std::u16string(owner);
        if (key == u"toString(" + letter + u")") return std::u16string(params) + std::u16string(kText);
        if (box.letter == u'C') return known({{u"charValue()", u"C"}, {u"toString()", kText}, {u"hashCode()", u"I"}, {u"equals(Ljava/lang/Object;)", u"Z"}});
        if (key == u"valueOf(Ljava/lang/String;)") return std::u16string(params) + std::u16string(owner);
        if (key == u"parse" + std::u16string(box.word) + u"(Ljava/lang/String;)") return std::u16string(params) + letter;
        if (box.letter == u'Z') return known({{u"booleanValue()", u"Z"}, {u"toString()", kText}, {u"hashCode()", u"I"}, {u"equals(Ljava/lang/Object;)", u"Z"}});
        return known({{u"intValue()", u"I"}, {u"longValue()", u"J"}, {u"floatValue()", u"F"}, {u"doubleValue()", u"D"}, {u"shortValue()", u"S"}, {u"byteValue()", u"B"},
                      {u"toString()", kText}, {u"hashCode()", u"I"}, {u"equals(Ljava/lang/Object;)", u"Z"}});
    }
    return known({{u"toString()", kText}, {u"hashCode()", u"I"}, {u"equals(Ljava/lang/Object;)", u"Z"}, {u"getClass()", u"Ljava/lang/Class;"}});
}

std::span<const std::pair<std::u16string_view, std::u16string_view>> CoreLang::systemProperties() {
    static constexpr std::pair<std::u16string_view, std::u16string_view> kAll[] = {
        {u"java.runtime.name", u"Android Runtime"},
        {u"java.vm.name", u"Dalvik"},
        {u"java.vm.version", u"2.1.0"},   // the first that runs all of a game's classes*.dex itself: MultiDex has nothing to do
        {u"java.vendor", u"The Android Project"},
        {u"java.version", u"0"},
        {u"java.specification.version", u"0.9"},
        {u"os.name", u"Linux"},
        {u"os.arch", u"armv7l"},
        {u"os.version", u"5.10"},
        {u"user.name", u"android"},
        {u"user.home", u"/"},
        {u"user.dir", u"/"},
        {u"java.io.tmpdir", u"/tmp"},
        {u"file.separator", u"/"},
        {u"path.separator", u":"},
        {u"line.separator", u"\n"},
    };
    return kAll;
}

std::optional<Value> CoreLang::systemMethod(Heap& heap, std::u16string_view name,
                                            std::u16string_view sig, bool isStatic,
                                            std::span<const Value> args) {
    if (!isStatic) return std::nullopt;
    if (name == u"arraycopy" && sig == u"(Ljava/lang/Object;ILjava/lang/Object;II)V" && args.size() == 5) {
        const uint32_t src = asRef(args[0]), dst = asRef(args[2]);
        if (!src || !dst) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const auto srcType = heap.typeOf(src), dstType = heap.typeOf(dst);
        if (!srcType.starts_with(u'[') || !dstType.starts_with(u'['))
            throw JavaException{u"Ljava/lang/ArrayStoreException;"};
        const bool srcPrim = srcType.size() == 2 && srcType[1] != u'L' && srcType[1] != u'[';
        const bool dstPrim = dstType.size() == 2 && dstType[1] != u'L' && dstType[1] != u'[';
        if (srcPrim != dstPrim || (srcPrim && srcType != dstType))
            throw JavaException{u"Ljava/lang/ArrayStoreException;"};
        const int32_t srcPos = asInt(args[1]), dstPos = asInt(args[3]), count = asInt(args[4]);
        const int64_t srcLen = int64_t(heap.length(src)), dstLen = int64_t(heap.length(dst));
        if (srcPos < 0 || dstPos < 0 || count < 0 ||
            int64_t(srcPos) + int64_t(count) > srcLen || int64_t(dstPos) + int64_t(count) > dstLen)
            throw JavaException{u"Ljava/lang/ArrayIndexOutOfBoundsException;"};
        if (src == dst && dstPos > srcPos && dstPos < srcPos + count) {
            for (int32_t i = count - 1; i >= 0; --i)
                heap.setElement(dst, dstPos + i, heap.element(src, srcPos + i));
        } else {
            for (int32_t i = 0; i < count; ++i)
                heap.setElement(dst, dstPos + i, heap.element(src, srcPos + i));
        }
        return Value{ValueKind::Void};
    }
    if (name == u"currentTimeMillis" && sig == u"()J") {
        const int64_t ns = nowNs_ ? nowNs_() : std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        return wide(uint64_t(ns / 1'000'000));
    }
    if (name == u"nanoTime" && sig == u"()J") {
        return wide(uint64_t(GuestClock::nowNs()));
    }
    if (name == u"identityHashCode" && sig == u"(Ljava/lang/Object;)I" && args.size() == 1)
        return word(asRef(args[0]));
    if (name == u"getSecurityManager" && sig == u"()Ljava/lang/SecurityManager;")
        return ref(0);
    if (name == u"gc" && sig == u"()V")
        return Value{ValueKind::Void};
    if (name == u"lineSeparator") return ref(heap.newString(u"\n"));
    if (name == u"mapLibraryName" && args.size() == 1) {
        if (!asRef(args[0])) throw JavaException{u"Ljava/lang/NullPointerException;"};
        return ref(heap.newString(u"lib" + heap.string(asRef(args[0])) + u".so"));
    }
    if (name == u"runFinalization") return Value{ValueKind::Void};
    return std::nullopt;
}

std::optional<Value> CoreLang::enumMethod(Heap& heap, std::u16string_view name,
                                          std::u16string_view sig, std::span<const Value> args) {
    if (args.empty()) return std::nullopt;
    const uint32_t self = asRef(args[0]);
    if (!self) throw JavaException{u"Ljava/lang/NullPointerException;"};
    if (name == u"<init>" && sig == u"(Ljava/lang/String;I)V" && args.size() == 3) {
        std::lock_guard lock(mutex_);
        enums_[self] = {asRef(args[1]), asInt(args[2])};
        return Value{ValueKind::Void};
    }
    std::lock_guard lock(mutex_);
    const auto it = enums_.find(self);
    const EnumData data = it != enums_.end() ? it->second : EnumData{};
    if (name == u"name" && sig == u"()Ljava/lang/String;") return ref(data.nameRef);
    if (name == u"toString" && sig == u"()Ljava/lang/String;") return ref(data.nameRef);
    if (name == u"ordinal" && sig == u"()I") return word(uint32_t(data.ordinal));
    if (name == u"compareTo" && (sig == u"(Ljava/lang/Enum;)I" || sig == u"(Ljava/lang/Object;)I") && args.size() == 2) {
        const uint32_t other = asRef(args[1]);
        if (!other) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const auto oit = enums_.find(other);
        const int32_t otherOrd = oit != enums_.end() ? oit->second.ordinal : 0;
        return word(uint32_t(data.ordinal - otherOrd));
    }
    if (name == u"equals" && sig == u"(Ljava/lang/Object;)Z" && args.size() == 2)
        return word(self == asRef(args[1]) ? 1u : 0u);
    if (name == u"hashCode" && sig == u"()I") return word(self);
    return std::nullopt;
}

void CoreLang::madeHere(uint32_t throwable, uint32_t message) {
    std::lock_guard lock(mutex_);
    auto& data = throwables_[throwable];
    data.places = callers(40);
    data.messageRef = message;
}
std::vector<Place> CoreLang::placesOf(uint32_t throwable) {
    std::lock_guard lock(mutex_);
    const auto it = throwables_.find(throwable);
    return it == throwables_.end() ? std::vector<Place>{} : it->second.places;
}

std::optional<Value> CoreLang::throwableMethod(Heap& heap, std::u16string_view name,
                                               std::u16string_view sig, std::span<const Value> args) {
    if (args.empty()) return std::nullopt;
    const uint32_t self = asRef(args[0]);
    if (!self) throw JavaException{u"Ljava/lang/NullPointerException;"};
    std::lock_guard lock(mutex_);
    auto& data = throwables_[self];
    if (name == u"fillInStackTrace") { data.places = callers(40); return ref(self); }
    if (name == u"<init>") {
        data.places = callers(40);
        if (sig == u"()V") return Value{ValueKind::Void};
        if (sig == u"(Ljava/lang/String;)V" && args.size() == 2) {
            data.messageRef = asRef(args[1]);
            return Value{ValueKind::Void};
        }
        if (sig == u"(Ljava/lang/Throwable;)V" && args.size() == 2) {
            data.causeRef = asRef(args[1]);
            data.causeSet = true;
            return Value{ValueKind::Void};
        }
        if (sig == u"(Ljava/lang/String;Ljava/lang/Throwable;)V" && args.size() == 3) {
            data.messageRef = asRef(args[1]);
            data.causeRef = asRef(args[2]);
            data.causeSet = true;
            return Value{ValueKind::Void};
        }
        if (sig == u"(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)V" && args.size() == 4) {
            data.messageRef = asRef(args[1]);
            return Value{ValueKind::Void};
        }
        if (sig == u"(Ljava/lang/Object;)V" && args.size() == 2) {
            const uint32_t obj = asRef(args[1]);
            if (obj && heap.assignable(heap.typeOf(obj), u"Ljava/lang/Throwable;")) {
                data.causeRef = obj;
                data.causeSet = true;
            }
            if (obj) {
                mutex_.unlock();
                const auto msg = formatObject(heap, obj);
                mutex_.lock();
                throwables_[self].messageRef = heap.newString(msg);
            }
            return Value{ValueKind::Void};
        }
        if ((sig == u"(Z)V" || sig == u"(C)V" || sig == u"(I)V" || sig == u"(J)V" ||
             sig == u"(F)V" || sig == u"(D)V") && args.size() == 2) {
            return Value{ValueKind::Void};
        }
        return std::nullopt;
    }
    if (name == u"getMessage" && sig == u"()Ljava/lang/String;") return ref(data.messageRef);
    if (name == u"getCause" && sig == u"()Ljava/lang/Throwable;") return ref(data.causeRef);
    if (name == u"getTargetException") return ref(data.causeRef);
    if (name == u"initCause" && sig == u"(Ljava/lang/Throwable;)Ljava/lang/Throwable;" && args.size() == 2) {
        if (data.causeSet) throw JavaException{u"Ljava/lang/IllegalStateException;"};
        const uint32_t cause = asRef(args[1]);
        if (cause == self) throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
        data.causeRef = cause;
        data.causeSet = true;
        return ref(self);
    }
    if (name == u"addSuppressed" && sig == u"(Ljava/lang/Throwable;)V") return Value{ValueKind::Void};
    if (name == u"getLocalizedMessage" && sig == u"()Ljava/lang/String;") return ref(data.messageRef);
    // The bridge has the real two: these are for a machine without one.
    if (name == u"printStackTrace") return Value{ValueKind::Void};
    if (name == u"getStackTrace") return ref(heap.array(u"[Ljava/lang/StackTraceElement;", 0));
    if (name == u"toString" && sig == u"()Ljava/lang/String;") {
        std::u16string out = heap.typeOf(self);
        if (out.size() > 2 && out.front() == u'L' && out.back() == u';') out = out.substr(1, out.size() - 2);
        for (auto& c : out) if (c == u'/') c = u'.';
        if (data.messageRef) {
            out += u": ";
            out += heap.string(data.messageRef);
        }
        return ref(heap.newString(std::move(out)));
    }
    return std::nullopt;
}

std::optional<Value> CoreLang::invoke(Heap& heap, std::u16string_view owner, std::u16string_view name,
                                      std::u16string_view signature, bool isStatic,
                                      std::span<const Value> args) {
    // Some games' compilers write Object.clone() for an array too: each enum's values() does it.
    if (!isStatic && name == u"clone" && signature == u"()Ljava/lang/Object;" && !args.empty() &&
        (owner.starts_with(u'[') || (owner == u"Ljava/lang/Object;" && asRef(args[0]) && heap.typeOf(asRef(args[0])).starts_with(u'[')))) {
        const uint32_t self = asRef(args[0]);
        if (!self) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const auto type = heap.typeOf(self);
        const int32_t len = int32_t(heap.length(self));
        const uint32_t copy = heap.array(type, len);
        for (int32_t i = 0; i < len; ++i) heap.setElement(copy, i, heap.element(self, i));
        return ref(copy);
    }
    if (!isStatic && owner == u"Ljava/lang/CharSequence;" && !args.empty()) {
        const uint32_t self = asRef(args[0]);
        if (!self) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const std::u16string text = charSequenceText(heap, self);
        if (name == u"length" && signature == u"()I") return word(uint32_t(text.size()));
        if (name == u"charAt" && signature == u"(I)C" && args.size() == 2) {
            const int32_t idx = asInt(args[1]);
            if (idx < 0 || size_t(idx) >= text.size()) throw JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
            return word(text[size_t(idx)]);
        }
        if (name == u"subSequence" && signature == u"(II)Ljava/lang/CharSequence;" && args.size() == 3) {
            const int32_t s = asInt(args[1]), e = asInt(args[2]);
            if (s < 0 || e < s || size_t(e) > text.size()) throw JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
            return ref(heap.newString(text.substr(size_t(s), size_t(e - s))));
        }
        if (name == u"toString" && signature == u"()Ljava/lang/String;")
            return ref(heap.newString(text));
    }
    if (!isStatic && owner == u"Ljava/lang/Comparable;" && name == u"compareTo" &&
        signature == u"(Ljava/lang/Object;)I" && args.size() == 2) {
        const uint32_t self = asRef(args[0]);
        if (!self) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const auto actual = heap.typeOf(self);
        if (actual == u"Ljava/lang/String;") return stringMethod(heap, name, signature, false, args);
        if (isBoxedClass(actual)) return boxedMethod(heap, actual, name, signature, false, args);
        if (actual == u"Ljava/lang/Enum;" || heap.assignable(actual, u"Ljava/lang/Enum;"))
            return enumMethod(heap, name, signature, args);
        return std::nullopt;
    }
    if (isBoxedClass(owner)) return boxedMethod(heap, owner, name, signature, isStatic, args);
    if (owner == u"Ljava/lang/String;") return stringMethod(heap, name, signature, isStatic, args);
    if (!isStatic && owner == u"Ljava/lang/Appendable;" && name == u"append" && !args.empty() && asRef(args[0])) {
        const auto& actual = heap.typeOf(asRef(args[0]));
        if (actual == u"Ljava/lang/StringBuilder;" || actual == u"Ljava/lang/StringBuffer;") return builderMethod(heap, name, signature, args);
    }
    if (!isStatic && (owner == u"Ljava/lang/StringBuilder;" || owner == u"Ljava/lang/StringBuffer;"))
        return builderMethod(heap, name, signature, args);
    if (owner == u"Ljava/lang/System;") return systemMethod(heap, name, signature, isStatic, args);
    if (owner == u"Ljava/lang/Runtime;") {
        if (isStatic && name == u"getRuntime" && signature == u"()Ljava/lang/Runtime;") {
            std::lock_guard lock(mutex_);
            if (!runtimeSingleton_) runtimeSingleton_ = heap.object(u"Ljava/lang/Runtime;");
            return ref(runtimeSingleton_);
        }
        if (!isStatic && name == u"availableProcessors" && signature == u"()I") {
            const unsigned n = std::thread::hardware_concurrency();
            return word(n ? n : 1u);
        }
        if (!isStatic && name == u"maxMemory" && signature == u"()J") return wide(512ull << 20);
        if (!isStatic && name == u"totalMemory" && signature == u"()J") return wide(128ull << 20);
        if (!isStatic && name == u"freeMemory" && signature == u"()J") return wide(64ull << 20);
        if (!isStatic && name == u"gc" && signature == u"()V") return Value{ValueKind::Void};
        return std::nullopt;
    }
    if (!isStatic && owner == u"Ljava/lang/Enum;") return enumMethod(heap, name, signature, args);
    if (!isStatic && isThrowableClass(owner)) return throwableMethod(heap, name, signature, args);
    if (!isStatic && owner == u"Ljava/lang/Object;" && !args.empty()) {
        const uint32_t self = asRef(args[0]);
        if (!self) throw JavaException{u"Ljava/lang/NullPointerException;"};
        const auto actual = heap.typeOf(self);
        if (actual == u"Ljava/lang/String;") {
            if (auto r = stringMethod(heap, name, signature, false, args)) return r;
        } else if (isBoxedClass(actual)) {
            if (auto r = boxedMethod(heap, actual, name, signature, false, args)) return r;
        }
        if (name == u"equals" && signature == u"(Ljava/lang/Object;)Z" && args.size() == 2)
            return word(self == asRef(args[1]) ? 1u : 0u);
        if (name == u"hashCode" && signature == u"()I") return word(self);
        if (name == u"toString" && signature == u"()Ljava/lang/String;")
            return ref(heap.newString(plainText(heap, self)));
        if ((name == u"notify" || name == u"notifyAll") && signature == u"()V") {
            heap.notify(self, name == u"notifyAll");
            return Value{ValueKind::Void};
        }
        if (name == u"wait" && (signature == u"()V" || signature == u"(J)V" || signature == u"(JI)V")) {
            const int64_t ms = args.size() >= 2 ? std::bit_cast<int64_t>(args[1].bits) : 0;
            const int32_t ns = args.size() >= 3 ? asInt(args[2]) : 0;
            heap.wait(self, ms, ns);
            return Value{ValueKind::Void};
        }
    }
    return std::nullopt;
}

} // namespace Hydrogen::Runtime::Android::Dex
