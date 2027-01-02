#pragma once
// Between Java's characters and the bytes of a character set, for String, InputStreamReader and OutputStreamWriter.
#include <cstdint>
#include <string>
#include <string_view>

namespace Hydrogen::Runtime::Android::Dex::TextCodec {

// The character set's own name for any of its names ("latin1" is "ISO-8859-1"). Empty if it isn't known.
std::string nameOf(std::string_view charset);
std::string namesOf(std::string_view charset);   // all its names, or with "" the own names of all sets
bool hasTable(std::string_view charset);   // if not, it is treated as UTF-8
// `charset` is one of nameOf's names. A character that the set doesn't have becomes '?'.
std::string encode(std::u16string_view text, std::string_view charset);
// What isn't valid becomes U+FFFD. `used`, if given, is the number of bytes that were decoded: a character whose end is
// missing stays, unless `last`. Of a mark of the byte order, UTF-16 takes the first one only, if `start`.
std::u16string decode(std::string_view bytes, std::string_view charset, bool start = true, bool last = true, size_t* used = nullptr);

} // namespace Hydrogen::Runtime::Android::Dex::TextCodec
