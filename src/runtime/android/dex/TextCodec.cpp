#include "runtime/android/dex/TextCodec.hpp"
#include "runtime/android/dex/JavaText.hpp"
#include <algorithm>
#include <array>
#include <utility>

namespace Hydrogen::Runtime::Android::Dex::TextCodec {
namespace {

constexpr char16_t kBad = 0xfffd;

// windows-1252's 0x80 to 0x9f. The rest of it is ISO-8859-1's.
constexpr std::array<char16_t, 32> kWindows{0x20ac, 0xfffd, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021, 0x02c6, 0x2030, 0x0160,
                                            0x2039, 0x0152, 0xfffd, 0x017d, 0xfffd, 0xfffd, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022,
                                            0x2013, 0x2014, 0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0xfffd, 0x017e, 0x0178};
// Where ISO-8859-15 isn't ISO-8859-1.
constexpr std::array<std::pair<uint8_t, char16_t>, 8> kLatin9{{{0xa4, 0x20ac}, {0xa6, 0x160}, {0xa8, 0x161}, {0xb4, 0x17d},
                                                                {0xb8, 0x17e}, {0xbc, 0x152}, {0xbd, 0x153}, {0xbe, 0x178}}};

constexpr std::pair<std::string_view, std::string_view> kNames[]{
    {"utf-8", "UTF-8"}, {"utf8", "UTF-8"}, {"utf_8", "UTF-8"}, {"unicode-1-1-utf-8", "UTF-8"},
    {"us-ascii", "US-ASCII"}, {"ascii", "US-ASCII"}, {"iso646-us", "US-ASCII"}, {"646", "US-ASCII"}, {"ansi_x3.4-1968", "US-ASCII"},
    {"iso-8859-1", "ISO-8859-1"}, {"iso8859-1", "ISO-8859-1"}, {"iso8859_1", "ISO-8859-1"}, {"iso_8859-1", "ISO-8859-1"}, {"iso_8859_1", "ISO-8859-1"}, {"latin1", "ISO-8859-1"}, {"l1", "ISO-8859-1"}, {"8859_1", "ISO-8859-1"}, {"cp819", "ISO-8859-1"},
    {"iso-8859-15", "ISO-8859-15"}, {"iso8859-15", "ISO-8859-15"}, {"iso8859_15", "ISO-8859-15"}, {"iso_8859-15", "ISO-8859-15"}, {"latin9", "ISO-8859-15"},
    {"windows-1252", "windows-1252"}, {"cp1252", "windows-1252"},
    {"utf-16", "UTF-16"}, {"utf16", "UTF-16"}, {"utf_16", "UTF-16"}, {"unicode", "UTF-16"},
    {"utf-16be", "UTF-16BE"}, {"utf_16be", "UTF-16BE"}, {"x-utf-16be", "UTF-16BE"}, {"unicodebigunmarked", "UTF-16BE"},
    {"utf-16le", "UTF-16LE"}, {"utf_16le", "UTF-16LE"}, {"x-utf-16le", "UTF-16LE"}, {"unicodelittleunmarked", "UTF-16LE"},
    {"utf-32", "UTF-32"}, {"utf_32", "UTF-32"}, {"utf-32be", "UTF-32BE"}, {"utf_32be", "UTF-32BE"}, {"utf-32le", "UTF-32LE"}, {"utf_32le", "UTF-32LE"}};

// Android has tables for these. Here they are UTF-8, so that what a game writes comes back whole; JniBridge says so in the log.
constexpr std::string_view kWithoutTable[]{"Big5", "EUC-JP", "EUC-KR", "GB18030", "GB2312", "GBK", "KOI8-R", "Shift_JIS", "ISO-8859-2", "ISO-8859-5",
                                           "ISO-8859-7", "ISO-8859-9", "windows-1250", "windows-1251", "windows-1253", "windows-1254"};

std::string lower(std::string_view text) {
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
    return out;
}

bool isUtf8(std::string_view charset) { return charset == "UTF-8" || !hasTable(charset); }

// The character of a byte above 0x7f in one of the sets of one byte.
char16_t letter(uint8_t byte, std::string_view charset) {
    if (charset == "US-ASCII") return kBad;
    if (charset == "windows-1252" && byte < 0xa0) return kWindows[byte - 0x80];
    if (charset == "ISO-8859-15")
        for (const auto& [at, c] : kLatin9)
            if (at == byte) return c;
    return byte;
}

// A character of UTF-8 at `at`. The first byte tells how long it is and where the second one may lie; what doesn't go on
// like that is one bad character, and the next begins there, as Android's own has it. False if its end is missing.
bool utf8(std::string_view in, size_t& at, char32_t& out) {
    const auto byte = [&](size_t i) { return uint8_t(in[i]); };
    const uint8_t first = byte(at);
    if (first < 0x80) { out = first; ++at; return true; }
    const unsigned more = first >= 0xc2 && first < 0xe0 ? 1 : (first & 0xf0) == 0xe0 ? 2 : first >= 0xf0 && first < 0xf5 ? 3 : 0;
    uint8_t low = first == 0xe0 ? 0xa0 : first == 0xf0 ? 0x90 : 0x80, high = first == 0xf4 ? 0x8f : 0xbf;
    out = more ? first & (0x3f >> more) : kBad;
    size_t i = at + 1;
    for (unsigned n = 0; n < more; ++n, ++i, low = 0x80, high = 0xbf) {
        if (i == in.size()) return false;
        if (byte(i) < low || byte(i) > high) { out = kBad; break; }
        out = out << 6 | (byte(i) & 0x3f);
    }
    if ((out & ~0x7ffu) == 0xd800) out = kBad;   // half a pair
    at = i;
    return true;
}

} // namespace

std::string nameOf(std::string_view charset) {
    const std::string low = lower(charset);
    for (const auto& [name, own] : kNames)
        if (name == low) return std::string(own);
    for (const auto name : kWithoutTable)
        if (lower(name) == low) return std::string(name);
    return {};
}

std::string namesOf(std::string_view charset) {
    std::string out;
    std::string_view last;
    for (const auto& [name, own] : kNames) {
        if (charset.empty() ? own == last : own != charset) continue;
        out += (out.empty() ? "" : " ") + std::string(charset.empty() ? own : name);
        last = own;
    }
    return out;
}

bool hasTable(std::string_view charset) { return std::ranges::find(kWithoutTable, charset) == std::end(kWithoutTable); }

std::string encode(std::u16string_view text, std::string_view charset) {
    if (isUtf8(charset)) return JavaText::toUtf8(text);
    std::string out;
    if (charset.starts_with("UTF-16")) {
        const bool little = charset == "UTF-16LE";
        const auto put = [&](char16_t c) { out += char(little ? c & 255 : c >> 8); out += char(little ? c >> 8 : c & 255); };
        if (charset == "UTF-16") put(0xfeff);
        for (const char16_t c : text) put(c);
        return out;
    }
    if (charset.starts_with("UTF-32")) {
        const auto put = [&](uint32_t c) { for (int i = 0; i < 4; ++i) out += char(c >> 8 * (charset == "UTF-32LE" ? i : 3 - i)); };
        for (size_t i = 0; i < text.size(); ++i) {
            const uint32_t c = text[i];
            const bool pair = (c & 0xfc00) == 0xd800 && i + 1 < text.size() && (text[i + 1] & 0xfc00) == 0xdc00;
            put(pair ? 0x10000 + ((c & 0x3ff) << 10) + (text[++i] & 0x3ff) : (c & 0xf800) == 0xd800 ? uint32_t(kBad) : c);
        }
        return out;
    }
    for (size_t i = 0; i < text.size(); ++i) {
        const char16_t c = text[i];
        char made = c < 0x80 ? char(c) : '?';
        if (c >= 0x80 && charset != "US-ASCII")
            for (unsigned byte = 0x80; byte < 0x100; ++byte)
                if (c != kBad && letter(uint8_t(byte), charset) == c) { made = char(byte); break; }
        out += made;
        if ((c & 0xfc00) == 0xd800 && i + 1 < text.size() && (text[i + 1] & 0xfc00) == 0xdc00) ++i;   // a pair is one character
    }
    return out;
}

std::u16string decode(std::string_view bytes, std::string_view charset, bool start, bool last, size_t* used) {
    std::u16string out;
    size_t at = 0;
    if (isUtf8(charset)) {
        out.reserve(bytes.size());
        while (at < bytes.size()) {
            char32_t c = 0;
            if (!utf8(bytes, at, c)) {
                if (!last) break;
                out += kBad;
                at = bytes.size();
            } else if (c > 0xffff) {
                out += char16_t(0xd7c0 + (c >> 10));
                out += char16_t(0xdc00 + (c & 1023));
            } else out += char16_t(c);
        }
    } else if (charset.starts_with("UTF-16")) {
        // UTF-16 begins with a mark of its byte order; the big end is first if it doesn't. A reader that goes on with the
        // little end first says so with "UTF-16LE".
        bool little = charset == "UTF-16LE";
        if (charset == "UTF-16" && start && bytes.size() >= 2) {
            const auto mark = uint16_t(uint8_t(bytes[0]) << 8 | uint8_t(bytes[1]));
            little = mark == 0xfffe;
            if (mark == 0xfeff || little) at = 2;
        }
        for (; at + 1 < bytes.size(); at += 2) {
            const uint8_t a = uint8_t(bytes[at]), b = uint8_t(bytes[at + 1]);
            out += char16_t(little ? a | b << 8 : a << 8 | b);
        }
        if (at < bytes.size() && last) { out += kBad; at = bytes.size(); }
    } else if (charset.starts_with("UTF-32")) {
        const auto read = [&](bool little) {
            uint32_t c = 0;
            for (size_t i = 0; i < 4; ++i) c |= uint32_t(uint8_t(bytes[at + i])) << 8 * (little ? i : 3 - i);
            return c;
        };
        bool little = charset == "UTF-32LE";
        if (start && bytes.size() >= 4) {
            if (charset == "UTF-32") little = read(true) == 0xfeff;
            if (read(little) == 0xfeff) at = 4;
        }
        for (; at + 4 <= bytes.size(); at += 4) {
            const uint32_t c = read(little);
            if (c > 0x10ffff || (c & 0xfffff800) == 0xd800) { out += kBad; continue; }
            if (c > 0xffff) out += char16_t(0xd7c0 + (c >> 10));
            out += c > 0xffff ? char16_t(0xdc00 | (c & 0x3ff)) : char16_t(c);
        }
        if (at < bytes.size() && last) { out += kBad; at = bytes.size(); }
    } else {
        out.reserve(bytes.size());
        for (const char c : bytes) out += uint8_t(c) < 0x80 ? char16_t(c) : letter(uint8_t(c), charset);
        at = bytes.size();
    }
    if (used) *used = at;
    return out;
}

} // namespace Hydrogen::Runtime::Android::Dex::TextCodec
