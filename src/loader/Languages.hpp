// HydrogenVM — the languages a game brings along, and what a phone set to one of them answers.
#pragma once
#include "Plist.hpp"
#include <string>
#include <vector>

namespace Hydrogen::Loader {

// What iOS calls the language of an .lproj folder: "German", "de" and "de_DE" are "de", "zh_CN" is "zh-Hans", "es-MX"
// stays "es-MX". "Base" and names that are no language are "".
std::string languageTag(const std::string& folder);

// The languages of a game as tags, English first: its .lproj folders (an empty one doesn't count) and the
// CFBundleLocalizations of its Info.plist. Empty when the game doesn't say, as for Android games.
std::vector<std::string> gameLanguages(const std::string& bundlePath, const Plist::Value* info);

// Of the names a game offers ("German", "pt_BR"), the one for a phone set to `tag`: the same language and region, else
// the same language. "" when there is none.
std::string languageFor(const std::string& tag, const std::vector<std::string>& offered);

// The language settings of a phone. Without a choice (""), or with one that is no language: English, United States.
struct PhoneLanguage {
    std::string language = "en", script, region = "US";   // "zh", "Hans", "CN"
    std::string language3 = "eng", region3 = "USA";       // Java's three-letter codes
    std::string tag() const;               // "de", "pt-PT", "zh-Hans"
    std::string identifier() const { return language + "_" + region; }   // "de_DE", "zh_CN"
    std::string androidLanguage() const;   // Java kept the old codes for Hebrew and Indonesian
};
PhoneLanguage phoneLanguage(const std::string& choice);
// Java's three-letter codes for "de" and "DE"; "" for ones that aren't in the list.
std::string language3(const std::string& language);
std::string region3(const std::string& region);

} // namespace Hydrogen::Loader
