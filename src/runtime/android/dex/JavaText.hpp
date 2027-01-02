// Numbers and letters as Java writes them: Double.toString, Character's kinds, upper and lower case, String.format.
#pragma once
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace Hydrogen::Runtime::Android::Dex::JavaText {

std::string toUtf8(std::u16string_view text);
std::u16string fromUtf8(std::string_view text);

// The shortest digits that read back as the same number; 1.0E10 from ten million on and below a thousandth.
std::u16string number(double value);
std::u16string number(float value);
// Throws NumberFormatException for what isn't a number.
double parse(std::u16string_view text);
int64_t toLong(double value);    // as a cast does in Java: the nearest that fits, and 0 for what isn't a number
int32_t toInt(double value);

int kind(uint32_t codePoint);    // Character.getType()
uint32_t upper(uint32_t codePoint);
uint32_t lower(uint32_t codePoint);
bool isLetter(uint32_t codePoint);
bool isSpace(uint32_t codePoint);        // isSpaceChar
bool isWhitespace(uint32_t codePoint);
int digit(uint32_t codePoint, int radix);
int numericValue(uint32_t codePoint);
std::u16string upper(std::u16string_view text, std::string_view language = {});
std::u16string lower(std::u16string_view text, std::string_view language = {});

// What String.format gets for one %: nothing for null.
struct Argument {
    enum class Kind { Null, Int, Long, Short, Byte, Char, Float, Double, Bool, Other } kind = Kind::Null;
    uint64_t bits = 0;
    std::function<std::u16string()> text;   // String.valueOf(it)
    std::function<int32_t()> hash;
    std::function<std::optional<int64_t>()> millis;   // of a Date or a Calendar
};
std::u16string format(std::u16string_view pattern, uint32_t count, const std::function<Argument(uint32_t)>& argument);

} // namespace Hydrogen::Runtime::Android::Dex::JavaText
