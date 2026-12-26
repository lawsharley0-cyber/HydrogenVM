#include "Languages.hpp"
#include <algorithm>
#include <cctype>
#include <filesystem>

namespace fs = std::filesystem;

namespace Hydrogen::Loader {
namespace {

// `name`: the folder name from before iOS had codes for it, still found in games from 2008 to 2010.
struct Known { const char* code; const char* name; const char* region; const char* code3; };
constexpr Known kLanguages[] = {
    {"en", "english", "US", "eng"},    {"de", "german", "DE", "deu"},     {"fr", "french", "FR", "fra"},
    {"es", "spanish", "ES", "spa"},    {"it", "italian", "IT", "ita"},    {"pt", "portuguese", "BR", "por"},
    {"nl", "dutch", "NL", "nld"},      {"ja", "japanese", "JP", "jpn"},   {"ko", "korean", "KR", "kor"},
    {"zh", "chinese", "CN", "zho"},    {"ru", "russian", "RU", "rus"},    {"sv", "swedish", "SE", "swe"},
    {"da", "danish", "DK", "dan"},     {"nb", "norwegian", "NO", "nob"},  {"fi", "finnish", "FI", "fin"},
    {"pl", "polish", "PL", "pol"},     {"tr", "turkish", "TR", "tur"},    {"cs", "czech", "CZ", "ces"},
    {"el", "greek", "GR", "ell"},      {"hu", "hungarian", "HU", "hun"},  {"ro", "romanian", "RO", "ron"},
    {"sk", "slovak", "SK", "slk"},     {"hr", "croatian", "HR", "hrv"},   {"uk", "ukrainian", "UA", "ukr"},
    {"ca", "catalan", "ES", "cat"},    {"he", "hebrew", "IL", "heb"},     {"ar", "arabic", "SA", "ara"},
    {"th", "thai", "TH", "tha"},       {"vi", "vietnamese", "VN", "vie"}, {"id", "indonesian", "ID", "ind"},
    {"ms", "malay", "MY", "msa"},      {"hi", "hindi", "IN", "hin"},
};
struct Region { const char* code; const char* code3; };
constexpr Region kRegions[] = {
    {"US", "USA"}, {"DE", "DEU"}, {"FR", "FRA"}, {"ES", "ESP"}, {"IT", "ITA"}, {"BR", "BRA"}, {"PT", "PRT"}, {"NL", "NLD"},
    {"JP", "JPN"}, {"KR", "KOR"}, {"CN", "CHN"}, {"TW", "TWN"}, {"HK", "HKG"}, {"RU", "RUS"}, {"SE", "SWE"}, {"DK", "DNK"},
    {"NO", "NOR"}, {"FI", "FIN"}, {"PL", "POL"}, {"TR", "TUR"}, {"CZ", "CZE"}, {"GR", "GRC"}, {"HU", "HUN"}, {"RO", "ROU"},
    {"SK", "SVK"}, {"HR", "HRV"}, {"UA", "UKR"}, {"IL", "ISR"}, {"SA", "SAU"}, {"TH", "THA"}, {"VN", "VNM"}, {"ID", "IDN"},
    {"MY", "MYS"}, {"IN", "IND"}, {"GB", "GBR"}, {"AU", "AUS"}, {"CA", "CAN"}, {"MX", "MEX"}, {"AT", "AUT"}, {"CH", "CHE"},
    {"BE", "BEL"}, {"IE", "IRL"}, {"NZ", "NZL"}, {"AR", "ARG"}, {"SG", "SGP"}, {"MO", "MAC"},
};

// "419" is Latin America: Spanish can have a number in a country's place.
bool isRegion(const std::string& s) {
    return s.size() == 2 || (s.size() == 3 && std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isdigit(c); }));
}
std::string cased(std::string s, int (*to)(int)) {
    for (char& c : s) c = char(to(static_cast<unsigned char>(c)));
    return s;
}
const Known* known(const std::string& codeOrName) {
    const std::string s = cased(codeOrName, std::tolower);
    const std::string code = s == "no" ? "nb" : s == "iw" ? "he" : s == "in" ? "id" : s;   // older codes
    for (const Known& k : kLanguages) if (code == k.code || code == k.name) return &k;
    return nullptr;
}

