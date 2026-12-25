// HydrogenVM — Foundation classes apps commonly touch at launch:
//   NSScanner, NSXMLParser (SAX, non-validating), NSURLResponse / NSHTTPURLResponse,
//   NSHTTPCookie / NSHTTPCookieStorage (in-memory), NSURLProtocol (registration only),
//   NSCache, NSDecimalNumber (double-backed approximation).
#include <map>
#include "Foundation.hpp"
#include "runtime/Support.hpp"
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <optional>
#include <regex>
#include <set>

namespace Hydrogen::Runtime::Foundation {
bool characterSetContains(Ctx& x, id set, char16_t c);
namespace {

using ObjC::Class;
using ObjC::SEL;
ObjC::Runtime& R(Ctx& x) { return ObjC::rt(x); }
id retainObj(Ctx& x, id o) { return o ? R(x).retain(x.cpu, o) : 0; }
void setField(Ctx& x, id& slot, id v) { const id old = slot; slot = v ? R(x).retain(x.cpu, v) : 0; if (old) R(x).release(x.cpu, old); }

struct ExtrasState {
    explicit ExtrasState(Process&) {}
    Class scanner = 0, xmlParser = 0, urlResponse = 0, httpResponse = 0, cookie = 0, cookieStorage = 0, cache = 0;
    id sharedCookies = 0;
};
ExtrasState& ES(Ctx& x) { return x.proc.service<ExtrasState>(); }

// ------------------------------------------------------------- NSScanner ---
struct Scanner : ObjC::HostObject {
    std::u16string s;
    id string = 0, skip = 0;
    uint32_t pos = 0;
    bool caseSensitive = false;
    bool skipDefault = true;   // whitespace and newlines until the app sets its own
};
Scanner& SC(Ctx& x, id self) { return R(x).host<Scanner>(self); }
bool isWs(char16_t c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0x0B || c == 0x0C || c == 0x85 || c == 0xA0 || c == 0x2028 || c == 0x2029; }
void skipChars(Ctx& x, Scanner& sc) {
    while (sc.pos < sc.s.size()) {
        const char16_t c = sc.s[sc.pos];
        const bool skip = sc.skipDefault ? isWs(c) : (sc.skip && characterSetContains(x, sc.skip, c));
        if (!skip) break;
        ++sc.pos;
    }
}
id scc_with(Ctx& x, id cls, SEL, id str) {
    const id o = R(x).createInstance(cls);
    Scanner& sc = SC(x, o);
    sc.string = str ? id(R(x).send(x.cpu, str, "copy")) : makeString(x, "", true);
    sc.s = stringValue(x, sc.string);
    return autoreleased(x, o);
}
id sc_init(Ctx& x, id self, SEL, id str) {
    Scanner& sc = SC(x, self);
    sc.string = str ? id(R(x).send(x.cpu, str, "copy")) : makeString(x, "", true);
    sc.s = stringValue(x, sc.string);
    return self;
}
id sc_string(Ctx& x, id self, SEL) { return SC(x, self).string; }
uint32_t sc_location(Ctx& x, id self, SEL) { return SC(x, self).pos; }
void sc_setLocation(Ctx& x, id self, SEL, uint32_t p) {
    Scanner& sc = SC(x, self);
    if (p > sc.s.size()) throw std::runtime_error("*** -[NSScanner setScanLocation:]: Range or index out of bounds");
    sc.pos = p;
}
bool sc_atEnd(Ctx& x, id self, SEL) { Scanner& sc = SC(x, self); uint32_t keep = sc.pos; skipChars(x, sc); const bool end = sc.pos >= sc.s.size(); sc.pos = keep; return end; }
id sc_skip(Ctx& x, id self, SEL) {
    Scanner& sc = SC(x, self);
    if (sc.skipDefault) return id(R(x).send(x.cpu, R(x).getClass("NSCharacterSet"), "whitespaceAndNewlineCharacterSet"));
    return sc.skip;
}
void sc_setSkip(Ctx& x, id self, SEL, id set) { Scanner& sc = SC(x, self); sc.skipDefault = false; setField(x, sc.skip, set); }
bool sc_caseSensitive(Ctx& x, id self, SEL) { return SC(x, self).caseSensitive; }
void sc_setCaseSensitive(Ctx& x, id self, SEL, bool b) { SC(x, self).caseSensitive = b; }

// Number scanning: the longest prefix that parses, starting after skipped characters.
std::string asciiFrom(const Scanner& sc, uint32_t start) {
    std::string out;
    for (uint32_t i = start; i < sc.s.size() && sc.s[i] < 0x80 && out.size() < 400; ++i) out += char(sc.s[i]);
    return out;
}
template <typename Parse> bool scanNumber(Ctx& x, id self, Parse parse) {
    Scanner& sc = SC(x, self);
    skipChars(x, sc);
    const std::string a = asciiFrom(sc, sc.pos);
    size_t used = 0;
    if (!parse(a, used) || !used) return false;
    sc.pos += uint32_t(used);
    return true;
}
bool sc_scanInt(Ctx& x, id self, SEL, GuestPtr out) {
    return scanNumber(x, self, [&](const std::string& a, size_t& used) {
        char* end = nullptr;
        const long long v = std::strtoll(a.c_str(), &end, 10);
        used = size_t(end - a.c_str());
        if (!used) return false;
        const int32_t clamped = v > INT32_MAX ? INT32_MAX : v < INT32_MIN ? INT32_MIN : int32_t(v);
        if (out) x.mem.write<uint32_t>(out, uint32_t(clamped));
        return true;
    });
}
bool sc_scanLongLong(Ctx& x, id self, SEL, GuestPtr out) {
    return scanNumber(x, self, [&](const std::string& a, size_t& used) {
        char* end = nullptr;
        const long long v = std::strtoll(a.c_str(), &end, 10);
        used = size_t(end - a.c_str());
        if (used && out) x.mem.write<uint64_t>(out, uint64_t(v));
        return used != 0;
    });
}
bool sc_scanHexInt(Ctx& x, id self, SEL, GuestPtr out) {
    return scanNumber(x, self, [&](const std::string& a, size_t& used) {
        size_t start = 0;
        if (a.size() > 2 && a[0] == '0' && (a[1] == 'x' || a[1] == 'X') && std::isxdigit(uint8_t(a[2]))) start = 2;
        char* end = nullptr;
        const unsigned long long v = std::strtoull(a.c_str() + start, &end, 16);
        used = size_t(end - a.c_str());
        if (used <= start) return false;
        if (out) x.mem.write<uint32_t>(out, uint32_t(std::min<unsigned long long>(v, UINT32_MAX)));
        return true;
    });
}
bool sc_scanHexLongLong(Ctx& x, id self, SEL, GuestPtr out) {
    return scanNumber(x, self, [&](const std::string& a, size_t& used) {
        size_t start = 0;
        if (a.size() > 2 && a[0] == '0' && (a[1] == 'x' || a[1] == 'X') && std::isxdigit(uint8_t(a[2]))) start = 2;
        char* end = nullptr;
        const unsigned long long v = std::strtoull(a.c_str() + start, &end, 16);
        used = size_t(end - a.c_str());
        if (used <= start) return false;
        if (out) x.mem.write<uint64_t>(out, v);
        return true;
    });
}
bool doubleParse(const std::string& a, size_t& used, double& v) {
    // Decimal only (no hex floats, inf or nan), like NSScanner.
    size_t i = 0;
    if (i < a.size() && (a[i] == '+' || a[i] == '-')) ++i;
    size_t digits = 0;
    while (i < a.size() && std::isdigit(uint8_t(a[i]))) { ++i; ++digits; }
    if (i < a.size() && a[i] == '.') { ++i; while (i < a.size() && std::isdigit(uint8_t(a[i]))) { ++i; ++digits; } }
    if (!digits) return false;
    if (i < a.size() && (a[i] == 'e' || a[i] == 'E')) {
        size_t j = i + 1;
        if (j < a.size() && (a[j] == '+' || a[j] == '-')) ++j;
        if (j < a.size() && std::isdigit(uint8_t(a[j]))) { i = j; while (i < a.size() && std::isdigit(uint8_t(a[i]))) ++i; }
    }
    v = std::strtod(a.substr(0, i).c_str(), nullptr);
    used = i;
    return true;
}
bool sc_scanDouble(Ctx& x, id self, SEL, GuestPtr out) {
    return scanNumber(x, self, [&](const std::string& a, size_t& used) {
        double v;
        if (!doubleParse(a, used, v)) return false;
        if (out) x.mem.write<double>(out, v);
        return true;
    });
}
bool sc_scanFloat(Ctx& x, id self, SEL, GuestPtr out) {
    return scanNumber(x, self, [&](const std::string& a, size_t& used) {
        double v;
        if (!doubleParse(a, used, v)) return false;
        if (out) x.mem.write<float>(out, float(v));
        return true;
    });
}
bool eqChar(char16_t a, char16_t b, bool cs) {
    if (cs) return a == b;
    auto lower = [](char16_t c) -> char16_t { return c >= 'A' && c <= 'Z' ? char16_t(c + 32) : c; };
    return lower(a) == lower(b);
}
bool sc_scanString(Ctx& x, id self, SEL, id str, GuestPtr into) {
    Scanner& sc = SC(x, self);
    const std::u16string want = str ? stringValue(x, str) : std::u16string();
    const uint32_t keep = sc.pos;
    skipChars(x, sc);
    if (want.empty() || sc.pos + want.size() > sc.s.size()) { sc.pos = keep; return false; }
    for (size_t i = 0; i < want.size(); ++i)
        if (!eqChar(sc.s[sc.pos + i], want[i], sc.caseSensitive)) { sc.pos = keep; return false; }
    if (into) x.mem.write<uint32_t>(into, makeString(x, sc.s.substr(sc.pos, want.size())));
    sc.pos += uint32_t(want.size());
    return true;
}
bool sc_scanUpToString(Ctx& x, id self, SEL, id str, GuestPtr into) {
    Scanner& sc = SC(x, self);
    const std::u16string want = str ? stringValue(x, str) : std::u16string();
    skipChars(x, sc);
    const uint32_t start = sc.pos;
    uint32_t i = start;
    for (; i < sc.s.size(); ++i) {
        if (!want.empty() && i + want.size() <= sc.s.size()) {
            bool hit = true;
            for (size_t k = 0; k < want.size() && hit; ++k) hit = eqChar(sc.s[i + k], want[k], sc.caseSensitive);
            if (hit) break;
        }
    }
    if (i == start) return false;
    if (into) x.mem.write<uint32_t>(into, makeString(x, sc.s.substr(start, i - start)));
    sc.pos = i;
    return true;
}
bool scanSet(Ctx& x, id self, id set, GuestPtr into, bool member) {
    Scanner& sc = SC(x, self);
    skipChars(x, sc);
    const uint32_t start = sc.pos;
    uint32_t i = start;
    while (i < sc.s.size() && characterSetContains(x, set, sc.s[i]) == member) ++i;
    if (i == start) return false;
    if (into) x.mem.write<uint32_t>(into, makeString(x, sc.s.substr(start, i - start)));
    sc.pos = i;
    return true;
}
bool sc_scanCharacters(Ctx& x, id self, SEL, id set, GuestPtr into) { return scanSet(x, self, set, into, true); }
bool sc_scanUpToCharacters(Ctx& x, id self, SEL, id set, GuestPtr into) { return scanSet(x, self, set, into, false); }
void sc_dealloc(Ctx& x, id self, SEL) {
    if (Scanner* sc = R(x).hostIf<Scanner>(self)) for (id o : {sc->string, sc->skip}) if (o) R(x).release(x.cpu, o);
    R(x).disposeInstance(x.cpu, self);
}

// ----------------------------------------------------------- NSXMLParser ---
struct XmlParser : ObjC::HostObject {
    std::vector<uint8_t> data;
    id delegate = 0, error = 0;
    bool aborted = false, namespaces = false;
    uint32_t line = 1, column = 1;
};
XmlParser& XP(Ctx& x, id self) { return R(x).host<XmlParser>(self); }

id xml_initWithData(Ctx& x, id self, SEL, id data) {
    XmlParser& p = XP(x, self);
    p.data = data ? dataBytes(x, data) : std::vector<uint8_t>();
    return self;
}
id xml_initWithURL(Ctx& x, id self, SEL, id url) {
    XmlParser& p = XP(x, self);
    const id path = url ? id(R(x).send(x.cpu, url, "path")) : 0;
    std::ifstream f(path ? x.proc.hostPath(utf8(x, path)) : std::string(), std::ios::binary);
    if (!f) {
        if (auto reply = url ? standInFetch(x, url, "GET") : std::nullopt) { p.data.assign(reply->body.begin(), reply->body.end()); return self; }
        R(x).release(x.cpu, self);   // remote URLs: offline
        return 0;
    }
    p.data.assign(std::istreambuf_iterator<char>(f), {});
    return self;
}
id xml_initWithStream(Ctx& x, id self, SEL, id stream) {
    XmlParser& p = XP(x, self);
    if (stream) {
        R(x).send(x.cpu, stream, "open");
        const uint32_t buf = x.proc.heap().alloc(4096);
        for (;;) {
            const int32_t n = int32_t(R(x).send(x.cpu, stream, "read:maxLength:", {buf, 4096}));
            if (n <= 0) break;
            const uint8_t* b = x.mem.host(buf);
            p.data.insert(p.data.end(), b, b + n);
        }
        x.proc.heap().free(buf);
        R(x).send(x.cpu, stream, "close");
    }
    return self;
}
id xml_delegate(Ctx& x, id self, SEL) { return XP(x, self).delegate; }
void xml_setDelegate(Ctx& x, id self, SEL, id d) { XP(x, self).delegate = d; }
void xml_setNamespaces(Ctx& x, id self, SEL, bool b) { XP(x, self).namespaces = b; }
void xml_ignoreBool(Ctx&, id, SEL, bool) {}
void xml_abort(Ctx& x, id self, SEL) { XP(x, self).aborted = true; }
id xml_error(Ctx& x, id self, SEL) { return XP(x, self).error; }
int32_t xml_line(Ctx& x, id self, SEL) { return int32_t(XP(x, self).line); }
int32_t xml_column(Ctx& x, id self, SEL) { return int32_t(XP(x, self).column); }

// Behind the '>' that ends a "<!DOCTYPE ... [ ... ]>", or npos. `i` is in it. What stands in quotes, in a comment or in an
// instruction for a program is no mark.
size_t xmlTypeEnd(const std::string& s, size_t i) {
    for (int depth = 0; i < s.size(); ++i) {
        const char c = s[i];
        const std::string end = c == '"' || c == '\'' ? std::string(1, c) : s.compare(i, 4, "<!--") == 0 ? "-->" : s.compare(i, 2, "<?") == 0 ? "?>" : "";
        if (!end.empty()) {
            const size_t at = s.find(end, i + (end == "-->" ? 4 : end.size()));
            if (at == std::string::npos) return at;
            i = at + end.size() - 1;
        } else if (c == '[') ++depth;
        else if (c == ']') --depth;
        else if (c == '>' && depth <= 0) return i + 1;
    }
    return std::string::npos;
}
std::string decodeEntities(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] != '&') { out += s[i]; continue; }
        const size_t semi = s.find(';', i);
        if (semi == std::string::npos || semi - i > 12) { out += s[i]; continue; }
        const std::string ent = s.substr(i + 1, semi - i - 1);
        uint32_t cp = 0;
        if (ent == "lt") cp = '<'; else if (ent == "gt") cp = '>'; else if (ent == "amp") cp = '&';
        else if (ent == "quot") cp = '"'; else if (ent == "apos") cp = '\'';
        else if (!ent.empty() && ent[0] == '#') cp = uint32_t(ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X') ? std::strtoul(ent.c_str() + 2, nullptr, 16) : std::strtoul(ent.c_str() + 1, nullptr, 10));
        if (!cp) { out += s[i]; continue; }
        if (cp < 0x80) out += char(cp);
        else if (cp < 0x800) { out += char(0xC0 | (cp >> 6)); out += char(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { out += char(0xE0 | (cp >> 12)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
        else { out += char(0xF0 | (cp >> 18)); out += char(0x80 | ((cp >> 12) & 0x3F)); out += char(0x80 | ((cp >> 6) & 0x3F)); out += char(0x80 | (cp & 0x3F)); }
        i = semi;
    }
    return out;
}

bool xml_parse(Ctx& x, id self, SEL) {
    XmlParser& p = XP(x, self);
    const id d = p.delegate;
    ObjC::Runtime& r = R(x);
    auto responds = [&](const char* s) { return d && r.respondsTo(d, r.sel(s)); };
    const bool hasStart = responds("parser:didStartElement:namespaceURI:qualifiedName:attributes:");
    const bool hasEnd = responds("parser:didEndElement:namespaceURI:qualifiedName:");
    const bool hasChars = responds("parser:foundCharacters:");
    const bool hasCData = responds("parser:foundCDATA:");
    const bool hasComment = responds("parser:foundComment:");
    std::string s(p.data.begin(), p.data.end());
    if (s.size() >= 3 && uint8_t(s[0]) == 0xEF && uint8_t(s[1]) == 0xBB && uint8_t(s[2]) == 0xBF) s.erase(0, 3);
    p.aborted = false;
    p.line = 1;
    p.column = 1;
    auto fail = [&](int code, const std::string& why) {
        const id info = makeDict(x, {{constString(x.proc, "NSLocalizedDescription"), makeString(x, why)}});
        const id err = id(r.send(x.cpu, r.getClass("NSError"), "errorWithDomain:code:userInfo:", {constString(x.proc, "NSXMLParserErrorDomain"), uint32_t(code), info}));
        setField(x, p.error, err);
        if (responds("parser:parseErrorOccurred:")) r.send(x.cpu, d, "parser:parseErrorOccurred:", {self, err});
        return false;
    };
    auto pos = [&](size_t i) {
        uint32_t line = 1, col = 1;
        for (size_t k = 0; k < i && k < s.size(); ++k) { if (s[k] == '\n') { ++line; col = 1; } else ++col; }
        p.line = line; p.column = col;
    };
    // No data, or only whitespace: libxml2's "Document is empty" (NSXMLParserEmptyDocumentError, 4),
    // as when the app parses what a failed download gave it.
    if (s.find_first_not_of(" \t\r\n") == std::string::npos) return fail(4, "Document is empty");
    if (responds("parserDidStartDocument:")) r.send(x.cpu, d, "parserDidStartDocument:", {self});
    std::vector<std::string> stack;
    size_t i = 0;
    // Strings and dictionaries handed to the delegate are autoreleased into the caller's pool, as on
    // iOS: delegates keep them unretained until parse returns (Adobe AIR's extension descriptors).
    auto emitText = [&](const std::string& t) {
        if (t.empty() || !hasChars) return;
        r.send(x.cpu, d, "parser:foundCharacters:", {self, makeString(x, decodeEntities(t))});
    };
    while (i < s.size() && !p.aborted) {
        const size_t lt = s.find('<', i);
        if (lt == std::string::npos) {
            if (!stack.empty()) emitText(s.substr(i));
            break;
        }
        if (lt > i && !stack.empty()) emitText(s.substr(i, lt - i));
        if (s.compare(lt, 4, "<!--") == 0) {
            const size_t e = s.find("-->", lt + 4);
            if (e == std::string::npos) { pos(lt); return fail(5, "Unterminated comment"); }
            if (hasComment) r.send(x.cpu, d, "parser:foundComment:", {self, makeString(x, s.substr(lt + 4, e - lt - 4))});
            i = e + 3;
        } else if (s.compare(lt, 9, "<![CDATA[") == 0) {
            const size_t e = s.find("]]>", lt + 9);
            if (e == std::string::npos) { pos(lt); return fail(63, "Unterminated CDATA section"); }
            const std::string body = s.substr(lt + 9, e - lt - 9);
            if (hasCData) r.send(x.cpu, d, "parser:foundCDATA:", {self, makeData(x, body.data(), uint32_t(body.size()))});
            else if (hasChars) r.send(x.cpu, d, "parser:foundCharacters:", {self, makeString(x, body)});
            i = e + 3;
        } else if (s.compare(lt, 2, "<?") == 0) {
            const size_t e = s.find("?>", lt + 2);
            if (e == std::string::npos) { pos(lt); return fail(4, "Unterminated processing instruction"); }
            i = e + 2;
        } else if (s.compare(lt, 2, "<!") == 0) {   // DOCTYPE (with an optional internal subset)
            i = xmlTypeEnd(s, lt + 2);
            if (i == std::string::npos) { pos(lt); return fail(4, "Unterminated document type"); }
        } else if (s.compare(lt, 2, "</") == 0) {
            const size_t e = s.find('>', lt);
            if (e == std::string::npos) { pos(lt); return fail(76, "Unterminated end tag"); }
            std::string name = s.substr(lt + 2, e - lt - 2);
            while (!name.empty() && std::isspace(uint8_t(name.back()))) name.pop_back();
            if (stack.empty() || stack.back() != name) { pos(lt); return fail(76, "Tag mismatch: </" + name + ">"); }
            stack.pop_back();
            if (hasEnd) r.send(x.cpu, d, "parser:didEndElement:namespaceURI:qualifiedName:", {self, makeString(x, name), 0, 0});
            i = e + 1;
        } else {
            // Start tag: name, attributes, optional self-close. Quoted values may contain '>'.
            size_t k = lt + 1;
            while (k < s.size() && !std::isspace(uint8_t(s[k])) && s[k] != '>' && s[k] != '/') ++k;
            const std::string name = s.substr(lt + 1, k - lt - 1);
            if (name.empty()) { pos(lt); return fail(68, "Invalid start tag"); }
            std::vector<std::pair<id, id>> attrs;
            bool selfClose = false;
            for (;;) {
                while (k < s.size() && std::isspace(uint8_t(s[k]))) ++k;
                if (k >= s.size()) { pos(lt); return fail(73, "Unterminated start tag"); }
                if (s[k] == '>') { ++k; break; }
                if (s[k] == '/' && k + 1 < s.size() && s[k + 1] == '>') { selfClose = true; k += 2; break; }
                size_t a = k;
                while (k < s.size() && s[k] != '=' && !std::isspace(uint8_t(s[k])) && s[k] != '>') ++k;
                const std::string an = s.substr(a, k - a);
                while (k < s.size() && std::isspace(uint8_t(s[k]))) ++k;
                std::string av;
                if (k < s.size() && s[k] == '=') {
                    ++k;
                    while (k < s.size() && std::isspace(uint8_t(s[k]))) ++k;
                    if (k < s.size() && (s[k] == '"' || s[k] == '\'')) {
                        const char q = s[k];
                        const size_t e = s.find(q, k + 1);
                        if (e == std::string::npos) { pos(k); return fail(38, "Unterminated attribute value"); }
                        av = s.substr(k + 1, e - k - 1);
                        k = e + 1;
                    } else {
                        const size_t a2 = k;
                        while (k < s.size() && !std::isspace(uint8_t(s[k])) && s[k] != '>') ++k;
                        av = s.substr(a2, k - a2);
                    }
                }
                if (!an.empty()) attrs.push_back({makeString(x, an), makeString(x, decodeEntities(av))});
            }
            if (hasStart)
                r.send(x.cpu, d, "parser:didStartElement:namespaceURI:qualifiedName:attributes:", {self, makeString(x, name), 0, 0, makeDict(x, attrs)});
            if (selfClose) { if (hasEnd && !p.aborted) r.send(x.cpu, d, "parser:didEndElement:namespaceURI:qualifiedName:", {self, makeString(x, name), 0, 0}); }
            else stack.push_back(name);
            i = k;
        }
    }
   
    if (p.aborted) return fail(512, "Parsing aborted by the delegate");
    if (!stack.empty()) { pos(s.size()); return fail(5, "Unexpected end of document: <" + stack.back() + "> isn't closed"); }
    if (responds("parserDidEndDocument:")) r.send(x.cpu, d, "parserDidEndDocument:", {self});
    return true;
}
void xml_dealloc(Ctx& x, id self, SEL) {
    if (XmlParser* p = R(x).hostIf<XmlParser>(self)) if (p->error) R(x).release(x.cpu, p->error);
    R(x).disposeInstance(x.cpu, self);
}

// ------------------------------------------------------------------ libxml2 ---
// Guest-visible xmlNode / xmlDoc / xmlAttr / xmlNs / xmlXPath structs (32-bit ABI)
// xmlNode (60 bytes): +4 type, +8 name, +12 children, +16 last, +20 parent, +24 next,
//                     +28 prev, +32 doc, +36 ns, +40 content, +44 properties, +48 nsDef
// xmlNs   (24 bytes): +0 next, +4 type(18), +8 href, +12 prefix, +16 _private, +20 context
// xmlXPathContext (16 bytes): +0 doc, +4 node
// xmlXPathObject  (16 bytes): +0 type(1=NODESET), +4 nodesetval
// xmlNodeSet      (12 bytes): +0 nodeNr, +4 nodeMax, +8 nodeTab

GuestPtr lx_strdupStr(Ctx& x, const std::string& s) {
    const uint32_t a = x.proc.heap().alloc(uint32_t(s.size() + 1));
    if (!a) return 0;
    if (!s.empty()) std::memcpy(x.mem.host(a), s.data(), s.size());
    x.mem.write<uint8_t>(a + uint32_t(s.size()), 0);
    return a;
}
void lx_free(Ctx& x, GuestPtr p) {
    if (p && x.proc.heap().blockSize(p)) x.proc.heap().free(p);
}
void lx_initParser(Ctx&) {}
GuestPtr lx_newNodeRaw(Ctx& x, uint32_t type, const std::string& name, const std::string& content = {}) {
    const uint32_t n = x.proc.heap().allocZeroed(64);
    x.mem.write<uint32_t>(n + 4, type);
    if (!name.empty()) x.mem.write<uint32_t>(n + 8, lx_strdupStr(x, name));
    if (!content.empty()) x.mem.write<uint32_t>(n + 40, lx_strdupStr(x, content));
    return n;
}
GuestPtr lx_addChild(Ctx& x, GuestPtr parent, GuestPtr cur) {
    if (!parent || !cur) return cur;
    const uint32_t type = x.mem.read<uint32_t>(cur + 4);
    const uint32_t doc = x.mem.read<uint32_t>(parent + 4) == 9 ? parent : x.mem.read<uint32_t>(parent + 32);
    x.mem.write<uint32_t>(cur + 20, parent);
    if (doc) x.mem.write<uint32_t>(cur + 32, doc);
    if (type == 2 /* XML_ATTRIBUTE_NODE */) {
        uint32_t p = x.mem.read<uint32_t>(parent + 44);
        if (!p) x.mem.write<uint32_t>(parent + 44, cur);
        else {
            while (x.mem.read<uint32_t>(p + 24)) p = x.mem.read<uint32_t>(p + 24);
            x.mem.write<uint32_t>(p + 24, cur);
            x.mem.write<uint32_t>(cur + 28, p);
        }
        return cur;
    }
    const uint32_t last = x.mem.read<uint32_t>(parent + 16);
    if (!last) {
        x.mem.write<uint32_t>(parent + 12, cur);
        x.mem.write<uint32_t>(parent + 16, cur);
    } else {
        x.mem.write<uint32_t>(last + 24, cur);
        x.mem.write<uint32_t>(cur + 28, last);
        x.mem.write<uint32_t>(parent + 16, cur);
    }
    return cur;
}
GuestPtr lx_newDoc(Ctx& x, GuestPtr) {
    const uint32_t doc = lx_newNodeRaw(x, 9 /* XML_DOCUMENT_NODE */, "document");
    x.mem.write<uint32_t>(doc + 32, doc);
    return doc;
}
GuestPtr lx_newNode(Ctx& x, GuestPtr ns, GuestPtr name) {
    const uint32_t n = lx_newNodeRaw(x, 1 /* XML_ELEMENT_NODE */, name ? x.proc.readCString(name) : "");
    x.mem.write<uint32_t>(n + 36, ns);
    return n;
}
GuestPtr lx_newText(Ctx& x, GuestPtr content) {
    return lx_newNodeRaw(x, 3 /* XML_TEXT_NODE */, "text", content ? x.proc.readCString(content) : "");
}
uint32_t lx_addProp(Ctx& x, uint32_t node, const std::string& name, uint32_t value) {
    const uint32_t attr = lx_newNodeRaw(x, 2 /* XML_ATTRIBUTE_NODE */, name);
    const uint32_t txt = lx_newText(x, value);
    lx_addChild(x, attr, txt);
    if (node) lx_addChild(x, node, attr);
    return attr;
}
GuestPtr lx_newProp(Ctx& x, GuestPtr node, GuestPtr name, GuestPtr value) { return lx_addProp(x, node, name ? x.proc.readCString(name) : "", value); }
GuestPtr lx_newNs(Ctx& x, GuestPtr node, GuestPtr href, GuestPtr prefix) {
    const uint32_t ns = x.proc.heap().allocZeroed(24);
    if (!ns) return 0;
    x.mem.write<uint32_t>(ns + 4, 18 /* XML_NAMESPACE_DECL */);
    if (href) x.mem.write<uint32_t>(ns + 8, lx_strdupStr(x, x.proc.readCString(href)));
    if (prefix) x.mem.write<uint32_t>(ns + 12, lx_strdupStr(x, x.proc.readCString(prefix)));
    if (node) {
        uint32_t cur = x.mem.read<uint32_t>(node + 48);
        if (!cur) x.mem.write<uint32_t>(node + 48, ns);
        else {
            while (x.mem.read<uint32_t>(cur)) cur = x.mem.read<uint32_t>(cur);
            x.mem.write<uint32_t>(cur, ns);
        }
    }
    return ns;
}
// The namespace of xml:space and xml:lang. No element declares it; it is the document's (xmlDoc.oldNs, +52).
const char kXmlSpace[] = "http://www.w3.org/XML/1998/namespace";   // what the prefix "xml" stands for, always
uint32_t lx_newXmlNs(Ctx& x, uint32_t node) {
    const uint32_t ns = lx_newNs(x, node, 0, 0);
    if (!ns) return 0;
    x.mem.write<uint32_t>(ns + 8, lx_strdupStr(x, kXmlSpace));
    x.mem.write<uint32_t>(ns + 12, lx_strdupStr(x, "xml"));
    return ns;
}
GuestPtr lx_xmlNs(Ctx& x, uint32_t doc) {
    uint32_t ns = x.mem.read<uint32_t>(doc + 52);
    if (!ns) {
        ns = lx_newXmlNs(x, 0);
        x.mem.write<uint32_t>(doc + 52, ns);
    }
    return ns;
}
GuestPtr lx_newNsProp(Ctx& x, GuestPtr node, GuestPtr ns, GuestPtr name, GuestPtr value) {
    const uint32_t attr = lx_newProp(x, node, name, value);
    if (attr) x.mem.write<uint32_t>(attr + 36, ns);
    return attr;
}
GuestPtr lx_docGetRoot(Ctx& x, GuestPtr doc) {
    if (!doc) return 0;
    for (uint32_t c = x.mem.read<uint32_t>(doc + 12); c; c = x.mem.read<uint32_t>(c + 24))
        if (x.mem.read<uint32_t>(c + 4) == 1) return c;
    return x.mem.read<uint32_t>(doc + 12);
}
GuestPtr lx_docSetRoot(Ctx& x, GuestPtr doc, GuestPtr root) {
    if (!doc) return 0;
    const uint32_t old = lx_docGetRoot(x, doc);
    x.mem.write<uint32_t>(doc + 12, 0);
    x.mem.write<uint32_t>(doc + 16, 0);
    if (root) lx_addChild(x, doc, root);
    return old;
}
void lx_unlinkNode(Ctx& x, GuestPtr cur) {
    if (!cur) return;
    const uint32_t parent = x.mem.read<uint32_t>(cur + 20);
    const uint32_t next = x.mem.read<uint32_t>(cur + 24);
    const uint32_t prev = x.mem.read<uint32_t>(cur + 28);
    if (prev) x.mem.write<uint32_t>(prev + 24, next);
    if (next) x.mem.write<uint32_t>(next + 28, prev);
    if (parent) {
        if (x.mem.read<uint32_t>(parent + 12) == cur) x.mem.write<uint32_t>(parent + 12, next);
        if (x.mem.read<uint32_t>(parent + 16) == cur) x.mem.write<uint32_t>(parent + 16, prev);
        if (x.mem.read<uint32_t>(parent + 44) == cur) x.mem.write<uint32_t>(parent + 44, next);
    }
    x.mem.write<uint32_t>(cur + 20, 0);
    x.mem.write<uint32_t>(cur + 24, 0);
    x.mem.write<uint32_t>(cur + 28, 0);
}
// `extended`: 0 only the node, 1 all it has, 2 its attributes and namespaces but no children. Then every namespace that is used
// in the copy is the copy's own (`spaces`: from the old ones to those): the tree it came from can go. One that is declared
// further up in that tree is declared at the top of the copy, as libxml2 does it.
uint32_t lx_copyTree(Ctx& x, uint32_t node, int32_t extended, uint32_t top, std::map<uint32_t, uint32_t>& spaces) {
    const uint32_t type = x.mem.read<uint32_t>(node + 4);
    const uint32_t nm = x.mem.read<uint32_t>(node + 8);
    const uint32_t ct = x.mem.read<uint32_t>(node + 40);
    const uint32_t copy = lx_newNodeRaw(x, type, nm ? x.proc.readCString(nm) : "", ct ? x.proc.readCString(ct) : "");
    if (!extended) return copy;
    if (!top) top = copy;
    const auto declare = [&](uint32_t ns, uint32_t at) { return spaces[ns] = lx_newNs(x, at, x.mem.read<uint32_t>(ns + 8), x.mem.read<uint32_t>(ns + 12)); };
    if (type == 1 /* XML_ELEMENT_NODE */)
        for (uint32_t ns = x.mem.read<uint32_t>(node + 48); ns; ns = x.mem.read<uint32_t>(ns)) declare(ns, copy);
    if (type == 9 /* XML_DOCUMENT_NODE */)
        if (const uint32_t ns = x.mem.read<uint32_t>(node + 52)) spaces[ns] = lx_xmlNs(x, copy);
    if (const uint32_t ns = x.mem.read<uint32_t>(node + 36)) {
        const auto known = spaces.find(ns);
        if (known != spaces.end()) x.mem.write<uint32_t>(copy + 36, known->second);
        else if (x.mem.read<uint32_t>(top + 4) == 1) x.mem.write<uint32_t>(copy + 36, declare(ns, top));   // only an element can
    }
    for (uint32_t a = x.mem.read<uint32_t>(node + 44); a; a = x.mem.read<uint32_t>(a + 24))
        lx_addChild(x, copy, lx_copyTree(x, a, 1, top, spaces));
    if (extended != 2)
        for (uint32_t c = x.mem.read<uint32_t>(node + 12); c; c = x.mem.read<uint32_t>(c + 24))
            lx_addChild(x, copy, lx_copyTree(x, c, 1, top, spaces));
    return copy;
}
GuestPtr lx_copyNode(Ctx& x, GuestPtr node, int32_t extended) {
    std::map<uint32_t, uint32_t> spaces;
    return node ? lx_copyTree(x, node, extended, 0, spaces) : 0;
}
void lx_setTreeDoc(Ctx& x, GuestPtr tree, GuestPtr doc) {
    if (!tree) return;
    x.mem.write<uint32_t>(tree + 32, doc);
    for (uint32_t c = x.mem.read<uint32_t>(tree + 12); c; c = x.mem.read<uint32_t>(c + 24))
        lx_setTreeDoc(x, c, doc);
}
void lx_setNs(Ctx& x, GuestPtr node, GuestPtr ns) { if (node) x.mem.write<uint32_t>(node + 36, ns); }
uint32_t lx_findNs(Ctx& x, uint32_t node, const std::string& want) {
    const uint32_t doc = node ? x.mem.read<uint32_t>(node + 32) : 0;
    if (want == "xml" && doc) return lx_xmlNs(x, doc);
    for (uint32_t n = node; n; n = x.mem.read<uint32_t>(n + 20)) {
        for (uint32_t ns = x.mem.read<uint32_t>(n + 48); ns; ns = x.mem.read<uint32_t>(ns)) {
            const uint32_t pf = x.mem.read<uint32_t>(ns + 12);
            const std::string have = pf ? x.proc.readCString(pf) : "";
            if (have == want) return ns;
        }
    }
    // An element that is in no document yet keeps it itself, as in libxml2.
    return want == "xml" && node && x.mem.read<uint32_t>(node + 4) == 1 ? lx_newXmlNs(x, node) : 0;
}
GuestPtr lx_searchNs(Ctx& x, GuestPtr, GuestPtr node, GuestPtr prefix) { return lx_findNs(x, node, prefix ? x.proc.readCString(prefix) : ""); }
GuestPtr lx_searchNsByHref(Ctx& x, GuestPtr, GuestPtr node, GuestPtr href) {
    if (!href) return 0;
    const std::string want = x.proc.readCString(href);
    if (want == kXmlSpace) return lx_findNs(x, node, "xml");
    for (uint32_t n = node; n; n = x.mem.read<uint32_t>(n + 20)) {
        for (uint32_t ns = x.mem.read<uint32_t>(n + 48); ns; ns = x.mem.read<uint32_t>(ns)) {
            const uint32_t hr = x.mem.read<uint32_t>(ns + 8);
            if (hr && x.proc.readCString(hr) == want) return ns;
        }
    }
    return 0;
}
// The attribute with that name in the namespace with that address, or without a namespace if `space` is NULL.
uint32_t lx_findProp(Ctx& x, uint32_t node, const std::string& name, uint32_t space, bool anySpace = false) {
    const std::string address = space ? x.proc.readCString(space) : "";
    for (uint32_t a = node ? x.mem.read<uint32_t>(node + 44) : 0; a; a = x.mem.read<uint32_t>(a + 24)) {
        const uint32_t nm = x.mem.read<uint32_t>(a + 8), ns = x.mem.read<uint32_t>(a + 36), href = ns ? x.mem.read<uint32_t>(ns + 8) : 0;
        if (nm && (anySpace || (space ? href && x.proc.readCString(href) == address : !ns)) && x.proc.readCString(nm) == name) return a;
    }
    return 0;
}
GuestPtr lx_hasProp(Ctx& x, GuestPtr node, GuestPtr name) { return name ? lx_findProp(x, node, x.proc.readCString(name), 0, true) : 0; }
GuestPtr lx_hasNsProp(Ctx& x, GuestPtr node, GuestPtr name, GuestPtr space) { return name ? lx_findProp(x, node, x.proc.readCString(name), space) : 0; }
std::string lx_collectText(Ctx& x, GuestPtr node) {
    if (!node) return {};
    const uint32_t type = x.mem.read<uint32_t>(node + 4);
    if (type == 3 /* XML_TEXT_NODE */) {
        const uint32_t ct = x.mem.read<uint32_t>(node + 40);
        return ct ? x.proc.readCString(ct) : "";
    }
    std::string out;
    for (uint32_t c = x.mem.read<uint32_t>(node + 12); c; c = x.mem.read<uint32_t>(c + 24))
        out += lx_collectText(x, c);
    return out;
}
GuestPtr lx_nodeGetContent(Ctx& x, GuestPtr node) { return lx_strdupStr(x, lx_collectText(x, node)); }
// A node that is in no tree any more, with all it has. (xmlFreeNode and xmlFreeDoc only free the node itself so far.)
void lx_freeTree(Ctx& x, uint32_t node) {
    for (std::vector<uint32_t> left{node}; !left.empty();) {
        const uint32_t n = left.back();
        left.pop_back();
        const auto field = [&](uint32_t at) { return x.mem.read<uint32_t>(n + at); };
        for (uint32_t c = field(12); c; c = x.mem.read<uint32_t>(c + 24)) left.push_back(c);
        if (field(4) != 2 /* XML_ATTRIBUTE_NODE */) {   // that one has no text, attributes and namespaces of its own
            for (uint32_t a = field(44); a; a = x.mem.read<uint32_t>(a + 24)) left.push_back(a);
            for (uint32_t ns = field(48), next; ns; ns = next) {
                next = x.mem.read<uint32_t>(ns);
                for (const uint32_t part : {x.mem.read<uint32_t>(ns + 8), x.mem.read<uint32_t>(ns + 12), ns}) lx_free(x, part);
            }
            lx_free(x, field(40));
        }
        lx_free(x, field(8));
        lx_free(x, n);
    }
}
void lx_setText(Ctx& x, uint32_t node, const std::string& text) {   // instead of all the node has inside
    for (uint32_t c = x.mem.read<uint32_t>(node + 12), next; c; c = next) {
        next = x.mem.read<uint32_t>(c + 24);
        lx_freeTree(x, c);
    }
    x.mem.write<uint32_t>(node + 12, 0);
    x.mem.write<uint32_t>(node + 16, 0);
    lx_addChild(x, node, lx_newNodeRaw(x, 3, "text", text));
}
void lx_nodeSetContent(Ctx& x, GuestPtr node, GuestPtr content) {
    if (!node) return;
    const std::string s = content ? x.proc.readCString(content) : "";
    if (x.mem.read<uint32_t>(node + 4) == 3) {
        lx_free(x, x.mem.read<uint32_t>(node + 40));
        x.mem.write<uint32_t>(node + 40, lx_strdupStr(x, s));
        return;
    }
    lx_setText(x, node, decodeEntities(s));   // libxml2 reads references here; a text node takes the text as it is
}
void lx_nodeSetName(Ctx& x, GuestPtr node, GuestPtr name) {
    if (node && name) x.mem.write<uint32_t>(node + 8, lx_strdupStr(x, x.proc.readCString(name)));
}
std::string lx_escaped(const std::string& text, bool attribute) {
    std::string out;
    for (const char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '\r') out += "&#13;";
        else if (attribute && c == '"') out += "&quot;";
        else if (attribute && c == '\n') out += "&#10;";
        else if (attribute && c == '\t') out += "&#9;";
        else out += c;
    }
    return out;
}
// The name of an element or attribute as it is written, with the prefix of its namespace.
std::string lx_fullName(Ctx& x, uint32_t node) {
    const uint32_t name = x.mem.read<uint32_t>(node + 8), ns = x.mem.read<uint32_t>(node + 36), prefix = ns ? x.mem.read<uint32_t>(ns + 12) : 0;
    return (prefix ? x.proc.readCString(prefix) + ":" : "") + (name ? x.proc.readCString(name) : "");
}
std::string lx_dumpNodeXml(Ctx& x, GuestPtr node) {
    if (!node) return {};
    const uint32_t type = x.mem.read<uint32_t>(node + 4);
    if (type == 9) return lx_dumpNodeXml(x, lx_docGetRoot(x, node));
    if (type == 3) {
        const uint32_t ct = x.mem.read<uint32_t>(node + 40);
        return ct ? lx_escaped(x.proc.readCString(ct), false) : "";
    }
    if (type == 2) return lx_fullName(x, node) + "=\"" + lx_escaped(lx_collectText(x, node), true) + "\"";
    const std::string tag = x.mem.read<uint32_t>(node + 8) ? lx_fullName(x, node) : "node";
    std::string out = "<" + tag;
    for (uint32_t ns = type == 1 ? x.mem.read<uint32_t>(node + 48) : 0; ns; ns = x.mem.read<uint32_t>(ns)) {
        const uint32_t href = x.mem.read<uint32_t>(ns + 8), pf = x.mem.read<uint32_t>(ns + 12);
        const std::string prefix = pf ? x.proc.readCString(pf) : "";
        if (href && prefix != "xml") out += " xmlns" + (pf ? ":" + prefix : "") + "=\"" + lx_escaped(x.proc.readCString(href), true) + "\"";
    }
    for (uint32_t a = x.mem.read<uint32_t>(node + 44); a; a = x.mem.read<uint32_t>(a + 24))
        out += " " + lx_dumpNodeXml(x, a);
    uint32_t c = x.mem.read<uint32_t>(node + 12);
    if (!c) return out + "/>";
    out += ">";
    for (; c; c = x.mem.read<uint32_t>(c + 24)) out += lx_dumpNodeXml(x, c);
    return out + "</" + tag + ">";
}
GuestPtr lx_bufferCreate(Ctx& x) { return x.proc.heap().allocZeroed(16); }
void lx_bufferFree(Ctx& x, GuestPtr buf) {
    if (!buf) return;
    const uint32_t ptr = x.mem.read<uint32_t>(buf);
    if (ptr && x.proc.heap().blockSize(ptr)) x.proc.heap().free(ptr);
    if (x.proc.heap().blockSize(buf)) x.proc.heap().free(buf);
}
GuestPtr lx_bufferContent(Ctx& x, GuestPtr buf) { return buf ? x.mem.read<uint32_t>(buf) : 0; }
int32_t lx_bufferLength(Ctx& x, GuestPtr buf) { return buf ? int32_t(x.mem.read<uint32_t>(buf + 4)) : 0; }
int32_t lx_nodeDump(Ctx& x, GuestPtr buf, GuestPtr, GuestPtr cur, int32_t, int32_t) {
    if (!buf || !cur) return 0;
    const std::string s = lx_dumpNodeXml(x, cur);
    x.mem.write<uint32_t>(buf, lx_strdupStr(x, s));
    x.mem.write<uint32_t>(buf + 4, uint32_t(s.size()));
    return int32_t(s.size());
}
void lx_docDumpMemory(Ctx& x, GuestPtr cur, GuestPtr memOut, GuestPtr sizeOut) {
    const std::string s = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n" + lx_dumpNodeXml(x, cur);
    if (memOut) x.mem.write<uint32_t>(memOut, lx_strdupStr(x, s));
    if (sizeOut) x.mem.write<int32_t>(sizeOut, int32_t(s.size()));
}
// Whether the document can name entities of its own. What they stand for isn't read here: they stay as they are.
bool xmlHasEntities(const std::string& s) {
    const size_t from = s.find("<!DOCTYPE");
    if (from == std::string::npos) return false;
    const std::string type = s.substr(from, xmlTypeEnd(s, from) - from);
    return type.find("<!ENTITY") != std::string::npos || type.find("SYSTEM") != std::string::npos || type.find("PUBLIC") != std::string::npos;
}
// Text with its references replaced. A wrong one is left out, and `error` is then libxml2's number for it.
std::string xmlText(const std::string& s, bool ownEntities, int32_t& error) {
    constexpr int32_t kBadNumber = 9, kNoSemicolon = 23, kUndeclared = 26, kNoName = 68;
    std::string out;
    for (size_t i = 0; i < s.size();) {
        if (s[i] != '&') { out += s[i++]; continue; }
        const size_t start = i++;
        const auto byte = [&] { return i < s.size() ? uint8_t(s[i]) : uint8_t(0); };
        if (byte() == '#') {
            const bool hex = ++i < s.size() && s[i] == 'x';
            i += hex;
            uint32_t code = 0;
            for (; hex ? std::isxdigit(byte()) : std::isdigit(byte()); ++i)
                code = std::min<uint32_t>(code * (hex ? 16 : 10) + uint32_t(std::isdigit(byte()) ? byte() - '0' : (byte() | 0x20) - 'a' + 10), 0x110000);
            const bool ended = byte() == ';';
            i += ended;
            const bool character = code == 9 || code == 10 || code == 13 || (code >= 0x20 && code < 0xD800) || (code >= 0xE000 && code < 0xFFFE) || (code >= 0x10000 && code < 0x110000);
            if (ended && character) out += decodeEntities("&#" + std::to_string(code) + ";"); else error = kBadNumber;
            continue;
        }
        const auto letter = [&](uint8_t c) { return std::isalpha(c) || c == '_' || c == ':' || c >= 0x80; };
        if (!letter(byte())) { error = kNoName; continue; }
        while (letter(byte()) || std::isdigit(byte()) || byte() == '-' || byte() == '.') ++i;
        if (byte() != ';') { error = kNoSemicolon; continue; }
        const std::string whole = s.substr(start, ++i - start), text = decodeEntities(whole);
        if (text != whole || ownEntities) out += text; else error = kUndeclared;
    }
    return out;
}
int32_t saxParse(Ctx& x, GuestPtr handler, GuestPtr user, std::string s);
GuestPtr lx_readMemory(Ctx& x, GuestPtr buffer, int32_t size, GuestPtr, GuestPtr, int32_t options) {
    constexpr int32_t kRecover = 1;
    if (!buffer || size <= 0) return 0;
    std::string s(reinterpret_cast<const char*>(hostSpan(x, buffer, uint32_t(size))), size_t(size));
    // A broken file is NULL, and only with XML_PARSE_RECOVER whatever could be read of it.
    if (!(options & kRecover) && saxParse(x, 0, 0, s) != 0) return 0;
    if (s.size() >= 3 && uint8_t(s[0]) == 0xEF && uint8_t(s[1]) == 0xBB && uint8_t(s[2]) == 0xBF) s.erase(0, 3);
    const uint32_t doc = lx_newDoc(x, 0);
    const bool ownEntities = xmlHasEntities(s);
    int32_t ignored = 0;   // errors: saxParse has reported them, or the caller wants what can be read
    std::vector<uint32_t> stack{doc};
    std::vector<std::pair<std::string, uint32_t>> spaces;   // the namespaces that are declared here, by prefix, the innermost last
    std::vector<size_t> outside;                            // how many of them there are outside of each open element
    // The local name and the namespace. A prefix that nothing declares is a part of the name, as in libxml2.
    const auto nameAndSpace = [&](const std::string& name, bool attribute) -> std::pair<std::string, uint32_t> {
        const size_t colon = name.find(':');
        const bool prefixed = colon != std::string::npos && colon > 0 && colon + 1 < name.size();
        const std::string prefix = prefixed ? name.substr(0, colon) : "", local = prefixed ? name.substr(colon + 1) : name;
        if (prefix == "xml") return {local, lx_xmlNs(x, doc)};
        if (prefixed || !attribute)   // an attribute without a prefix is in no namespace
            for (auto s = spaces.rbegin(); s != spaces.rend(); ++s) if (s->first == prefix) return {local, s->second};
        return {name, 0};
    };
    size_t i = 0;
    auto addText = [&](const std::string& raw) {
        if (stack.size() <= 1 || raw.empty()) return;
        bool allSpace = true;
        for (char c : raw) if (!std::isspace(uint8_t(c))) { allSpace = false; break; }
        if (allSpace && x.mem.read<uint32_t>(stack.back() + 12) != 0) return;
        const std::string dec = xmlText(raw, ownEntities, ignored);
        uint32_t last = x.mem.read<uint32_t>(stack.back() + 16);
        if (last && x.mem.read<uint32_t>(last + 4) == 3) {
            const uint32_t oldCt = x.mem.read<uint32_t>(last + 40);
            const std::string combined = (oldCt ? x.proc.readCString(oldCt) : "") + dec;
            x.mem.write<uint32_t>(last + 40, lx_strdupStr(x, combined));
        } else {
            lx_addChild(x, stack.back(), lx_newNodeRaw(x, 3, "text", dec));
        }
    };
    while (i < s.size()) {
        const size_t lt = s.find('<', i);
        if (lt == std::string::npos) { addText(s.substr(i)); break; }
        if (lt > i) addText(s.substr(i, lt - i));
        if (s.compare(lt, 4, "<!--") == 0) {
            const size_t e = s.find("-->", lt + 4);
            if (e == std::string::npos) break;
            i = e + 3;
        } else if (s.compare(lt, 9, "<![CDATA[") == 0) {
            const size_t e = s.find("]]>", lt + 9);
            if (e == std::string::npos) break;
            if (stack.size() > 1) lx_addChild(x, stack.back(), lx_newNodeRaw(x, 3, "text", s.substr(lt + 9, e - lt - 9)));
            i = e + 3;
        } else if (s.compare(lt, 2, "<?") == 0) {
            const size_t e = s.find("?>", lt + 2);
            if (e == std::string::npos) break;
            i = e + 2;
        } else if (s.compare(lt, 2, "<!") == 0) {
            i = std::min(xmlTypeEnd(s, lt + 2), s.size());
        } else if (s.compare(lt, 2, "</") == 0) {
            const size_t e = s.find('>', lt + 2);
            if (e == std::string::npos) break;
            if (stack.size() > 1) { stack.pop_back(); spaces.resize(outside.back()); outside.pop_back(); }
            i = e + 1;
        } else {
            size_t k = lt + 1;
            while (k < s.size() && !std::isspace(uint8_t(s[k])) && s[k] != '>' && s[k] != '/') ++k;
            const std::string rawTag = s.substr(lt + 1, k - lt - 1);
            const uint32_t elem = lx_newNodeRaw(x, 1, "");
            lx_addChild(x, stack.back(), elem);
            std::vector<std::pair<std::string, std::string>> attributes;   // a namespace can be declared after them
            const size_t spacesBefore = spaces.size();
            bool selfClose = false;
            for (;;) {
                while (k < s.size() && std::isspace(uint8_t(s[k]))) ++k;
                if (k >= s.size()) break;
                if (s[k] == '>') { ++k; break; }
                if (s[k] == '/' && k + 1 < s.size() && s[k + 1] == '>') { selfClose = true; k += 2; break; }
                if (s[k] == '/') { ++k; continue; }   // a stray one is no name, and would be read for ever
                const size_t a = k;
                while (k < s.size() && s[k] != '=' && !std::isspace(uint8_t(s[k])) && s[k] != '>' && s[k] != '/') ++k;
                std::string an = s.substr(a, k - a);
                while (k < s.size() && std::isspace(uint8_t(s[k]))) ++k;
                std::string av;
                if (k < s.size() && s[k] == '=') {
                    ++k;
                    while (k < s.size() && std::isspace(uint8_t(s[k]))) ++k;
                    if (k < s.size() && (s[k] == '"' || s[k] == '\'')) {
                        const char q = s[k];
                        const size_t e = s.find(q, k + 1);
                        if (e == std::string::npos) break;
                        av = xmlText(s.substr(k + 1, e - k - 1), ownEntities, ignored);
                        k = e + 1;
                    }
                }
                if (an == "xmlns" || an.compare(0, 6, "xmlns:") == 0) {
                    const std::string pf = an.size() > 6 ? an.substr(6) : "";
                    if (pf == "xml" || (!pf.empty() && av.empty())) continue;   // not allowed: libxml2 leaves these out
                    const uint32_t href = lx_strdupStr(x, av), prefix = pf.empty() ? 0 : lx_strdupStr(x, pf), ns = lx_newNs(x, elem, href, prefix);
                    lx_free(x, href);
                    lx_free(x, prefix);
                    spaces.emplace_back(pf, av.empty() ? 0 : ns);   // xmlns="": in none from here on
                } else if (!an.empty()) {
                    attributes.emplace_back(an, av);
                }
            }
            const auto [tagName, tagSpace] = nameAndSpace(rawTag, false);
            x.mem.write<uint32_t>(elem + 8, lx_strdupStr(x, tagName));
            x.mem.write<uint32_t>(elem + 36, tagSpace);
            for (const auto& [name, value] : attributes) {
                const auto [local, space] = nameAndSpace(name, true);
                const uint32_t attr = lx_newNodeRaw(x, 2, local);
                x.mem.write<uint32_t>(attr + 36, space);
                lx_addChild(x, attr, lx_newNodeRaw(x, 3, "text", value));
                lx_addChild(x, elem, attr);
            }
            if (selfClose) spaces.resize(spacesBefore);
            else { stack.push_back(elem); outside.push_back(spacesBefore); }
            i = k;
        }
    }
    return doc;
}
GuestPtr lx_strdup(Ctx& x, GuestPtr cur);
GuestPtr lx_parseText(Ctx& x, const std::string& text, int32_t options = 0) {
    if (text.empty()) return 0;
    const uint32_t copy = lx_strdupStr(x, text);
    const uint32_t doc = lx_readMemory(x, copy, int32_t(text.size()), 0, 0, options);
    x.proc.heap().free(copy);
    return doc;
}
std::string lx_fileText(Ctx& x, GuestPtr path) {
    std::ifstream in(x.proc.hostPath(path ? x.proc.readCString(path) : ""), std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}
GuestPtr lx_parseMemory(Ctx& x, GuestPtr buffer, int32_t size) { return lx_readMemory(x, buffer, size, 0, 0, 0); }
GuestPtr lx_parseDoc(Ctx& x, GuestPtr text) { return text ? lx_parseText(x, x.proc.readCString(text)) : 0; }
GuestPtr lx_parseFile(Ctx& x, GuestPtr path) { return lx_parseText(x, lx_fileText(x, path)); }
GuestPtr lx_readDoc(Ctx& x, GuestPtr text, GuestPtr, GuestPtr, int32_t options) { return text ? lx_parseText(x, x.proc.readCString(text), options) : 0; }
GuestPtr lx_readFile(Ctx& x, GuestPtr path, GuestPtr, int32_t options) { return lx_parseText(x, lx_fileText(x, path), options); }

// The event parser (xmlSAXUserParseMemory): cocos2d-x reads its property lists, sprite sheets and maps with it.
struct XmlTag { std::string name; std::vector<std::pair<std::string, std::string>> attributes; };
class SaxCalls {
public:
    SaxCalls(Ctx& x, GuestPtr handler, GuestPtr user) : x_(x), handler_(handler), user_(user) {
        if (handler) hostSpan(x, handler, 32 * 4);   // all of the table has to be in the game's memory
        // libxml2 uses the namespace callbacks when the handler says it is version 2 and has them.
        names_ = field(27) == 0xDEEDBEAF && (field(29) || field(30) || (!field(14) && !field(15)));
    }
    ~SaxCalls() { if (block_) x_.proc.heap().free(block_); }
    void stop() { stopped_ = true; }       // no more elements, as libxml2 does after an error; text goes on
    bool failed() const { return failed_; } // no memory for a callback's texts
    void document(bool start) { call(field(start ? 12 : 13), {user_}); }
    void open(const XmlTag& tag) {
        const uint32_t fn = field(names_ ? 29 : 14);
        if (names_) {   // a prefix means what it says until this element ends
            auto& before = outside_.emplace_back();
            for (const auto& [name, uri] : tag.attributes) {
                if (name != "xmlns" && !name.starts_with("xmlns:")) continue;
                const std::string prefix = name.size() > 6 ? name.substr(6) : "";
                const auto it = uris_.find(prefix);
                before.emplace_back(prefix, it == uris_.end() ? std::nullopt : std::optional(it->second));
                uris_[prefix] = uri;
            }
        }
        if (!fn) return;
        begin();
        if (!names_) {
            const size_t name = text(tag.name), list = pointers(tag.attributes.empty() ? 0 : tag.attributes.size() * 2 + 1);
            for (size_t i = 0; i < tag.attributes.size(); ++i) { point(list + i * 2, text(tag.attributes[i].first)); point(list + i * 2 + 1, text(tag.attributes[i].second)); }
            if (!commit()) return;
            call(fn, {user_, at(name), tag.attributes.empty() ? 0 : listAt(list)});
            return;
        }
        // (ctx, name, prefix, URI, nb_namespaces, namespaces, nb_attributes, nb_defaulted, attributes)
        std::vector<std::pair<std::string, std::string>> spaces, plain;
        for (const auto& a : tag.attributes) (a.first == "xmlns" || a.first.starts_with("xmlns:") ? spaces : plain).push_back(a);
        const auto [prefix, local] = split(tag.name);
        const size_t name = text(local), pre = prefix.empty() ? kNone : text(prefix), uri = uriText(prefix);
        const size_t ns = pointers(spaces.size() * 2), list = pointers(plain.size() * 5);
        for (size_t i = 0; i < spaces.size(); ++i) {
            if (spaces[i].first.size() > 6) point(ns + i * 2, text(spaces[i].first.substr(6)));
            point(ns + i * 2 + 1, text(spaces[i].second));
        }
        for (size_t i = 0; i < plain.size(); ++i) {
            const auto [p, l] = split(plain[i].first);
            const size_t value = text(plain[i].second);
            point(list + i * 5, text(l));
            if (!p.empty()) { point(list + i * 5 + 1, text(p)); point(list + i * 5 + 2, uriText(p)); }
            point(list + i * 5 + 3, value);
            point(list + i * 5 + 4, value + plain[i].second.size());   // the value's end
        }
        if (!commit()) return;
        call(fn, {user_, at(name), at(pre), at(uri), uint32_t(spaces.size()), spaces.empty() ? 0 : listAt(ns), uint32_t(plain.size()), 0, plain.empty() ? 0 : listAt(list)});
    }
    void close(const std::string& tag) {
        if (const uint32_t fn = field(names_ ? 30 : 15)) {
            begin();
            const auto [prefix, local] = split(tag);
            const size_t name = text(names_ ? local : tag), pre = names_ && !prefix.empty() ? text(prefix) : kNone, uri = names_ ? uriText(prefix) : kNone;
            if (commit()) call(fn, names_ ? std::vector<uint32_t>{user_, at(name), at(pre), at(uri)} : std::vector<uint32_t>{user_, at(name)});
        }
        if (outside_.empty()) return;
        for (auto& [prefix, uri] : outside_.back()) if (uri) uris_[prefix] = std::move(*uri); else uris_.erase(prefix);
        outside_.pop_back();
    }
    void characters(const std::string& value, bool cdata) {
        const uint32_t fn = cdata && field(25) ? field(25) : field(17);
        if (!fn || value.empty()) return;
        begin();
        const size_t t = text(value);
        if (commit()) x_.proc.callGuest(x_.cpu, fn, {user_, at(t), uint32_t(value.size())});
    }

private:
    static constexpr size_t kNone = SIZE_MAX;
    static std::pair<std::string, std::string> split(const std::string& name) {
        const size_t colon = name.find(':');
        return colon == std::string::npos ? std::pair{std::string(), name} : std::pair{name.substr(0, colon), name.substr(colon + 1)};
    }
    uint32_t field(uint32_t i) { return handler_ ? x_.mem.read<uint32_t>(handler_ + i * 4) : 0; }
    void call(uint32_t fn, const std::vector<uint32_t>& args) { if (fn && !stopped_) x_.proc.callGuest(x_.cpu, fn, args); }
    // One callback's names and values, laid out in one block of guest memory that is used again for the next.
    void begin() { bytes_.clear(); lists_.clear(); }
    size_t text(const std::string& v) { const size_t a = bytes_.size(); bytes_.append(v); bytes_ += '\0'; return a; }
    size_t uriText(const std::string& prefix) {
        if (prefix == "xml") return text(kXmlSpace);
        const auto it = uris_.find(prefix);
        return it == uris_.end() || it->second.empty() ? kNone : text(it->second);
    }
    size_t pointers(size_t n) { const size_t a = lists_.size(); lists_.resize(a + n, kNone); return a; }
    void point(size_t slot, size_t textAt) { lists_[slot] = textAt; }
    bool commit() {
        const uint32_t need = uint32_t(lists_.size() * 4 + bytes_.size());
        if (need > room_) {
            if (block_) x_.proc.heap().free(block_);
            block_ = x_.proc.heap().alloc(need * 2);
            room_ = block_ ? need * 2 : 0;
            if (!block_) { failed_ = stopped_ = true; return false; }
        }
        for (size_t i = 0; i < lists_.size(); ++i) x_.mem.write<uint32_t>(listAt(i), at(lists_[i]));
        if (!bytes_.empty()) std::memcpy(x_.mem.host(at(0)), bytes_.data(), bytes_.size());
        return true;
    }
    uint32_t listAt(size_t i) { return block_ + uint32_t(i) * 4; }
    uint32_t at(size_t textAt) { return textAt == kNone ? 0 : block_ + uint32_t(lists_.size() * 4 + textAt); }

    Ctx& x_;
    uint32_t handler_, user_, block_ = 0, room_ = 0;
    bool names_ = false, stopped_ = false, failed_ = false;
    std::string bytes_;
    std::vector<size_t> lists_;
    std::map<std::string, std::string> uris_;                   // what each prefix means here
    // For each open element, what the prefixes that it gives a meaning of its own meant before (nothing: no value).
    std::vector<std::vector<std::pair<std::string, std::optional<std::string>>>> outside_;
};
// The name of an element or attribute (XML 1.0, 2.3). Of the characters past ASCII every one is taken.
bool xmlName(const std::string& s) {
    const auto begins = [](char c) { return uint8_t(c) >= 0x80 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == ':'; };
    return !s.empty() && begins(s[0]) && std::all_of(s.begin(), s.end(), [&](char c) { return begins(c) || (c >= '0' && c <= '9') || c == '-' || c == '.'; });
}
// Answers libxml2's error number, 0 for a well-formed document.
int32_t saxParse(Ctx& x, GuestPtr handler, GuestPtr user, std::string s) {
    constexpr int32_t kNoMemory = 2, kEmpty = 4, kAfterEnd = 5, kLessThan = 38, kTwice = 42, kNoName = 68, kNoSpace = 65, kMismatch = 76, kUnfinished = 77;
    if (s.starts_with("\xEF\xBB\xBF")) s.erase(0, 3);
    std::string text;   // XML 1.0, 2.11: every line ends in "\n"
    for (size_t i = 0; i < s.size(); ++i) if (s[i] != '\r') text += s[i]; else if (i + 1 >= s.size() || s[i + 1] != '\n') text += '\n';
    s.swap(text);
    if (s.find('<') == std::string::npos) return kEmpty;
    SaxCalls calls(x, handler, user);
    std::vector<std::string> open;
    const auto space = [&](size_t k) { return std::isspace(uint8_t(s[k])) != 0; };
    calls.document(true);
    const bool ownEntities = xmlHasEntities(s);
    bool any = false;
    int32_t broken = 0;   // the last error: after a wrong end tag or reference the rest is still read, but there are no more elements
    for (size_t i = 0; i < s.size();) {
        if (calls.failed()) return kNoMemory;
        const size_t lt = std::min(s.find('<', i), s.size());
        if (open.empty() && s.find_first_not_of(" \t\n", i) < lt) return any ? kAfterEnd : kEmpty;
        if (lt > i && !open.empty()) {
            calls.characters(xmlText(s.substr(i, lt - i), ownEntities, broken), false);
            if (broken) calls.stop();
        }
        if (lt == s.size()) break;
        const auto until = [&](const char* mark, size_t from) { const size_t e = s.find(mark, from); return e == std::string::npos ? std::string::npos : e + std::strlen(mark); };
        if (s.compare(lt, 4, "<!--") == 0) i = until("-->", lt + 4);
        else if (s.compare(lt, 2, "<?") == 0) i = until("?>", lt + 2);
        else if (s.compare(lt, 9, "<![CDATA[") == 0) {
            if (open.empty()) return kAfterEnd;   // it is text, so it has to be in an element
            i = until("]]>", lt + 9);
            if (i != std::string::npos) calls.characters(s.substr(lt + 9, i - lt - 12), true);
        } else if (s.compare(lt, 2, "<!") == 0) {
            i = xmlTypeEnd(s, lt + 2);
        } else if (s.compare(lt, 2, "</") == 0) {
            i = until(">", lt + 2);
            if (i == std::string::npos) return kUnfinished;
            std::string name = s.substr(lt + 2, i - lt - 3);
            while (!name.empty() && std::isspace(uint8_t(name.back()))) name.pop_back();
            if (open.empty()) return kAfterEnd;
            if (open.back() != name) { broken = kMismatch; calls.stop(); }
            open.pop_back();
            calls.close(name);
        } else {
            if (any && open.empty()) return kAfterEnd;
            XmlTag tag;
            std::set<std::string> names;
            size_t k = lt + 1;
            const int32_t noName = open.empty() ? kAfterEnd : kNoName;
            while (k < s.size() && !space(k) && s[k] != '>' && s[k] != '/') tag.name += s[k++];
            if (k < s.size() && !xmlName(tag.name)) return noName;
            bool closed = false, done = false;
            while (k < s.size() && !done) {
                if (space(k)) { ++k; continue; }
                if (s[k] == '>') { ++k; done = true; break; }
                if (s.compare(k, 2, "/>") == 0) { k += 2; closed = done = true; break; }
                std::string name, value;
                while (k < s.size() && s[k] != '=' && !space(k) && s[k] != '>' && s[k] != '/') name += s[k++];
                while (k < s.size() && space(k)) ++k;
                if (k < s.size() && !xmlName(name)) return noName;
                if (k >= s.size() || s[k] != '=') return kUnfinished;
                for (++k; k < s.size() && space(k);) ++k;
                if (k >= s.size() || (s[k] != '"' && s[k] != '\'')) return kUnfinished;
                const size_t e = s.find(s[k], k + 1);
                if (e == std::string::npos) return kUnfinished;
                value = s.substr(k + 1, e - k - 1);
                for (char& c : value) if (c == '\n' || c == '\t') c = ' ';   // attribute values are normalised first
                if (value.find('<') != std::string::npos) broken = kLessThan;
                tag.attributes.emplace_back(name, xmlText(value, ownEntities, broken));
                if (!names.insert(name).second) broken = kTwice;
                k = e + 1;
                if (k < s.size() && !space(k) && s[k] != '>' && s[k] != '/') broken = kNoSpace;
                if (broken) calls.stop();
            }
            if (!done) return kUnfinished;
            any = true;
            calls.open(tag);
            if (closed) calls.close(tag.name); else open.push_back(tag.name);
            i = k;
        }
        if (i == std::string::npos) return any ? kUnfinished : kEmpty;
    }
    if (calls.failed()) return kNoMemory;
    if (!open.empty()) return kUnfinished;
    if (broken) return broken;
    calls.document(false);
    return any ? 0 : kEmpty;
}
int32_t lx_saxMemory(Ctx& x, GuestPtr handler, GuestPtr user, GuestPtr buffer, int32_t size) {
    if (!handler || !buffer || size <= 0) return -1;
    return saxParse(x, handler, user, std::string(reinterpret_cast<const char*>(hostSpan(x, buffer, uint32_t(size))), size_t(size)));
}
int32_t lx_saxFile(Ctx& x, GuestPtr handler, GuestPtr user, GuestPtr path) {
    const std::string text = lx_fileText(x, path);
    return !handler || text.empty() ? -1 : saxParse(x, handler, user, text);
}

GuestPtr lx_getProp(Ctx& x, GuestPtr node, GuestPtr name) { const uint32_t a = lx_hasProp(x, node, name); return a ? lx_nodeGetContent(x, a) : 0; }
GuestPtr lx_getNsProp(Ctx& x, GuestPtr node, GuestPtr name, GuestPtr space) { const uint32_t a = lx_hasNsProp(x, node, name, space); return a ? lx_nodeGetContent(x, a) : 0; }
GuestPtr lx_getNoNsProp(Ctx& x, GuestPtr node, GuestPtr name) { return lx_getNsProp(x, node, name, 0); }
GuestPtr lx_setProp(Ctx& x, GuestPtr node, GuestPtr name, GuestPtr value) {
    if (!node || !name) return 0;
    std::string local = x.proc.readCString(name);
    uint32_t ns = 0;   // "p:name" is in the namespace that p stands for here, and any other name in none
    if (const size_t colon = local.find(':'); colon != std::string::npos && colon > 0 && colon + 1 < local.size())
        if ((ns = lx_findNs(x, node, local.substr(0, colon)))) local.erase(0, colon + 1);
    if (const uint32_t a = lx_findProp(x, node, local, ns ? x.mem.read<uint32_t>(ns + 8) : 0)) {
        lx_setText(x, a, value ? x.proc.readCString(value) : "");
        x.mem.write<uint32_t>(a + 36, ns);   // the same address can have two prefixes
        return a;
    }
    const uint32_t a = lx_addProp(x, node, local, value);
    x.mem.write<uint32_t>(a + 36, ns);
    return a;
}
int32_t lx_removeProp(Ctx& x, GuestPtr attr) { if (!attr) return -1; lx_unlinkNode(x, attr); lx_freeTree(x, attr); return 0; }
int32_t lx_unsetProp(Ctx& x, GuestPtr node, GuestPtr name) { return lx_removeProp(x, lx_hasNsProp(x, node, name, 0)); }
GuestPtr lx_listText(Ctx& x, GuestPtr, GuestPtr list, int32_t) {
    if (!list) return 0;
    std::string out;
    for (uint32_t n = list; n; n = x.mem.read<uint32_t>(n + 24)) out += lx_collectText(x, n);
    return lx_strdupStr(x, out);
}
// xmlNewChild reads references in its content ("&lt;" is "<"); xmlNewTextChild takes it as it is.
template <bool References> GuestPtr lx_newChild(Ctx& x, GuestPtr parent, GuestPtr ns, GuestPtr name, GuestPtr content) {
    if (!parent || !name) return 0;
    const uint32_t n = lx_newNode(x, ns ? ns : x.mem.read<uint32_t>(parent + 36), name);
    if (content) lx_addChild(x, n, lx_newNodeRaw(x, 3, "text", References ? decodeEntities(x.proc.readCString(content)) : x.proc.readCString(content)));
    return lx_addChild(x, parent, n);
}
void lx_addContent(Ctx& x, GuestPtr node, GuestPtr content) {
    if (!node || !content) return;
    if (x.mem.read<uint32_t>(node + 4) != 3) { lx_addChild(x, node, lx_newText(x, content)); return; }
    const uint32_t old = x.mem.read<uint32_t>(node + 40);   // a text node keeps its text in itself
    x.mem.write<uint32_t>(node + 40, lx_strdupStr(x, (old ? x.proc.readCString(old) : "") + x.proc.readCString(content)));
    if (x.proc.heap().blockSize(old)) x.proc.heap().free(old);
}
uint32_t elementFrom(Ctx& x, uint32_t n, uint32_t step) { while (n && x.mem.read<uint32_t>(n + 4) != 1) n = x.mem.read<uint32_t>(n + step); return n; }
template <uint32_t Start, uint32_t Step> GuestPtr lx_element(Ctx& x, GuestPtr node) { return node ? elementFrom(x, x.mem.read<uint32_t>(node + Start), Step) : 0; }
uint32_t lx_elementCount(Ctx& x, GuestPtr node) {
    uint32_t n = 0;
    for (uint32_t c = lx_element<12, 24>(x, node); c; c = lx_element<24, 24>(x, c)) ++n;
    return n;
}
GuestPtr lx_lastChild(Ctx& x, GuestPtr node) { return node ? x.mem.read<uint32_t>(node + 16) : 0; }
int32_t lx_isText(Ctx& x, GuestPtr node) { return node && x.mem.read<uint32_t>(node + 4) == 3; }
int32_t lx_isBlank(Ctx& x, GuestPtr node) {
    const uint32_t type = node ? x.mem.read<uint32_t>(node + 4) : 0;
    return (type == 3 || type == 4) && lx_collectText(x, node).find_first_not_of(" \t\r\n") == std::string::npos;
}
int32_t lx_saveFile(Ctx& x, GuestPtr path, GuestPtr doc) {
    if (!path || !doc) return -1;
    const std::string text = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n" + lx_dumpNodeXml(x, doc) + "\n";
    std::ofstream out(x.proc.hostPath(x.proc.readCString(path)), std::ios::binary | std::ios::trunc);
    return out.write(text.data(), std::streamsize(text.size())).flush() ? int32_t(text.size()) : -1;
}
int32_t lx_saveFile3(Ctx& x, GuestPtr path, GuestPtr doc, uint32_t) { return lx_saveFile(x, path, doc); }
int32_t lx_saveFile4(Ctx& x, GuestPtr path, GuestPtr doc, GuestPtr, int32_t) { return lx_saveFile(x, path, doc); }
void lx_docDump4(Ctx& x, GuestPtr doc, GuestPtr memOut, GuestPtr sizeOut, uint32_t) { lx_docDumpMemory(x, doc, memOut, sizeOut); }
void lx_docDump5(Ctx& x, GuestPtr doc, GuestPtr memOut, GuestPtr sizeOut, GuestPtr, int32_t) { lx_docDumpMemory(x, doc, memOut, sizeOut); }
// xmlStr…: NULL sorts before any text.
int32_t compareText(Ctx& x, uint32_t a, uint32_t b, size_t n, bool fold) {
    if (a == b || !n) return 0;
    if (!a || !b) return a ? 1 : -1;
    // One by one: a text that is cut off by `n` need not end in a NUL, and what follows it may not be readable.
    for (; n; --n, ++a, ++b) {
        int32_t l = x.mem.read<uint8_t>(a), r = x.mem.read<uint8_t>(b);
        if (fold) l = std::tolower(l), r = std::tolower(r);
        if (l != r) return l - r;
        if (!l) break;
    }
    return 0;
}
int32_t lx_strncmp(Ctx& x, GuestPtr a, GuestPtr b, int32_t n) { return n <= 0 ? 0 : compareText(x, a, b, size_t(n), false); }
int32_t lx_strcasecmp(Ctx& x, GuestPtr a, GuestPtr b) { return compareText(x, a, b, SIZE_MAX, true); }
int32_t lx_strncasecmp(Ctx& x, GuestPtr a, GuestPtr b, int32_t n) { return n <= 0 ? 0 : compareText(x, a, b, size_t(n), true); }
GuestPtr lx_strstr(Ctx& x, GuestPtr a, GuestPtr b) {
    if (!a || !b) return 0;
    const size_t at = x.proc.readCString(a).find(x.proc.readCString(b));
    return at == std::string::npos ? 0 : a + uint32_t(at);
}
GuestPtr lx_strchr(Ctx& x, GuestPtr a, uint32_t c) {
    const size_t at = a ? x.proc.readCString(a).find(char(c)) : std::string::npos;
    return at == std::string::npos ? 0 : a + uint32_t(at);
}
// Exactly `n` bytes, whatever they are, and a NUL.
GuestPtr lx_strndup(Ctx& x, GuestPtr a, int32_t n) {
    return a && n >= 0 ? lx_strdupStr(x, std::string(reinterpret_cast<const char*>(hostSpan(x, a, uint32_t(n))), size_t(n))) : 0;
}
GuestPtr lx_strcat(Ctx& x, GuestPtr a, GuestPtr b) {   // frees the first text, as libxml2's does
    if (!b) return a;
    const uint32_t joined = lx_strdupStr(x, (a ? x.proc.readCString(a) : "") + x.proc.readCString(b));
    if (!joined) return a;   // no memory: the first text stays as it is
    lx_free(x, a);
    return joined;
}
int32_t lx_blanksDefault(Ctx&, int32_t) { return 1; }
int32_t lx_entitiesDefault(Ctx&, int32_t) { return 0; }
void lx_nothing(Ctx&) {}
GuestPtr lx_noError(Ctx&) { return 0; }

void registerLibXmlRest(Process& p) {
    using enum SupportStatus;
    p.def<&lx_parseMemory>("_xmlParseMemory");
    p.def<&lx_parseDoc>("_xmlParseDoc");
    p.def<&lx_parseFile>("_xmlParseFile");
    p.def<&lx_readDoc>("_xmlReadDoc");
    p.def<&lx_readFile>("_xmlReadFile");
    p.def<&lx_saxMemory>("_xmlSAXUserParseMemory");
    p.def<&lx_saxFile>("_xmlSAXUserParseFile");
    p.def<&lx_getProp>("_xmlGetProp");
    p.def<&lx_getNoNsProp>("_xmlGetNoNsProp");
    p.def<&lx_getNsProp>("_xmlGetNsProp");
    p.def<&lx_setProp>("_xmlSetProp");
    p.def<&lx_unsetProp>("_xmlUnsetProp");
    p.def<&lx_removeProp>("_xmlRemoveProp");
    p.def<&lx_listText>("_xmlNodeListGetString");
    p.def<&lx_newChild<true>>("_xmlNewChild");
    p.def<&lx_newChild<false>>("_xmlNewTextChild");
    p.def<&lx_addContent>("_xmlNodeAddContent");
    p.def<&lx_element<12, 24>>("_xmlFirstElementChild");
    p.def<&lx_element<24, 24>>("_xmlNextElementSibling");
    p.def<&lx_element<28, 28>>("_xmlPreviousElementSibling");
    p.def<&lx_element<16, 28>>("_xmlLastElementChild");
    p.def<&lx_elementCount>("_xmlChildElementCount");
    p.def<&lx_lastChild>("_xmlGetLastChild");
    p.def<&lx_isText>("_xmlNodeIsText");
    p.def<&lx_isBlank>("_xmlIsBlankNode");
    p.def<&lx_saveFile>("_xmlSaveFile");
    for (const char* n : {"_xmlSaveFormatFile", "_xmlSaveFileEnc"}) supportDef<&lx_saveFile3>(p, n, Approx, "always UTF-8, never indented");
    supportDef<&lx_saveFile4>(p, "_xmlSaveFormatFileEnc", Approx, "always UTF-8, never indented");
    for (const char* n : {"_xmlDocDumpFormatMemory", "_xmlDocDumpMemoryEnc"}) supportDef<&lx_docDump4>(p, n, Approx, "always UTF-8, never indented");
    supportDef<&lx_docDump5>(p, "_xmlDocDumpFormatMemoryEnc", Approx, "always UTF-8, never indented");
    p.def<&lx_strncmp>("_xmlStrncmp");
    p.def<&lx_strcasecmp>("_xmlStrcasecmp");
    p.def<&lx_strncasecmp>("_xmlStrncasecmp");
    p.def<&lx_strstr>("_xmlStrstr");
    p.def<&lx_strchr>("_xmlStrchr");
    p.def<&lx_strndup>("_xmlStrndup");
    p.def<&lx_strcat>("_xmlStrcat");
    p.def<&lx_strdup>("_xmlCharStrdup");
    supportDef<&lx_blanksDefault>(p, "_xmlKeepBlanksDefault", Approx, "the setting isn't used: blanks between elements are left out");
    supportDef<&lx_entitiesDefault>(p, "_xmlSubstituteEntitiesDefault", Approx, "the setting isn't used: entities are always replaced");
    supportDef<&lx_nothing>(p, "_xmlCheckVersion", Real, "only warns about a library older than the headers");
    supportDef<&lx_nothing>(p, "_xmlSetGenericErrorFunc", Approx, "parse errors aren't reported to the app's function");
    supportDef<&lx_nothing>(p, "_xmlResetLastError", Real, "no error is ever recorded");
    supportDef<&lx_noError>(p, "_xmlGetLastError", Approx, "parse failures are told by the result only");
}

int32_t lx_strEqual(Ctx& x, GuestPtr a, GuestPtr b) {
    if (a == b) return 1;
    if (!a || !b) return 0;
    return x.proc.readCString(a) == x.proc.readCString(b) ? 1 : 0;
}
int32_t lx_strcmp(Ctx& x, GuestPtr a, GuestPtr b) {
    if (a == b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    const int r = x.proc.readCString(a).compare(x.proc.readCString(b));
    return r < 0 ? -1 : r > 0 ? 1 : 0;
}
GuestPtr lx_strdup(Ctx& x, GuestPtr cur) { return cur ? lx_strdupStr(x, x.proc.readCString(cur)) : 0; }
int32_t lx_strlen(Ctx& x, GuestPtr str) { return str ? int32_t(x.proc.readCString(str).size()) : 0; }
GuestPtr lx_strsub(Ctx& x, GuestPtr str, int32_t start, int32_t len) {
    if (!str || start < 0 || len < 0) return 0;
    const std::string s = x.proc.readCString(str);
    if (size_t(start) >= s.size()) return lx_strdupStr(x, "");
    return lx_strdupStr(x, s.substr(size_t(start), size_t(len)));
}
GuestPtr lx_xpathNewCtx(Ctx& x, GuestPtr doc) {
    const uint32_t ctx = x.proc.heap().allocZeroed(16);
    x.mem.write<uint32_t>(ctx, doc);
    x.mem.write<uint32_t>(ctx + 4, doc);
    return ctx;
}
int32_t lx_xpathRegNs(Ctx&, GuestPtr, GuestPtr, GuestPtr) { return 0; }
void lx_matchTagRec(Ctx& x, uint32_t node, const std::string& want, std::vector<uint32_t>& out, bool recursive) {
    for (uint32_t c = x.mem.read<uint32_t>(node + 12); c; c = x.mem.read<uint32_t>(c + 24)) {
        if (x.mem.read<uint32_t>(c + 4) != 1) continue;
        const uint32_t nm = x.mem.read<uint32_t>(c + 8);
        const std::string have = nm ? x.proc.readCString(nm) : "";
        if (want == "*" || have == want) out.push_back(c);
        if (recursive) lx_matchTagRec(x, c, want, out, true);
    }
}
// XPath 1.0, 4.4: the number of a node set is that of its first node's text; other text is not a number.
double lx_xpathNumber(Ctx& x, GuestPtr object) {
    const uint32_t set = object ? x.mem.read<uint32_t>(object + 4) : 0;
    const uint32_t count = set ? x.mem.read<uint32_t>(set) : 0, nodes = count ? x.mem.read<uint32_t>(set + 8) : 0;
    if (!nodes) return std::nan("");
    const std::string text = lx_collectText(x, x.mem.read<uint32_t>(nodes));
    const size_t from = text.find_first_not_of(" \t\r\n"), to = text.find_last_not_of(" \t\r\n");
    if (from == std::string::npos) return std::nan("");
    const std::string number = text.substr(from, to - from + 1);
    // Digits with at most one point and a leading minus: no exponent, no plus, no hexadecimal.
    const size_t digits = number[0] == '-' ? 1 : 0, point = number.find('.');
    if (number.find_first_not_of("0123456789.", digits) != std::string::npos || number.find_first_of("0123456789") == std::string::npos ||
        (point != std::string::npos && number.find('.', point + 1) != std::string::npos)) return std::nan("");
    return std::strtod(number.c_str(), nullptr);
}

GuestPtr lx_xpathEval(Ctx& x, GuestPtr exprPtr, GuestPtr ctx) {
    if (!exprPtr || !ctx) return 0;
    std::string expr = x.proc.readCString(exprPtr);
    const uint32_t doc = x.mem.read<uint32_t>(ctx);
    uint32_t startNode = x.mem.read<uint32_t>(ctx + 4);
    if (!startNode) startNode = doc;
    std::vector<uint32_t> current;
    bool nextRecursive = false;
    if (expr.compare(0, 2, "//") == 0) {
        current.push_back(doc ? doc : startNode);
        nextRecursive = true;
        expr.erase(0, 2);
    } else if (expr.compare(0, 2, "./") == 0) {
        current.push_back(startNode);
        expr.erase(0, 2);
    } else if (!expr.empty() && expr[0] == '/') {
        current.push_back(doc ? doc : startNode);
        expr.erase(0, 1);
    } else {
        current.push_back(startNode);
    }
    size_t pos = 0;
    while (pos <= expr.size()) {
        size_t slash = expr.find('/', pos);
        if (slash == std::string::npos) slash = expr.size();
        std::string step = expr.substr(pos, slash - pos);
        if (!step.empty() && step != ".") {
            const size_t colon = step.find(':');
            if (colon != std::string::npos) step = step.substr(colon + 1);
            const size_t bracket = step.find('[');
            if (bracket != std::string::npos) step = step.substr(0, bracket);
            std::vector<uint32_t> next;
            if (!step.empty() && step[0] == '@') {
                const std::string attrName = step.substr(1);
                for (uint32_t n : current)
                    for (uint32_t a = x.mem.read<uint32_t>(n + 44); a; a = x.mem.read<uint32_t>(a + 24)) {
                        const uint32_t nm = x.mem.read<uint32_t>(a + 8);
                        if (attrName == "*" || (nm && x.proc.readCString(nm) == attrName)) next.push_back(a);
                    }
            } else if (step == "..") {
                for (uint32_t n : current) if (uint32_t p = x.mem.read<uint32_t>(n + 20)) next.push_back(p);
            } else {
                for (uint32_t n : current) lx_matchTagRec(x, n, step, next, nextRecursive);
            }
            current = std::move(next);
            nextRecursive = false;
        }
        if (slash + 1 < expr.size() && expr[slash + 1] == '/') {
            nextRecursive = true;
            pos = slash + 2;
        } else {
            pos = slash + 1;
        }
    }
    const uint32_t nodeSet = x.proc.heap().allocZeroed(12);
    const uint32_t tab = x.proc.heap().allocZeroed(uint32_t(current.size() * 4 + 4));
    for (size_t i = 0; i < current.size(); ++i) x.mem.write<uint32_t>(tab + uint32_t(i * 4), current[i]);
    x.mem.write<int32_t>(nodeSet + 0, int32_t(current.size()));
    x.mem.write<int32_t>(nodeSet + 4, int32_t(current.size()));
    x.mem.write<uint32_t>(nodeSet + 8, tab);
    const uint32_t obj = x.proc.heap().allocZeroed(16);
    x.mem.write<uint32_t>(obj + 0, 1 /* XPATH_NODESET */);
    x.mem.write<uint32_t>(obj + 4, nodeSet);
    return obj;
}

// -------------------------------------------- NSURLResponse / NSHTTPURLResponse ---
struct Response : ObjC::HostObject { id url = 0, mime = 0, encoding = 0, headers = 0; int64_t length = -1; int32_t status = 0; };
Response& RS(Ctx& x, id self) { return R(x).host<Response>(self); }
id resp_init(Ctx& x, id self, SEL, id url, id mime, int32_t length, id enc) {
    Response& r = RS(x, self);
    setField(x, r.url, url); setField(x, r.mime, mime); setField(x, r.encoding, enc);
    r.length = length;
    return self;
}
id http_init(Ctx& x, id self, SEL, id url, int32_t status, id, id headers) {
    Response& r = RS(x, self);
    setField(x, r.url, url);
    r.status = status;
    r.headers = headers ? id(R(x).send(x.cpu, headers, "copy")) : makeDict(x, {}, true);
    if (const id ct = headers ? dictGet(x, headers, "Content-Type") : 0) setField(x, r.mime, ct);
    if (const id cl = headers ? dictGet(x, headers, "Content-Length") : 0) r.length = std::strtoll(utf8(x, cl).c_str(), nullptr, 10);
    return self;
}
id resp_url(Ctx& x, id self, SEL) { return RS(x, self).url; }
id resp_mime(Ctx& x, id self, SEL) { return RS(x, self).mime; }
id resp_encoding(Ctx& x, id self, SEL) { return RS(x, self).encoding; }
int64_t resp_length(Ctx& x, id self, SEL) { return RS(x, self).length; }
id resp_filename(Ctx& x, id self, SEL) {
    const id url = RS(x, self).url;
    const id last = url ? id(R(x).send(x.cpu, url, "lastPathComponent")) : 0;
    return last ? last : makeString(x, "Unknown");
}
int32_t http_status(Ctx& x, id self, SEL) { return RS(x, self).status; }
id http_headers(Ctx& x, id self, SEL) { Response& r = RS(x, self); return r.headers ? r.headers : makeDict(x, {}); }
id httpc_statusString(Ctx& x, id, SEL, int32_t code) {
    static const std::pair<int, const char*> names[] = {{200, "no error"}, {201, "created"}, {204, "no content"}, {301, "moved permanently"},
        {302, "found"}, {304, "not modified"}, {400, "bad request"}, {401, "unauthorized"}, {403, "forbidden"}, {404, "not found"},
        {500, "internal server error"}, {502, "bad gateway"}, {503, "service unavailable"}};
    for (auto& [c, n] : names) if (c == code) return makeString(x, n);
    return makeString(x, code >= 500 ? "server error" : code >= 400 ? "client error" : code >= 300 ? "redirected" : "success");
}
void resp_dealloc(Ctx& x, id self, SEL) {
    if (Response* r = R(x).hostIf<Response>(self)) for (id o : {r->url, r->mime, r->encoding, r->headers}) if (o) R(x).release(x.cpu, o);
    R(x).disposeInstance(x.cpu, self);
}

// ----------------------------------------- NSHTTPCookie / NSHTTPCookieStorage ---
struct Cookie : ObjC::HostObject { id props = 0; };
id cookie_prop(Ctx& x, id self, const char* key) { Cookie* c = R(x).hostIf<Cookie>(self); return c && c->props ? dictGet(x, c->props, key) : 0; }
id cookiec_with(Ctx& x, id cls, SEL, id props) {
    if (!props || !dictGet(x, props, "Name") || !dictGet(x, props, "Value")) return 0;
    const id o = R(x).createInstance(cls);
    R(x).host<Cookie>(o).props = id(R(x).send(x.cpu, props, "copy"));
    return autoreleased(x, o);
}
id cookie_init(Ctx& x, id self, SEL, id props) {
    if (!props || !dictGet(x, props, "Name") || !dictGet(x, props, "Value")) { R(x).release(x.cpu, self); return 0; }
    R(x).host<Cookie>(self).props = id(R(x).send(x.cpu, props, "copy"));
    return self;
}
id cookie_name(Ctx& x, id self, SEL) { return cookie_prop(x, self, "Name"); }
id cookie_value(Ctx& x, id self, SEL) { return cookie_prop(x, self, "Value"); }
id cookie_domain(Ctx& x, id self, SEL) { return cookie_prop(x, self, "Domain"); }
id cookie_path(Ctx& x, id self, SEL) { const id p = cookie_prop(x, self, "Path"); return p ? p : makeString(x, "/"); }
id cookie_expires(Ctx& x, id self, SEL) { return cookie_prop(x, self, "Expires"); }
bool cookie_secure(Ctx& x, id self, SEL) { return cookie_prop(x, self, "Secure") != 0; }
bool cookie_httpOnly(Ctx& x, id self, SEL) { return cookie_prop(x, self, "HttpOnly") != 0; }
bool cookie_session(Ctx& x, id self, SEL) { return cookie_prop(x, self, "Expires") == 0; }
id cookie_props(Ctx& x, id self, SEL) { Cookie* c = R(x).hostIf<Cookie>(self); return c ? c->props : 0; }
void cookie_dealloc(Ctx& x, id self, SEL) {
    if (Cookie* c = R(x).hostIf<Cookie>(self)) if (c->props) R(x).release(x.cpu, c->props);
    R(x).disposeInstance(x.cpu, self);
}
id cookiec_fromHeaders(Ctx& x, id, SEL, id, id) { return makeArray(x, {}); }
id cookiec_requestHeaders(Ctx& x, id, SEL, id cookies) {
    std::string h;
    for (id c : cookies ? arrayItems(x, cookies) : std::vector<id>()) {
        const id n = cookie_prop(x, c, "Name"), v = cookie_prop(x, c, "Value");
        if (!n || !v) continue;
        if (!h.empty()) h += "; ";
        h += utf8(x, n) + "=" + utf8(x, v);
    }
    return h.empty() ? makeDict(x, {}) : makeDict(x, {{constString(x.proc, "Cookie"), makeString(x, h)}});
}

struct CookieJar : ObjC::HostObject { id cookies = 0; uint32_t policy = 2; };   // NSHTTPCookieAcceptPolicyOnlyFromMainDocumentDomain
CookieJar& CJ(Ctx& x, id self) { return R(x).host<CookieJar>(self); }
id jar_array(Ctx& x, id self) {
    CookieJar& j = CJ(x, self);
    if (!j.cookies) j.cookies = makeArray(x, {}, true, true);
    return j.cookies;
}
id jarc_shared(Ctx& x, id cls, SEL) {
    auto& s = ES(x);
    if (!s.sharedCookies) { s.sharedCookies = R(x).createInstance(cls); R(x).makeImmortal(s.sharedCookies); }
    return s.sharedCookies;
}
id jar_cookies(Ctx& x, id self, SEL) { return id(R(x).send(x.cpu, jar_array(x, self), "copy")); }
void jar_setCookie(Ctx& x, id self, SEL, id c) {
    if (!c) return;
    const id arr = jar_array(x, self);
    const std::string name = utf8(x, cookie_prop(x, c, "Name")), dom = cookie_prop(x, c, "Domain") ? utf8(x, cookie_prop(x, c, "Domain")) : "";
    std::vector<id> keep;
    for (id o : arrayItems(x, arr)) {
        const bool same = utf8(x, cookie_prop(x, o, "Name")) == name && (cookie_prop(x, o, "Domain") ? utf8(x, cookie_prop(x, o, "Domain")) : "") == dom;
        if (!same) keep.push_back(o);
    }
    keep.push_back(c);
    R(x).send(x.cpu, arr, "setArray:", {makeArray(x, keep)});
}
void jar_delete(Ctx& x, id self, SEL, id c) { if (c) R(x).send(x.cpu, jar_array(x, self), "removeObject:", {c}); }
id jar_forURL(Ctx& x, id self, SEL, id url) {
    const id hostObj = url ? id(R(x).send(x.cpu, url, "host")) : 0;
    const std::string host = hostObj ? utf8(x, hostObj) : "";
    std::vector<id> out;
    for (id c : arrayItems(x, jar_array(x, self))) {
        const id d = cookie_prop(x, c, "Domain");
        std::string dom = d ? utf8(x, d) : "";
        if (!dom.empty() && dom[0] == '.') dom.erase(0, 1);
        if (dom.empty() || host == dom || (host.size() > dom.size() && host.compare(host.size() - dom.size(), dom.size(), dom) == 0 && host[host.size() - dom.size() - 1] == '.'))
            out.push_back(c);
    }
    return makeArray(x, out);
}
void jar_setCookiesForURL(Ctx& x, id self, SEL, id cookies, id, id) { for (id c : cookies ? arrayItems(x, cookies) : std::vector<id>()) jar_setCookie(x, self, 0, c); }
uint32_t jar_policy(Ctx& x, id self, SEL) { return CJ(x, self).policy; }
void jar_setPolicy(Ctx& x, id self, SEL, uint32_t p) { CJ(x, self).policy = p; }

// ---------------------------------------------------------- NSURLProtocol ---
bool proto_yes(Ctx&, id, SEL, id) { return true; }
bool proto_no(Ctx&, id, SEL, id) { return false; }
void proto_ignore(Ctx&, id, SEL, id) {}
id proto_nil2(Ctx&, id, SEL, id, id) { return 0; }
void proto_ignore3(Ctx&, id, SEL, id, id, id) {}

// ---------------------------------------------------------------- NSCache ---
struct CacheData : ObjC::HostObject { id dict = 0, name = 0, delegate = 0; uint32_t countLimit = 0, costLimit = 0; std::vector<id> order; };
CacheData& CD(Ctx& x, id self) {
    CacheData& c = R(x).host<CacheData>(self);
    if (!c.dict) c.dict = makeDict(x, {}, true, true);
    return c;
}
id cache_object(Ctx& x, id self, SEL, id key) { return key ? dictGet(x, CD(x, self).dict, key) : 0; }
void cache_set(Ctx& x, id self, SEL, id obj, id key) {
    if (!key) return;
    CacheData& c = CD(x, self);
    if (!obj) { R(x).send(x.cpu, c.dict, "removeObjectForKey:", {key}); return; }
    R(x).send(x.cpu, c.dict, "setObject:forKey:", {obj, key});
    if (c.countLimit) {
        const uint32_t n = uint32_t(R(x).send(x.cpu, c.dict, "count"));
        if (n > c.countLimit) {
            // Evict an arbitrary entry other than the one just added.
            for (id k : arrayItems(x, id(R(x).send(x.cpu, c.dict, "allKeys")))) {
                if (k != key) { R(x).send(x.cpu, c.dict, "removeObjectForKey:", {k}); break; }
            }
        }
    }
}
void cache_setCost(Ctx& x, id self, SEL s, id obj, id key, uint32_t) { cache_set(x, self, s, obj, key); }
void cache_remove(Ctx& x, id self, SEL, id key) { if (key) R(x).send(x.cpu, CD(x, self).dict, "removeObjectForKey:", {key}); }
void cache_removeAll(Ctx& x, id self, SEL) { R(x).send(x.cpu, CD(x, self).dict, "removeAllObjects"); }
uint32_t cache_countLimit(Ctx& x, id self, SEL) { return CD(x, self).countLimit; }
void cache_setCountLimit(Ctx& x, id self, SEL, uint32_t n) { CD(x, self).countLimit = n; }
uint32_t cache_costLimit(Ctx& x, id self, SEL) { return CD(x, self).costLimit; }
void cache_setCostLimit(Ctx& x, id self, SEL, uint32_t n) { CD(x, self).costLimit = n; }
id cache_name(Ctx& x, id self, SEL) { CacheData& c = CD(x, self); return c.name ? c.name : makeString(x, ""); }
void cache_setName(Ctx& x, id self, SEL, id n) { setField(x, CD(x, self).name, n); }
id cache_delegate(Ctx& x, id self, SEL) { return CD(x, self).delegate; }
void cache_setDelegate(Ctx& x, id self, SEL, id d) { CD(x, self).delegate = d; }
void cache_ignoreBool(Ctx&, id, SEL, bool) {}
bool cache_yes(Ctx&, id, SEL) { return true; }
void cache_dealloc(Ctx& x, id self, SEL) {
    if (CacheData* c = R(x).hostIf<CacheData>(self)) for (id o : {c->dict, c->name}) if (o) R(x).release(x.cpu, o);
    R(x).disposeInstance(x.cpu, self);
}

// ------------------------------------------ NSUbiquitousKeyValueStore ---
// No iCloud: the store is kept on the device, in the app's sandbox, so games that
// save through it keep their progress across launches.
struct KVSData : ObjC::HostObject { id dict = 0; };
std::string kvsPath(Ctx& x) { return x.proc.homePath() + "/Library/Preferences/HydrogenVM.UbiquitousKeyValueStore.plist"; }
KVSData& KVSD(Ctx& x, id self) {
    KVSData& d = R(x).host<KVSData>(self);
    if (!d.dict) {
        std::error_code ec;
        if (const std::string file = x.proc.fenced(kvsPath(x)); std::filesystem::exists(file, ec)) {
            try {
                if (auto v = Plist::parseFile(file); v && v->type == Plist::Value::Type::Dict)
                    d.dict = R(x).retain(x.cpu, plistToObject(x, *v, true));
            } catch (const std::exception& e) {
                x.proc.logf(LogLevel::Warning, "NSUbiquitousKeyValueStore: ignoring unreadable store: %s", e.what());
            }
        }
        if (!d.dict) d.dict = makeDict(x, {}, true, true);
    }
    return d;
}
bool kvsSave(Ctx& x, KVSData& d) {
    Plist::ValuePtr v = objectToPlist(x, d.dict);
    if (!v) return false;
    x.proc.makeFolder(x.proc.homePath() + "/Library/Preferences");
    if (x.proc.writeFile(kvsPath(x), Plist::toXml(*v))) return true;
    x.proc.logf(LogLevel::Warning, "NSUbiquitousKeyValueStore: can't write %s", kvsPath(x).c_str());
    return false;
}
id kvs_default(Ctx& x, id cls, SEL) {
    static const char sharedKey = 0; uint32_t& shared = x.proc.processSlot(&sharedKey);
    if (!shared) { shared = R(x).createInstance(cls); R(x).makeImmortal(shared); }
    return shared;
}
id kvs_object(Ctx& x, id self, SEL, id key) { return key ? dictGet(x, KVSD(x, self).dict, key) : 0; }
void kvs_setObject(Ctx& x, id self, SEL, id obj, id key) {
    if (!key) return;
    KVSData& d = KVSD(x, self);
    if (!obj) R(x).send(x.cpu, d.dict, "removeObjectForKey:", {key});
    else R(x).send(x.cpu, d.dict, "setObject:forKey:", {obj, key});
    kvsSave(x, d);
}
id kvs_string(Ctx& x, id self, SEL, id key) {
    const id v = kvs_object(x, self, 0, key);
    return v && isString(x, v) ? v : 0;
}
void kvs_setString(Ctx& x, id self, SEL s, id str, id key) { kvs_setObject(x, self, s, str, key); }
id kvs_array(Ctx& x, id self, SEL, id key) {
    const id v = kvs_object(x, self, 0, key);
    return v && isArray(x, v) ? v : 0;
}
void kvs_setArray(Ctx& x, id self, SEL s, id arr, id key) { kvs_setObject(x, self, s, arr, key); }
id kvs_dict(Ctx& x, id self, SEL, id key) {
    const id v = kvs_object(x, self, 0, key);
    return v && isDict(x, v) ? v : 0;
}
void kvs_setDict(Ctx& x, id self, SEL s, id dict, id key) { kvs_setObject(x, self, s, dict, key); }
id kvs_data(Ctx& x, id self, SEL, id key) {
    const id v = kvs_object(x, self, 0, key);
    return v && isData(x, v) ? v : 0;
}
void kvs_setData(Ctx& x, id self, SEL s, id data, id key) { kvs_setObject(x, self, s, data, key); }
int64_t kvs_longLong(Ctx& x, id self, SEL, id key) {
    const id v = kvs_object(x, self, 0, key);
    return v ? numberInt(x, v) : 0;
}
void kvs_setLongLong(Ctx& x, id self, SEL, int64_t v, id key) {
    kvs_setObject(x, self, 0, makeNumberInt(x, v), key);
}
bool kvs_bool(Ctx& x, id self, SEL, id key) {
    const id v = kvs_object(x, self, 0, key);
    return v ? numberInt(x, v) != 0 : false;
}
void kvs_setBool(Ctx& x, id self, SEL, bool b, id key) {
    kvs_setObject(x, self, 0, makeNumberInt(x, b ? 1 : 0), key);
}
double kvs_double(Ctx& x, id self, SEL, id key) {
    const id v = kvs_object(x, self, 0, key);
    return v ? numberDouble(x, v) : 0.0;
}
void kvs_setDouble(Ctx& x, id self, SEL, double v, id key) {
    kvs_setObject(x, self, 0, makeNumberDouble(x, v), key);
}
void kvs_remove(Ctx& x, id self, SEL, id key) {
    if (!key) return;
    KVSData& d = KVSD(x, self);
    R(x).send(x.cpu, d.dict, "removeObjectForKey:", {key});
    kvsSave(x, d);
}
bool kvs_sync(Ctx& x, id self, SEL) { return kvsSave(x, KVSD(x, self)); }
id kvs_dictRep(Ctx& x, id self, SEL) { return id(R(x).send(x.cpu, KVSD(x, self).dict, "copy")); }

// ------------------------------------------------------- NSDecimalNumber ---
// Backed by double: exact enough for prices and scores, not for accounting.
double numArg(Ctx& x, id n) { return n ? numberDouble(x, n) : 0.0; }
id dec_fromString(Ctx& x, id, SEL, id s) {
    if (!s) return makeNumberDouble(x, NAN);
    const std::string v = utf8(x, s);
    char* end = nullptr;
    const double d = std::strtod(v.c_str(), &end);
    return makeNumberDouble(x, end == v.c_str() ? NAN : d);
}
id dec_fromStringLocale(Ctx& x, id c, SEL s, id str, id) { return dec_fromString(x, c, s, str); }
// +decimalNumberWithMantissa:(unsigned long long) exponent:(short) isNegative:(BOOL) — mantissa in r2:r3.
void dec_mantissa(Ctx& x) {
    const uint64_t m = (uint64_t(x.cpu.r[3]) << 32) | x.cpu.r[2];
    const uint32_t sp = x.cpu.r[CPU::kSP];
    const int16_t e = int16_t(x.mem.read<uint32_t>(sp));
    const bool neg = (x.mem.read<uint32_t>(sp + 4) & 0xFF) != 0;
    double v = double(m) * std::pow(10.0, double(e));
    x.cpu.r[0] = makeNumberDouble(x, neg ? -v : v);
}
id dec_zero(Ctx& x, id, SEL) { return makeNumberDouble(x, 0); }
id dec_one(Ctx& x, id, SEL) { return makeNumberDouble(x, 1); }
id dec_nan(Ctx& x, id, SEL) { return makeNumberDouble(x, NAN); }
id dec_max(Ctx& x, id, SEL) { return makeNumberDouble(x, 1e38); }
id dec_min(Ctx& x, id, SEL) { return makeNumberDouble(x, -1e38); }
id dec_add(Ctx& x, id self, SEL, id o) { return makeNumberDouble(x, numArg(x, self) + numArg(x, o)); }
id dec_sub(Ctx& x, id self, SEL, id o) { return makeNumberDouble(x, numArg(x, self) - numArg(x, o)); }
id dec_mul(Ctx& x, id self, SEL, id o) { return makeNumberDouble(x, numArg(x, self) * numArg(x, o)); }
id dec_div(Ctx& x, id self, SEL, id o) {
    const double b = numArg(x, o);
    if (b == 0) throw std::runtime_error("NSDecimalNumberDivideByZeroException: NSDecimalNumber divide by zero exception");
    return makeNumberDouble(x, numArg(x, self) / b);
}
id dec_add2(Ctx& x, id self, SEL s, id o, id) { return dec_add(x, self, s, o); }
id dec_sub2(Ctx& x, id self, SEL s, id o, id) { return dec_sub(x, self, s, o); }
id dec_mul2(Ctx& x, id self, SEL s, id o, id) { return dec_mul(x, self, s, o); }
id dec_div2(Ctx& x, id self, SEL s, id o, id) { return dec_div(x, self, s, o); }
id dec_pow(Ctx& x, id self, SEL, uint32_t p) { return makeNumberDouble(x, std::pow(numArg(x, self), double(p))); }
id dec_mulPow10(Ctx& x, id self, SEL, int32_t p) { return makeNumberDouble(x, numArg(x, self) * std::pow(10.0, double(int16_t(p)))); }
id dec_round(Ctx& x, id self, SEL, id behavior) {
    // NSDecimalNumberHandler: scale (short) and rounding mode; default: plain rounding to `scale` places.
    int scale = 0;
    if (behavior && R(x).respondsTo(behavior, R(x).sel("scale"))) scale = int16_t(R(x).send(x.cpu, behavior, "scale"));
    const double f = std::pow(10.0, scale);
    return makeNumberDouble(x, std::round(numArg(x, self) * f) / f);
}
id dec_self(Ctx&, id self, SEL) { return self; }
id dech_default(Ctx& x, id cls, SEL) { return autoreleased(x, R(x).createInstance(cls)); }
id dech_init(Ctx&, id self, SEL, uint32_t, int32_t, bool, bool, bool, bool) { return self; }
int16_t dech_scale(Ctx&, id, SEL) { return 2; }

} // namespace

void registerFoundationExtras(Process& p, ObjC::Runtime& r) {
    ExtrasState& s = p.service<ExtrasState>();
    ObjC::ClassBuilder sc = r.defineClass("NSScanner", "NSObject");
    s.scanner = sc.cls();
    sc.cm<&scc_with>("scannerWithString:").cm<&scc_with>("localizedScannerWithString:")
      .m<&sc_init>("initWithString:").m<&sc_string>("string")
      .m<&sc_location>("scanLocation", "I@:").m<&sc_setLocation>("setScanLocation:", "v@:I").m<&sc_atEnd>("isAtEnd", "c@:")
      .m<&sc_skip>("charactersToBeSkipped").m<&sc_setSkip>("setCharactersToBeSkipped:", "v@:@")
      .m<&sc_caseSensitive>("caseSensitive", "c@:").m<&sc_setCaseSensitive>("setCaseSensitive:", "v@:c")
      .m<&sc_scanInt>("scanInt:", "c@:^i").m<&sc_scanInt>("scanInteger:", "c@:^i").m<&sc_scanLongLong>("scanLongLong:", "c@:^q")
      .m<&sc_scanHexInt>("scanHexInt:", "c@:^I").m<&sc_scanHexLongLong>("scanHexLongLong:", "c@:^Q")
      .m<&sc_scanFloat>("scanFloat:", "c@:^f").m<&sc_scanDouble>("scanDouble:", "c@:^d")
      .m<&sc_scanString>("scanString:intoString:", "c@:@^@").m<&sc_scanUpToString>("scanUpToString:intoString:", "c@:@^@")
      .m<&sc_scanCharacters>("scanCharactersFromSet:intoString:", "c@:@^@")
      .m<&sc_scanUpToCharacters>("scanUpToCharactersFromSet:intoString:", "c@:@^@")
      .m<&sc_dealloc>("dealloc", "v@:");

    ObjC::ClassBuilder xp = r.defineClass("NSXMLParser", "NSObject");
    s.xmlParser = xp.cls();
    xp.m<&xml_initWithData>("initWithData:").m<&xml_initWithURL>("initWithContentsOfURL:").m<&xml_initWithStream>("initWithStream:")
      .m<&xml_delegate>("delegate").m<&xml_setDelegate>("setDelegate:", "v@:@")
      .m<&xml_setNamespaces>("setShouldProcessNamespaces:", "v@:c").m<&xml_ignoreBool>("setShouldReportNamespacePrefixes:", "v@:c")
      .m<&xml_ignoreBool>("setShouldResolveExternalEntities:", "v@:c")
      .m<&xml_parse>("parse", "c@:").m<&xml_abort>("abortParsing", "v@:").m<&xml_error>("parserError")
      .m<&xml_line>("lineNumber", "i@:").m<&xml_column>("columnNumber", "i@:").m<&xml_dealloc>("dealloc", "v@:");
    p.mem().write<uint32_t>(p.defineDataBlock("_NSXMLParserErrorDomain", 4), constString(p, "NSXMLParserErrorDomain"));

    ObjC::ClassBuilder ur = r.defineClass("NSURLResponse", "NSObject");
    s.urlResponse = ur.cls();
    ur.m<&resp_init>("initWithURL:MIMEType:expectedContentLength:textEncodingName:", "@@:@@i@")
      .m<&resp_url>("URL").m<&resp_mime>("MIMEType").m<&resp_encoding>("textEncodingName")
      .m<&resp_length>("expectedContentLength", "q@:").m<&resp_filename>("suggestedFilename").m<&resp_dealloc>("dealloc", "v@:");
    ObjC::ClassBuilder hr = r.defineClass("NSHTTPURLResponse", "NSURLResponse");
    s.httpResponse = hr.cls();
    hr.m<&http_init>("initWithURL:statusCode:HTTPVersion:headerFields:", "@@:@i@@").m<&http_status>("statusCode", "i@:")
      .m<&http_headers>("allHeaderFields").cm<&httpc_statusString>("localizedStringForStatusCode:", "@@:i");
    r.defineClass("NSCachedURLResponse", "NSObject");

    ObjC::ClassBuilder ck = r.defineClass("NSHTTPCookie", "NSObject");
    s.cookie = ck.cls();
    ck.cm<&cookiec_with>("cookieWithProperties:").cm<&cookiec_fromHeaders>("cookiesWithResponseHeaderFields:forURL:")
      .cm<&cookiec_requestHeaders>("requestHeaderFieldsWithCookies:")
      .m<&cookie_init>("initWithProperties:").m<&cookie_name>("name").m<&cookie_value>("value").m<&cookie_domain>("domain")
      .m<&cookie_path>("path").m<&cookie_expires>("expiresDate").m<&cookie_secure>("isSecure", "c@:")
      .m<&cookie_httpOnly>("isHTTPOnly", "c@:").m<&cookie_session>("isSessionOnly", "c@:").m<&cookie_props>("properties")
      .m<&cookie_dealloc>("dealloc", "v@:");
    ObjC::ClassBuilder cs = r.defineClass("NSHTTPCookieStorage", "NSObject");
    s.cookieStorage = cs.cls();
    cs.cm<&jarc_shared>("sharedHTTPCookieStorage").m<&jar_cookies>("cookies").m<&jar_setCookie>("setCookie:", "v@:@")
      .m<&jar_delete>("deleteCookie:", "v@:@").m<&jar_forURL>("cookiesForURL:")
      .m<&jar_setCookiesForURL>("setCookies:forURL:mainDocumentURL:", "v@:@@@")
      .m<&jar_policy>("cookieAcceptPolicy", "I@:").m<&jar_setPolicy>("setCookieAcceptPolicy:", "v@:I");
    for (const char* n : {"_NSHTTPCookieComment", "_NSHTTPCookieCommentURL", "_NSHTTPCookieDiscard", "_NSHTTPCookieMaximumAge",
                          "_NSHTTPCookiePort", "_NSHTTPCookieManagerCookiesChangedNotification",
                          "_NSHTTPCookieManagerAcceptPolicyChangedNotification"})
        p.mem().write<uint32_t>(p.defineDataBlock(n, 4), constString(p, n + 1));

    ObjC::ClassBuilder pr = r.defineClass("NSURLProtocol", "NSObject");
    pr.cm<&proto_yes>("registerClass:", "c@:#").cm<&proto_ignore>("unregisterClass:", "v@:#").cm<&proto_no>("canInitWithRequest:", "c@:@")
      .cm<&proto_nil2>("propertyForKey:inRequest:").cm<&proto_ignore3>("setProperty:forKey:inRequest:", "v@:@@@")
      .cm<&proto_nil2>("removePropertyForKey:inRequest:");

    ObjC::ClassBuilder ca = r.defineClass("NSCache", "NSObject");
    s.cache = ca.cls();
    ca.m<&cache_object>("objectForKey:").m<&cache_set>("setObject:forKey:", "v@:@@").m<&cache_setCost>("setObject:forKey:cost:", "v@:@@I")
      .m<&cache_remove>("removeObjectForKey:", "v@:@").m<&cache_removeAll>("removeAllObjects", "v@:")
      .m<&cache_countLimit>("countLimit", "I@:").m<&cache_setCountLimit>("setCountLimit:", "v@:I")
      .m<&cache_costLimit>("totalCostLimit", "I@:").m<&cache_setCostLimit>("setTotalCostLimit:", "v@:I")
      .m<&cache_name>("name").m<&cache_setName>("setName:", "v@:@").m<&cache_delegate>("delegate").m<&cache_setDelegate>("setDelegate:", "v@:@")
      .m<&cache_yes>("evictsObjectsWithDiscardedContent", "c@:").m<&cache_ignoreBool>("setEvictsObjectsWithDiscardedContent:", "v@:c")
      .m<&cache_dealloc>("dealloc", "v@:");

    ObjC::ClassBuilder kvs = r.defineClass("NSUbiquitousKeyValueStore", "NSObject");
    kvs.cm<&kvs_default>("defaultStore").cm<&kvs_default>("defaultKeyValueStore")
       .m<&kvs_object>("objectForKey:").m<&kvs_setObject>("setObject:forKey:", "v@:@@")
       .m<&kvs_string>("stringForKey:").m<&kvs_setString>("setString:forKey:", "v@:@@")
       .m<&kvs_array>("arrayForKey:").m<&kvs_setArray>("setArray:forKey:", "v@:@@")
       .m<&kvs_dict>("dictionaryForKey:").m<&kvs_setDict>("setDictionary:forKey:", "v@:@@")
       .m<&kvs_data>("dataForKey:").m<&kvs_setData>("setData:forKey:", "v@:@@")
       .m<&kvs_longLong>("longLongForKey:", "q@:@")
       .method("setLongLong:forKey:", [](Ctx& x) {
           const uint64_t val = (uint64_t(x.cpu.r[3]) << 32) | x.cpu.r[2];
           const id key = x.mem.read<uint32_t>(x.cpu.r[CPU::kSP]);
           kvs_setLongLong(x, x.cpu.r[0], 0, int64_t(val), key);
       }, "v@:q@")
       .m<&kvs_bool>("boolForKey:", "c@:@").m<&kvs_setBool>("setBool:forKey:", "v@:c@")
       .m<&kvs_double>("doubleForKey:", "d@:@")
       .method("setDouble:forKey:", [](Ctx& x) {
           const uint64_t bits = (uint64_t(x.cpu.r[3]) << 32) | x.cpu.r[2];
           double val; std::memcpy(&val, &bits, 8);
           const id key = x.mem.read<uint32_t>(x.cpu.r[CPU::kSP]);
           kvs_setDouble(x, x.cpu.r[0], 0, val, key);
       }, "v@:d@")
       .m<&kvs_remove>("removeObjectForKey:", "v@:@")
       .m<&kvs_sync>("synchronize", "c@:")
       .m<&kvs_dictRep>("dictionaryRepresentation");
    p.mem().write<uint32_t>(p.defineDataBlock("_NSUbiquitousKeyValueStoreDidChangeExternallyNotification", 4), constString(p, "NSUbiquitousKeyValueStoreDidChangeExternallyNotification"));

    // CoreData option and store-type constants (Issue #310)
    p.mem().write<uint32_t>(p.defineDataBlock("_NSSQLiteStoreType", 4), constString(p, "SQLite"));
    p.mem().write<uint32_t>(p.defineDataBlock("_NSBinaryStoreType", 4), constString(p, "Binary"));
    p.mem().write<uint32_t>(p.defineDataBlock("_NSInMemoryStoreType", 4), constString(p, "InMemory"));
    p.mem().write<uint32_t>(p.defineDataBlock("_NSMigratePersistentStoresAutomaticallyOption", 4), constString(p, "NSMigratePersistentStoresAutomaticallyOption"));
    p.mem().write<uint32_t>(p.defineDataBlock("_NSInferMappingModelAutomaticallyOption", 4), constString(p, "NSInferMappingModelAutomaticallyOption"));
    p.mem().write<uint32_t>(p.defineDataBlock("_NSSQLitePragmasOption", 4), constString(p, "NSSQLitePragmasOption"));
    p.mem().write<uint32_t>(p.defineDataBlock("_NSReadOnlyPersistentStoreOption", 4), constString(p, "NSReadOnlyPersistentStoreOption"));

    ObjC::ClassBuilder dn = r.defineClass("NSDecimalNumber", "NSNumber");
    dn.cm<&dec_fromString>("decimalNumberWithString:").cm<&dec_fromStringLocale>("decimalNumberWithString:locale:")
      .cm<&dec_zero>("zero").cm<&dec_one>("one").cm<&dec_nan>("notANumber").cm<&dec_max>("maximumDecimalNumber")
      .cm<&dec_min>("minimumDecimalNumber");
    dn.classMethod("decimalNumberWithMantissa:exponent:isNegative:", dec_mantissa, "@@:Qsc");
    // Arithmetic on any NSNumber (our decimal numbers are NSNumbers underneath).
    r.builder(r.getClass("NSNumber"))
        .m<&dec_add>("decimalNumberByAdding:").m<&dec_sub>("decimalNumberBySubtracting:")
        .m<&dec_mul>("decimalNumberByMultiplyingBy:").m<&dec_div>("decimalNumberByDividingBy:")
        .m<&dec_add2>("decimalNumberByAdding:withBehavior:").m<&dec_sub2>("decimalNumberBySubtracting:withBehavior:")
        .m<&dec_mul2>("decimalNumberByMultiplyingBy:withBehavior:").m<&dec_div2>("decimalNumberByDividingBy:withBehavior:")
        .m<&dec_pow>("decimalNumberByRaisingToPower:", "@@:I").m<&dec_mulPow10>("decimalNumberByMultiplyingByPowerOf10:", "@@:s")
        .m<&dec_round>("decimalNumberByRoundingAccordingToBehavior:");
    ObjC::ClassBuilder dh = r.defineClass("NSDecimalNumberHandler", "NSObject");
    dh.cm<&dech_default>("defaultDecimalNumberHandler")
      .m<&dech_init>("initWithRoundingMode:scale:raiseOnExactness:raiseOnOverflow:raiseOnUnderflow:raiseOnDivideByZero:", "@@:Isccccc")
      .m<&dech_scale>("scale", "s@:");
    for (const char* n : {"_NSDecimalNumberExactnessException", "_NSDecimalNumberOverflowException", "_NSDecimalNumberUnderflowException",
                          "_NSDecimalNumberDivideByZeroException"})
        p.mem().write<uint32_t>(p.defineDataBlock(n, 4), constString(p, n + 1));
    (void)dec_self;

    // NSRegularExpression & NSTextCheckingResult
    struct TextMatchData : ObjC::HostObject {
        id regex = 0;
        std::vector<Range> ranges;
    };
    struct RegexData : ObjC::HostObject {
        id pattern = 0;
        uint32_t options = 0;
        std::regex re;
        uint32_t groups = 0;
    };
    ObjC::ClassBuilder tcr = r.defineClass("NSTextCheckingResult", "NSObject");
    tcr.method("range", [](Ctx& x) {
        const GuestPtr sret = x.cpu.r[0];
        const id self = x.cpu.r[1];
        auto* d = R(x).hostIf<TextMatchData>(self);
        writeRange(x, sret, (d && !d->ranges.empty()) ? d->ranges[0] : Range{kNotFound, 0});
    }, "{_NSRange=II}@:");
    tcr.method("rangeAtIndex:", [](Ctx& x) {
        const GuestPtr sret = x.cpu.r[0];
        const id self = x.cpu.r[1];
        const uint32_t idx = x.cpu.r[3];
        auto* d = R(x).hostIf<TextMatchData>(self);
        writeRange(x, sret, (d && idx < d->ranges.size()) ? d->ranges[idx] : Range{kNotFound, 0});
    }, "{_NSRange=II}@:I");
    tcr.method("numberOfRanges", [](Ctx& x) {
        auto* d = R(x).hostIf<TextMatchData>(x.cpu.r[0]);
        x.cpu.r[0] = d ? uint32_t(d->ranges.size()) : 0;
    }, "I@:");
    tcr.method("resultType", [](Ctx& x) { x.cpu.r[0] = 1024; x.cpu.r[1] = 0; }, "Q@:");
    tcr.method("regularExpression", [](Ctx& x) {
        auto* d = R(x).hostIf<TextMatchData>(x.cpu.r[0]);
        x.cpu.r[0] = d ? d->regex : 0;
    }, "@@:");
    tcr.method("dealloc", [](Ctx& x) {
        const id self = x.cpu.r[0];
        auto* d = R(x).hostIf<TextMatchData>(self);
        if (d && d->regex) R(x).release(x.cpu, d->regex);
        R(x).disposeInstance(x.cpu, self);
    }, "v@:");

    ObjC::ClassBuilder rx = r.defineClass("NSRegularExpression", "NSObject");
    const Class tcrCls = tcr.cls();
    auto initRegex = [](Ctx& x, id self, id pat, uint32_t opts, GuestPtr errOut) -> id {
        if (errOut) x.mem.write<uint32_t>(errOut, 0);
        if (!pat) { R(x).release(x.cpu, self); return 0; }
        auto& d = R(x).host<RegexData>(self);
        d.pattern = id(R(x).send(x.cpu, pat, "copy"));
        d.options = opts;
        std::regex_constants::syntax_option_type flags = std::regex::ECMAScript;
        if (opts & 1 /* NSRegularExpressionCaseInsensitive */) flags |= std::regex::icase;
        try {
            d.re = std::regex(utf8(x, pat), flags);
            d.groups = uint32_t(d.re.mark_count());
        } catch (...) {
            d.groups = 0;
        }
        return self;
    };
    auto collectMatches = [tcrCls](Ctx& x, id self, id strObj, uint32_t loc, uint32_t len) -> std::vector<id> {
        std::vector<id> out;
        auto* d = R(x).hostIf<RegexData>(self);
        if (!d || !strObj) return out;
        const std::string s = utf8(x, strObj);
        const size_t start = std::min<size_t>(loc, s.size());
        const size_t end = std::min<size_t>(start + len, s.size());
        try {
            auto begin = std::sregex_iterator(s.begin() + long(start), s.begin() + long(end), d->re);
            auto finish = std::sregex_iterator();
            for (auto it = begin; it != finish; ++it) {
                const std::smatch& m = *it;
                const id res = R(x).createInstance(tcrCls);
                auto& md = R(x).host<TextMatchData>(res);
                md.regex = R(x).retain(x.cpu, self);
                for (size_t i = 0; i < m.size(); ++i) {
                    if (m[i].matched) md.ranges.push_back({uint32_t(start + size_t(m.position(i))), uint32_t(m.length(i))});
                    else md.ranges.push_back({kNotFound, 0});
                }
                out.push_back(autoreleased(x, res));
            }
        } catch (...) {}
        return out;
    };
    rx.classMethod("regularExpressionWithPattern:options:error:", [initRegex](Ctx& x) {
        const id cls = x.cpu.r[0];
        const id inst = R(x).createInstance(cls);
        const GuestPtr errOut = x.mem.read<uint32_t>(x.cpu.r[CPU::kSP]);
        const id r = initRegex(x, inst, x.cpu.r[2], x.cpu.r[3], errOut);
        x.cpu.r[0] = r ? autoreleased(x, r) : 0;
    }, "@@:@I^@");
    rx.classMethod("escapedPatternForString:", [](Ctx& x) { x.cpu.r[0] = x.cpu.r[2]; }, "@@:@");
    rx.classMethod("escapedTemplateForString:", [](Ctx& x) { x.cpu.r[0] = x.cpu.r[2]; }, "@@:@");
    rx.method("initWithPattern:options:error:", [initRegex](Ctx& x) {
        const GuestPtr errOut = x.mem.read<uint32_t>(x.cpu.r[CPU::kSP]);
        x.cpu.r[0] = initRegex(x, x.cpu.r[0], x.cpu.r[2], x.cpu.r[3], errOut);
    }, "@@:@I^@");
    // NSRegularExpression is immutable: an owning copy can share the compiled
    // expression, but must outlive the original owner's autorelease pool.
    rx.method("copyWithZone:", [](Ctx& x) { x.cpu.r[0] = retainObj(x, x.cpu.r[0]); }, "@@:^v");
    rx.method("dealloc", [](Ctx& x) {
        const id self = x.cpu.r[0];
        auto* d = R(x).hostIf<RegexData>(self);
        if (d && d->pattern) R(x).release(x.cpu, d->pattern);
        R(x).disposeInstance(x.cpu, self);
    }, "v@:");
    rx.method("pattern", [](Ctx& x) {
        auto* d = R(x).hostIf<RegexData>(x.cpu.r[0]);
        x.cpu.r[0] = d ? d->pattern : makeString(x, "");
    }, "@@:");
    rx.method("options", [](Ctx& x) {
        auto* d = R(x).hostIf<RegexData>(x.cpu.r[0]);
        x.cpu.r[0] = d ? d->options : 0;
    }, "I@:");
    rx.method("numberOfCaptureGroups", [](Ctx& x) {
        auto* d = R(x).hostIf<RegexData>(x.cpu.r[0]);
        x.cpu.r[0] = d ? d->groups : 0;
    }, "I@:");
    rx.method("matchesInString:options:range:", [collectMatches](Ctx& x) {
        const uint32_t sp = x.cpu.r[CPU::kSP];
        const auto m = collectMatches(x, x.cpu.r[0], x.cpu.r[2], x.mem.read<uint32_t>(sp), x.mem.read<uint32_t>(sp + 4));
        x.cpu.r[0] = makeArray(x, m);
    }, "@@:@I{_NSRange=II}");
    rx.method("numberOfMatchesInString:options:range:", [collectMatches](Ctx& x) {
        const uint32_t sp = x.cpu.r[CPU::kSP];
        const auto m = collectMatches(x, x.cpu.r[0], x.cpu.r[2], x.mem.read<uint32_t>(sp), x.mem.read<uint32_t>(sp + 4));
        x.cpu.r[0] = uint32_t(m.size());
    }, "I@:@I{_NSRange=II}");
    rx.method("firstMatchInString:options:range:", [collectMatches](Ctx& x) {
        const uint32_t sp = x.cpu.r[CPU::kSP];
        const auto m = collectMatches(x, x.cpu.r[0], x.cpu.r[2], x.mem.read<uint32_t>(sp), x.mem.read<uint32_t>(sp + 4));
        x.cpu.r[0] = m.empty() ? 0 : m.front();
    }, "@@:@I{_NSRange=II}");
    rx.method("rangeOfFirstMatchInString:options:range:", [collectMatches](Ctx& x) {
        const GuestPtr sret = x.cpu.r[0];
        const id self = x.cpu.r[1];
        const id strObj = x.cpu.r[3];
        const uint32_t sp = x.cpu.r[CPU::kSP];
        const auto m = collectMatches(x, self, strObj, x.mem.read<uint32_t>(sp + 4), x.mem.read<uint32_t>(sp + 8));
        if (m.empty()) writeRange(x, sret, {kNotFound, 0});
        else {
            auto* md = R(x).hostIf<TextMatchData>(m.front());
            writeRange(x, sret, (md && !md->ranges.empty()) ? md->ranges[0] : Range{kNotFound, 0});
        }
    }, "{_NSRange=II}@:@I{_NSRange=II}");
    rx.method("stringByReplacingMatchesInString:options:range:withTemplate:", [](Ctx& x) {
        const id self = x.cpu.r[0];
        const id strObj = x.cpu.r[2];
        const uint32_t sp = x.cpu.r[CPU::kSP];
        const uint32_t loc = x.mem.read<uint32_t>(sp);
        const uint32_t len = x.mem.read<uint32_t>(sp + 4);
        const id templObj = x.mem.read<uint32_t>(sp + 8);
        auto* d = R(x).hostIf<RegexData>(self);
        if (!d || !strObj) { x.cpu.r[0] = strObj; return; }
        const std::string s = utf8(x, strObj);
        const std::string t = templObj ? utf8(x, templObj) : "";
        const size_t start = std::min<size_t>(loc, s.size());
        const size_t end = std::min<size_t>(start + len, s.size());
        try {
            const std::string mid = std::regex_replace(s.substr(start, end - start), d->re, t);
            x.cpu.r[0] = makeString(x, s.substr(0, start) + mid + s.substr(end));
        } catch (...) {
            x.cpu.r[0] = strObj;
        }
    }, "@@:@I{_NSRange=II}@");
    rx.method("replaceMatchesInString:options:range:withTemplate:", [](Ctx& x) {
        const id self = x.cpu.r[0];
        const id mstr = x.cpu.r[2];
        const uint32_t sp = x.cpu.r[CPU::kSP];
        const uint32_t loc = x.mem.read<uint32_t>(sp);
        const uint32_t len = x.mem.read<uint32_t>(sp + 4);
        const id templObj = x.mem.read<uint32_t>(sp + 8);
        const id rep = id(R(x).send(x.cpu, self, "stringByReplacingMatchesInString:options:range:withTemplate:", {mstr, x.cpu.r[3], loc, len, templObj}));
        if (rep && mstr) R(x).send(x.cpu, mstr, "setString:", {rep});
        x.cpu.r[0] = 1;
    }, "I@:@I{_NSRange=II}@");

    // libxml2 C API
    p.def<&lx_initParser>("_xmlInitParser");
    p.def<&lx_initParser>("_xmlCleanupParser");
    const uint32_t xmlFreeFn = p.def<&lx_free>("_xmlFree");
    p.mem().write<uint32_t>(p.defineDataBlock("_xmlFree", 4), xmlFreeFn);
    p.def<&lx_free>("_xmlFreeDoc");
    p.def<&lx_free>("_xmlFreeNode");
    p.def<&lx_free>("_xmlFreeNs");
    p.def<&lx_free>("_xmlFreeNsList");
    p.def<&lx_newDoc>("_xmlNewDoc");
    p.def<&lx_newNode>("_xmlNewNode");
    p.def<&lx_newText>("_xmlNewText");
    p.def<&lx_newProp>("_xmlNewProp");
    p.def<&lx_newNs>("_xmlNewNs");
    p.def<&lx_newNsProp>("_xmlNewNsProp");
    p.def<&lx_addChild>("_xmlAddChild");
    p.def<&lx_docGetRoot>("_xmlDocGetRootElement");
    p.def<&lx_docSetRoot>("_xmlDocSetRootElement");
    p.def<&lx_unlinkNode>("_xmlUnlinkNode");
    p.def<&lx_copyNode>("_xmlCopyNode");
    p.def<&lx_setTreeDoc>("_xmlSetTreeDoc");
    p.def<&lx_setNs>("_xmlSetNs");
    p.def<&lx_searchNs>("_xmlSearchNs");
    p.def<&lx_searchNsByHref>("_xmlSearchNsByHref");
    p.def<&lx_hasProp>("_xmlHasProp");
    p.def<&lx_hasNsProp>("_xmlHasNsProp");
    p.def<&lx_nodeGetContent>("_xmlNodeGetContent");
    p.def<&lx_nodeSetContent>("_xmlNodeSetContent");
    p.def<&lx_nodeSetName>("_xmlNodeSetName");
    p.def<&lx_bufferCreate>("_xmlBufferCreate");
    p.def<&lx_bufferFree>("_xmlBufferFree");
    p.def<&lx_bufferContent>("_xmlBufferContent");
    p.def<&lx_bufferLength>("_xmlBufferLength");
    p.def<&lx_nodeDump>("_xmlNodeDump");
    p.def<&lx_docDumpMemory>("_xmlDocDumpMemory");
    p.def<&lx_readMemory>("_xmlReadMemory");
    p.def<&lx_strEqual>("_xmlStrEqual");
    p.def<&lx_strcmp>("_xmlStrcmp");
    p.def<&lx_strdup>("_xmlStrdup");
    p.def<&lx_strlen>("_xmlStrlen");
    p.def<&lx_strsub>("_xmlStrsub");
    p.def<&lx_xpathNewCtx>("_xmlXPathNewContext");
    p.def<&lx_free>("_xmlXPathFreeContext");
    p.def<&lx_xpathRegNs>("_xmlXPathRegisterNs");
    p.def<&lx_xpathEval>("_xmlXPathEval");
    p.def<&lx_xpathEval>("_xmlXPathEvalExpression");
    p.def<&lx_free>("_xmlXPathFreeObject");
    p.def<&lx_xpathNumber>("_xmlXPathCastToNumber");
    registerLibXmlRest(p);
    p.defineDataBlock("_xmlLastError", 52);   // struct _xmlError, code 0: no error. Parse failures are told by the NULL result.
}

} // namespace Hydrogen::Runtime::Foundation