struct Parts { const Known* language = nullptr; std::string script, region; };
Parts partsOf(const std::string& name) {
    std::vector<std::string> words(1);
    for (char c : name) {
        if (c == '-' || c == '_') words.emplace_back();
        else words.back() += c;
    }
    Parts p;
    p.language = known(words[0]);
    if (!p.language) return p;
    for (size_t i = 1; i < words.size(); ++i) {
        const std::string upper = cased(words[i], std::toupper);
        if (upper == "HANS") p.script = "Hans";
        else if (upper == "HANT") p.script = "Hant";
        else if (isRegion(upper) && p.region.empty()) p.region = upper;
    }
    if (std::string(p.language->code) == "zh" && p.script.empty())
        p.script = p.region == "TW" || p.region == "HK" || p.region == "MO" ? "Hant" : "Hans";
    return p;
}
std::string tagOf(const Parts& p) {
    if (!p.language) return "";
    const std::string code = p.language->code;
    if (code == "zh") return code + "-" + p.script;
    // A region that goes without saying is left out. Portuguese has two that differ, and both are named.
    return p.region.empty() || (p.region == p.language->region && code != "pt") ? code : code + "-" + p.region;
}

} // namespace

std::string languageTag(const std::string& folder) { return tagOf(partsOf(folder)); }

std::vector<std::string> gameLanguages(const std::string& bundlePath, const Plist::Value* info) {
    std::vector<std::string> tags;
    auto add = [&](const std::string& name) {
        const std::string tag = languageTag(name);
        if (!tag.empty() && std::find(tags.begin(), tags.end(), tag) == tags.end()) tags.push_back(tag);
    };
    std::error_code ec;
    for (fs::directory_iterator it(bundlePath, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code sub;
        if (it->path().extension() == ".lproj" && fs::is_directory(it->path(), sub) && !fs::is_empty(it->path(), sub) && !sub)
            add(it->path().stem().string());
    }
    if (const Plist::Value* listed = info ? info->get("CFBundleLocalizations") : nullptr) {
        if (listed->type == Plist::Value::Type::String) add(listed->s);
        else if (listed->type == Plist::Value::Type::Array)
            for (const auto& v : listed->array) if (v && v->type == Plist::Value::Type::String) add(v->s);
    }
    std::sort(tags.begin(), tags.end(), [](const std::string& a, const std::string& b) {
        return std::pair(a != "en", a) < std::pair(b != "en", b);
    });
    return tags;
}

std::string languageFor(const std::string& tag, const std::vector<std::string>& offered) {
    const Parts want = partsOf(tag);
    if (!want.language) return "";
    // 3: the same tag. 2: the same language without a region. 1: the same language elsewhere, or the other Chinese.
    std::string best;
    int bestScore = 0;
    for (const std::string& name : offered) {
        const Parts p = partsOf(name);
        if (p.language != want.language) continue;
        const int score = tagOf(p) == tagOf(want) ? 3 : p.region.empty() && p.script == want.script ? 2 : 1;
        if (score > bestScore) { best = name; bestScore = score; }
    }
    return best;
}

std::string PhoneLanguage::tag() const { return tagOf({known(language), script, region}); }
std::string PhoneLanguage::androidLanguage() const { return language == "he" ? "iw" : language == "id" ? "in" : language; }

PhoneLanguage phoneLanguage(const std::string& choice) {
    const Parts p = partsOf(choice);
    if (!p.language) return {};
    PhoneLanguage phone;
    phone.language = p.language->code;
    phone.script = p.script;
    phone.region = !p.region.empty() ? p.region : p.script == "Hant" ? "TW" : p.language->region;
    phone.language3 = language3(phone.language);
    phone.region3 = region3(phone.region);
    return phone;
}

std::string language3(const std::string& language) {
    const Known* k = known(language);
    return k ? k->code3 : "";
}
std::string region3(const std::string& region) {
    for (const Region& r : kRegions) if (region == r.code) return r.code3;
    return "";
}

} // namespace Hydrogen::Loader
