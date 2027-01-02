// The less common half of the C library (Math.cpp, Stdio.cpp, Stdlib.cpp, LibcExtra.cpp). Expected
// values come from the published algorithms, the C standard or another system's library, never from
// the code under test. A function that is missing counts as a failed check, not a crash.
#include "runtime/Process.hpp"
#include "runtime/objc/ObjC.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <tuple>
#include <unistd.h>
#include <vector>

using namespace Hydrogen;
using namespace Hydrogen::Runtime;

namespace {

struct Libc {
    Process& p;
    CPU::Cpu& cpu;
    bool missing = false;
    uint64_t call(const char* name, const std::vector<uint32_t>& args) {
        const auto sym = p.lookupSymbol(name);
        if (!sym) { std::printf("    missing: %s\n", name); missing = true; return 0xDEADBEEFDEADBEEFull; }
        return p.callGuest(cpu, *sym, args);
    }
    uint32_t u(const char* name, const std::vector<uint32_t>& args) { return uint32_t(call(name, args)); }
    int32_t i(const char* name, const std::vector<uint32_t>& args) { return int32_t(call(name, args)); }
    static uint32_t bits(float v) { uint32_t b; std::memcpy(&b, &v, 4); return b; }
    static void push(std::vector<uint32_t>& a, double v) { uint64_t b; std::memcpy(&b, &v, 8); a.push_back(uint32_t(b)); a.push_back(uint32_t(b >> 32)); }
    float f(const char* name, std::initializer_list<float> v) {
        std::vector<uint32_t> a;
        for (float e : v) a.push_back(bits(e));
        const uint32_t r = u(name, a);
        float out; std::memcpy(&out, &r, 4); return out;
    }
    double d(const char* name, std::initializer_list<double> v) {
        std::vector<uint32_t> a;
        for (double e : v) push(a, e);
        const uint64_t r = call(name, a);
        double out; std::memcpy(&out, &r, 8); return out;
    }
    uint32_t mem(uint32_t n) { return p.heap().allocZeroed(n); }
    uint32_t text(const std::string& s) { return p.allocCString(s); }
    uint32_t wide(const std::string& s) {
        const uint32_t a = mem(uint32_t(s.size() + 1) * 4);
        for (uint32_t k = 0; k < s.size(); ++k) p.mem().write<uint32_t>(a + k * 4, uint8_t(s[k]));
        return a;
    }
    std::string narrow(uint32_t a) { std::string s; if (a) for (uint32_t c; (c = p.mem().read<uint32_t>(a)); a += 4) s += char(c); return s; }
};
bool near(double a, double b) { return std::fabs(a - b) <= 1e-6 * std::max(1.0, std::fabs(b)); }

} // namespace

void runLibcExtraTests(Process& p, CPU::Cpu& cpu, const std::function<void(bool, const char*)>& check) {
    Libc c{p, cpu};
    auto& m = p.mem();

    check(int64_t(c.call("_llroundf", {Libc::bits(2.5f)})) == 3 && int64_t(c.call("_llroundf", {Libc::bits(-2.5f)})) == -3 &&
          int64_t(c.call("_llroundf", {Libc::bits(NAN)})) == 0,
          "llroundf rounds halves away from zero (Tiny Wings, #394)");
    check(near(c.f("_erff", {0.5f}), 0.520499878) && near(c.f("_tgammaf", {4.5f}), 11.6317284) && near(c.f("_lgammaf", {4.5f}), 2.4537366) &&
          near(c.f("_asinhf", {1}), 0.88137359) && near(c.f("_acoshf", {2}), 1.3169579) && near(c.f("_atanhf", {0.5f}), 0.54930614) &&
          c.f("_fmaf", {2, 3, 4}) == 10 && c.d("_fma", {0.1, 10, -1}) == 0x1p-54 && c.f("_fdimf", {3, 1}) == 2 && c.f("_logbf", {8}) == 3,
          "float forms of the less common math functions, and a fused multiply-add that rounds once");
    {
        const uint32_t q = c.mem(4);
        std::vector<uint32_t> a;
        Libc::push(a, -29); Libc::push(a, 3); a.push_back(q);
        const uint64_t r = c.call("_remquo", a);
        double rem; std::memcpy(&rem, &r, 8);
        check(rem == 1 && m.read<int32_t>(q) == -10 && c.d("_sinl", {0.5}) == std::sin(0.5) && near(c.d("_j0", {1}), 0.76519768655) &&
              c.i("_ilogbf", {Libc::bits(0)}) == INT32_MIN && c.i("_ilogbf", {Libc::bits(10)}) == 3,
              "remquo's remainder and quotient, long double names, Bessel, ilogb of zero");
    }

    // Published first values: srandom(1) on Darwin, BSD and glibc; srand48(1) per POSIX.
    c.call("_srandom", {1});
    bool same = true;
    for (int32_t want : {1804289383, 846930886, 1681692777, 1714636915, 1957747793}) same &= c.i("_random", {}) == want;
    c.call("_srandom", {42});
    for (int32_t want : {71876166, 708592740, 1483128881}) same &= c.i("_random", {}) == want;
    check(same, "random() gives a phone's numbers for a seed, so a level built from a seed is the same level");
    c.call("_srand48", {1});
    same = true;
    for (int32_t want : {89400484, 976015093, 1792756325, 721524505}) same &= c.i("_lrand48", {}) == want;
    c.call("_srand48", {7});
    same &= c.d("_drand48", {}) == 0.2664441967654092 && c.d("_drand48", {}) == 0.68203523019062118;
    c.call("_srand48", {7});
    same &= c.i("_mrand48", {}) == 1144369111 && c.i("_mrand48", {}) == -1365648288;
    const uint32_t own = c.mem(8);
    m.write<uint16_t>(own, 0x330E); m.write<uint16_t>(own + 2, 0xABCD); m.write<uint16_t>(own + 4, 0x1234);
    const uint64_t e = c.call("_erand48", {own});
    double ev; std::memcpy(&ev, &e, 8);
    same &= ev == 0.39646477376027534 && c.i("_nrand48", {own}) == 1804928587 && c.i("_jrand48", {own}) == 1517566982;
    check(same, "drand48, lrand48, mrand48 and the caller-state forms give POSIX's numbers");
    if (p.lookupSymbol("android:rand")) {
        c.call("android:srand", {1});
        check(c.i("android:rand", {}) == 1804289383, "Android's rand() is random(), as in bionic");
    }

    // Sorting: records of { key, position }, compared by key only.
    const uint32_t less = p.defineFunction("__test_libc_compare", [](Ctx& x) {
        x.cpu.r[0] = uint32_t(int32_t(x.mem.read<uint32_t>(x.cpu.r[0])) - int32_t(x.mem.read<uint32_t>(x.cpu.r[1])));
    });
    const uint32_t lessBlock = p.defineFunction("__test_libc_compare_block", [](Ctx& x) {
        x.cpu.r[0] = uint32_t(int32_t(x.mem.read<uint32_t>(x.cpu.r[1])) - int32_t(x.mem.read<uint32_t>(x.cpu.r[2])));
    });
    const uint32_t block = c.mem(20);
    m.write<uint32_t>(block + 12, lessBlock);
    const uint32_t n = 37, a = c.mem(n * 8);
    auto fill = [&] { for (uint32_t k = 0; k < n; ++k) { m.write<uint32_t>(a + k * 8, (k * 7) % 5); m.write<uint32_t>(a + k * 8 + 4, k); } };
    auto sorted = [&](bool stable) {
        for (uint32_t k = 1; k < n; ++k) {
            const uint32_t before = m.read<uint32_t>(a + k * 8 - 8), now = m.read<uint32_t>(a + k * 8);
            if (before > now || (stable && before == now && m.read<uint32_t>(a + k * 8 - 4) > m.read<uint32_t>(a + k * 8 + 4))) return false;
        }
        return true;
    };
    fill(); bool ok = c.i("_mergesort", {a, n, 8, less}) == 0 && sorted(true);
    fill(); ok &= c.i("_heapsort", {a, n, 8, less}) == 0 && sorted(false);
    fill(); c.call("_qsort_b", {a, n, 8, block}); ok &= sorted(false);
    const uint32_t key = c.mem(8);
    m.write<uint32_t>(key, 3);
    const uint32_t hit = c.u("_bsearch_b", {key, a, n, 8, block});
    ok &= hit >= a && hit < a + n * 8 && m.read<uint32_t>(hit) == 3;
    m.write<uint32_t>(key, 9);
    ok &= c.u("_bsearch_b", {key, a, n, 8, block}) == 0;
    check(ok, "mergesort keeps equal records in order; heapsort, qsort_b and bsearch_b");
    const uint32_t list = c.mem(32), count = c.mem(4);
    m.write<uint32_t>(list, 5); m.write<uint32_t>(list + 4, 9); m.write<uint32_t>(count, 2);
    ok = c.u("_lfind", {key, list, count, 4, less}) == list + 4;
    m.write<uint32_t>(key, 11);
    ok &= c.u("_lfind", {key, list, count, 4, less}) == 0 && c.u("_lsearch", {key, list, count, 4, less}) == list + 8 && m.read<uint32_t>(count) == 3 && m.read<uint32_t>(list + 8) == 11;
    check(ok, "lfind, and lsearch adding what it did not find");

    ok = c.i("_ffs", {0}) == 0 && c.i("_ffs", {0x18}) == 4 && c.i("_fls", {0x18}) == 5 && c.i("_flsll", {0, 1}) == 33 && c.i("_ffsll", {0, 4}) == 35;
    const uint32_t buf = c.mem(64);
    ok &= c.u("_memccpy", {buf, c.text("ab.cd"), '.', 5}) == buf + 3 && p.readCString(buf) == "ab.";
    const uint32_t hay = c.text("needle in hay");
    ok &= c.u("_memmem", {hay, 13, c.text("in"), 2}) == hay + 7 && c.u("_memmem", {hay, 13, c.text("on"), 2}) == 0;
    ok &= c.u("_stpncpy", {buf, c.text("xyz"), 6}) == buf + 3 && m.read<uint8_t>(buf + 5) == 0;
    ok &= c.i("_digittoint", {'e'}) == 14 && c.i("_isblank", {'\t'}) && !c.i("_isblank", {'\n'});
    const uint32_t dv = c.mem(16);
    c.call("_lldiv", {dv, uint32_t(-17), UINT32_MAX, 5, 0});
    ok &= m.read<int64_t>(dv) == -3 && m.read<int64_t>(dv + 8) == -2;
    check(ok, "bit scans, memccpy, memmem, stpncpy, digittoint, lldiv");

    const uint32_t line = c.wide("  one, two"), last = c.mem(4), sep = c.wide(" ,");
    std::string words;
    for (uint32_t t = c.u("_wcstok", {line, sep, last}); t && !c.missing; t = c.u("_wcstok", {0, sep, last})) words += c.narrow(t) + "|";
    const uint32_t wb = c.mem(64);
    ok = words == "one|two|" && c.i("_wcscasecmp", {c.wide("HeLLo"), c.wide("hEllO")}) == 0 && c.i("_wcsncasecmp", {c.wide("abc"), c.wide("ABD"), 3}) < 0;
    ok &= c.u("_wcslcpy", {wb, c.wide("abcdef"), 4}) == 6 && c.narrow(wb) == "abc" && c.u("_wcslcat", {wb, c.wide("xy"), 5}) == 5 && c.narrow(wb) == "abcx";
    ok &= c.narrow(c.u("_wcsdup", {c.wide("copy")})) == "copy" && c.u("_wcsspn", {c.wide("aab"), c.wide("a")}) == 2 && c.u("_wcsnlen", {c.wide("abc"), 2}) == 2;
    ok &= c.i("_iswupper", {'A'}) && !c.i("_iswupper", {'a'}) && c.i("_iswpunct", {'!'}) && c.i("_iswctype", {'7', c.u("_wctype", {c.text("digit")})}) &&
          !c.u("_wctype", {c.text("nonsense")}) && c.i("_wcwidth", {0x4E2D}) == 2;
    check(ok, "wide strings: wcstok, compare without case, sized copies, classes");

    const uint32_t fmt = c.text("%d-%s"), end = c.mem(4), num = c.text("2.5rest");
    ok = c.i("_snprintf_l", {buf, 64, 0, fmt, 7, c.text("up")}) == 4 && p.readCString(buf) == "7-up";
    const uint64_t dbits = c.call("_strtod_l", {num, end, 0});
    double dval; std::memcpy(&dval, &dbits, 8);
    ok &= dval == 2.5 && m.read<uint32_t>(end) == num + 3 && c.i("_strtol_l", {c.text("-42"), 0, 10, 0}) == -42 && int64_t(c.call("_strtoimax", {c.text("-9000000000"), 0, 10})) == -9000000000ll;
    ok &= c.i("_isalpha_l", {'q', 0}) && !c.i("_isalpha_l", {'1', 0});
    check(ok, "locale forms: snprintf_l, strtod_l, strtol_l, isalpha_l; strtoimax");

    const uint32_t uuid = c.mem(16), other = c.mem(16), str = c.mem(40);
    const char* kText = "01234567-89AB-4DEF-8123-456789ABCDEF";
    ok = c.i("_uuid_parse", {c.text(kText), uuid}) == 0 && m.read<uint8_t>(uuid + 15) == 0xEF;
    c.call("_uuid_unparse", {uuid, str});
    ok &= p.readCString(str) == kText;
    ok &= c.i("_uuid_parse", {c.text("not a uuid"), other}) == -1 && c.i("_uuid_is_null", {other}) == 1;
    c.call("_uuid_generate", {other});
    ok &= (m.read<uint8_t>(other + 6) >> 4) == 4 && (m.read<uint8_t>(other + 8) >> 6) == 2 && c.i("_uuid_compare", {uuid, other}) != 0;
    c.call("_uuid_generate_time", {uuid});
    ok &= (m.read<uint8_t>(uuid + 6) >> 4) == 1;
    check(ok, "uuid_parse, uuid_unparse in capitals, version 4 and version 1");

    // Elements { value, link }: the stack gives them back newest first, the queue oldest first.
    const uint32_t els = c.mem(24), head = c.mem(16), fifo = c.mem(16);
    for (uint32_t k = 0; k < 3; ++k) c.call("_OSAtomicEnqueue", {head, els + k * 8, 4});
    ok = c.u("_OSAtomicDequeue", {head, 4}) == els + 16 && c.u("_OSAtomicDequeue", {head, 4}) == els + 8 && c.u("_OSAtomicDequeue", {head, 4}) == els && !c.u("_OSAtomicDequeue", {head, 4});
    for (uint32_t k = 0; k < 3; ++k) c.call("_OSAtomicFifoEnqueue", {fifo, els + k * 8, 4});
    ok &= c.u("_OSAtomicFifoDequeue", {fifo, 4}) == els;
    c.call("_OSAtomicFifoEnqueue", {fifo, els, 4});
    ok &= c.u("_OSAtomicFifoDequeue", {fifo, 4}) == els + 8 && c.u("_OSAtomicFifoDequeue", {fifo, 4}) == els + 16 && c.u("_OSAtomicFifoDequeue", {fifo, 4}) == els && !c.u("_OSAtomicFifoDequeue", {fifo, 4});
    check(ok, "OSAtomicEnqueue is last in, first out; OSAtomicFifoEnqueue is first in, first out");

    const uint32_t tm = c.mem(44);
    const int32_t when[7] = {5, 4, 3, 2, 0, 106, 1};   // Mon Jan 2 03:04:05 2006
    for (uint32_t k = 0; k < 7; ++k) m.write<int32_t>(tm + k * 4, when[k]);
    ok = p.readCString(c.missing ? c.text("") : c.u("_asctime_r", {tm, buf})) == "Mon Jan  2 03:04:05 2006\n";
    ok &= p.readCString(c.missing ? c.text("") : c.u("_dirname", {c.text("/a/b/c.txt")})) == "/a/b" &&
          p.readCString(c.missing ? c.text("") : c.u("_dirname", {c.text("name")})) == ".";
    check(ok, "asctime_r's fixed text; dirname");

    // getline over a stream: a long line grows the buffer, the last line needs no newline.
    const uint32_t fp = c.u("_tmpfile", {}), linep = c.mem(4), cap = c.mem(4);
    c.call("_fputs", {c.text("first\n" + std::string(300, 'x') + "\nend"), fp});
    c.call("_rewind", {fp});
    std::vector<int32_t> sizes;
    std::string tail;
    for (int32_t got; !c.missing && (got = c.i("_getline", {linep, cap, fp})) > 0;) { sizes.push_back(got); tail = p.readCString(m.read<uint32_t>(linep)); }
    check(sizes == std::vector<int32_t>{6, 301, 3} && tail == "end", "getline grows its buffer and returns an unfinished last line");
    c.call("_fclose", {fp});

    const uint32_t argv = c.mem(24);
    const char* kArgs[] = {"game", "-v", "-ofile", "-n", "3", "rest"};
    for (uint32_t k = 0; k < 6; ++k) m.write<uint32_t>(argv + k * 4, c.text(kArgs[k]));
    std::string seen;
    if (const auto optarg = p.lookupSymbol("_optarg")) {
        for (int32_t o; !c.missing && (o = c.i("_getopt", {6, argv, c.text("vo:n:")})) != -1;) {
            seen += char(o);
            if (const uint32_t arg = m.read<uint32_t>(*optarg)) seen += "=" + p.readCString(arg);
            seen += ";";
        }
        seen += std::to_string(m.read<int32_t>(*p.lookupSymbol("_optind")));
    }
    check(seen == "v;o=file;n=3;5", "getopt: joined and separate arguments, and where the rest starts");

    // ---- std::string and std::wstring of libstdc++ 4.2, called from outside: the same steps on both
    for (const bool wide : {false, true}) {
        const std::string cls = wide ? "SbIwSt11char_traitsIwESaIwEE" : "Ss", w = wide ? "w" : "c", other = wide ? "RKS2_" : "RKSs";
        const std::string it = wide ? "N9__gnu_cxx17__normal_iteratorIPwS2_EE" : "N9__gnu_cxx17__normal_iteratorIPcSsEE";
        const std::string it2 = wide ? "S6_" : "S2_", alloc = wide ? "RKS1_" : "RKSaIcE";
        const uint32_t unit = wide ? 4 : 1;
        auto fn = [&](const std::string& name) { return "__ZN" + cls + name; };
        auto cfn = [&](const std::string& name) { return "__ZNK" + cls + name; };
        auto chars = [&](const std::string& s) { return wide ? c.wide(s) : c.text(s); };
        auto make = [&](const std::string& s) { const uint32_t a = c.mem(4); c.u(fn("C1EPK" + w + alloc).c_str(), {a, chars(s), 0}); return a; };
        auto data = [&](uint32_t s) { return m.read<uint32_t>(s); };
        auto get = [&](uint32_t s) {
            std::string out;
            for (uint32_t k = 0, n = m.read<uint32_t>(data(s) - 12); k < n; ++k) out += char(wide ? m.read<uint32_t>(data(s) + k * 4) : m.read<uint8_t>(data(s) + k));
            return out;
        };
        auto name = [&](const char* what) { return std::string(wide ? "std::wstring " : "std::string ") + what; };
        auto expect = [&](bool ok, const char* what) { check(ok && !c.missing, name(what).c_str()); c.missing = false; };
        auto throws = [&](const std::string& f, const std::vector<uint32_t>& args) {
            const auto sym = p.lookupSymbol(f);
            if (!sym) { c.missing = true; return false; }
            try { p.callGuest(cpu, *sym, args); return false; } catch (...) { return true; }
        };

        // Writing through text[i] must not change a copy that shares the letters.
        const uint32_t a = make("planet"), b = c.mem(4);
        c.u(fn("C1ERKS" + std::string(wide ? "2_" : "s")).c_str(), {b, a});
        const uint32_t at = c.u(fn("ixEm").c_str(), {b, 0});
        if (wide) m.write<uint32_t>(at, 'P'); else m.write<uint8_t>(at, 'P');
        expect(get(a) == "planet" && get(b) == "Planet", "text[0] = 'P' changes this string and not its copy");
        const uint32_t end = c.u(fn("ixEm").c_str(), {a, 6}), none = make("");
        expect((wide ? m.read<uint32_t>(end) : m.read<uint8_t>(end)) == 0 && c.u(fn("ixEm").c_str(), {none, 0}) == data(none), "text[text.size()] is the final 0, as on a phone");
        expect(throws(fn("2atEm"), {a, 6}) && throws(cfn("2atEm"), {a, 6}), "at() throws past the end");

        // Iterators: one letter out, one in (Plants vs. Zombies, #376).
        uint32_t s = make("zoombie"), r = c.u(fn("5eraseE" + it).c_str(), {s, data(s) + 2 * unit});
        expect(get(s) == "zombie" && r == data(s) + 2 * unit, "erase(iterator) removes one letter and returns its place");
        r = c.u(fn("6insertE" + it + w).c_str(), {s, data(s) + 6 * unit, 's'});
        expect(get(s) == "zombies" && r == data(s) + 6 * unit, "insert(iterator, letter)");
        c.u(fn("6insertE" + it + "m" + w).c_str(), {s, data(s), 2, '!'});
        expect(get(s) == "!!zombies", "insert(iterator, count, letter)");
        c.u(fn("7replaceEmmm" + w).c_str(), {s, 0, 2, 3, '-'});
        expect(get(s) == "---zombies", "replace(position, count, count, letter)");
        c.u(fn("7replaceE" + it + it2 + "PK" + w).c_str(), {s, data(s), data(s) + 3 * unit, chars("5 ")});
        expect(get(s) == "5 zombies", "replace(iterator, iterator, text)");
        c.u(fn("7replaceE" + it + it2 + "m" + w).c_str(), {s, data(s), data(s) + unit, 2, '9'});
        expect(get(s) == "99 zombies", "replace(iterator, iterator, count, letter)");
        c.u(fn("7replaceE" + it + it2 + (wide ? "RKS2_" : "RKSs")).c_str(), {s, data(s), data(s) + 2 * unit, a});
        expect(get(s) == "planet zombies", "replace(iterator, iterator, string)");

        c.u(fn("6appendE" + other + "mm").c_str(), {s, a, 3, 99});
        expect(get(s) == "planet zombiesnet", "append(string, position, count) stops at the end");
        c.u(fn("7replaceEmm" + other + "mm").c_str(), {s, 6, 99, a, 0, 4});
        expect(get(s) == "planetplan", "replace with a part of another string");
        expect(c.u(cfn("5rfindE" + other + "m").c_str(), {s, make("plan"), 0xFFFFFFFF}) == 6 && c.u(cfn("5rfindE" + other + "m").c_str(), {s, make("plan"), 5}) == 0 &&
               c.u(cfn("5rfindE" + other + "m").c_str(), {s, make("x"), 0xFFFFFFFF}) == 0xFFFFFFFF, "rfind(string) looks from the end");
        expect(c.i(cfn("7compareEmmPK" + w + "m").c_str(), {s, 6, 4, chars("plant"), 4}) == 0 && c.i(cfn("7compareEmmPK" + w + "m").c_str(), {s, 6, 4, chars("plant"), 5}) < 0 &&
               c.i(cfn("7compareEmm" + other + "mm").c_str(), {s, 0, 6, a, 1, 9}) > 0, "compare parts");
        c.u(fn("6assignEm" + w).c_str(), {s, 3, 'z'});
        expect(get(s) == "zzz", "assign(count, letter)");
        expect(throws(fn("7replaceEmmm" + w), {s, 4, 0, 1, 'x'}) && get(s) == "zzz", "a position past the end throws and changes nothing");

        const uint32_t made = c.mem(4), letters = chars("abcdef");
        c.u(fn(std::string("C1IPK") + w + "EET_" + (wide ? "S6_" : "S2_") + alloc).c_str(), {made, letters + unit, letters + 4 * unit, 0});
        expect(get(made) == "bcd" && c.u(cfn("8capacityEv").c_str(), {made}) >= 3, "made from two pointers");
        const uint32_t back = c.mem(4);
        c.u(fn("6rbeginEv").c_str(), {back, made});
        const uint32_t first = m.read<uint32_t>(back);
        c.u(cfn("4rendEv").c_str(), {back, made});
        expect(first == data(made) + 3 * unit && m.read<uint32_t>(back) == data(made), "rbegin and rend");
        const auto npos = p.lookupSymbol(fn("4nposE"));
        expect(npos && m.read<uint32_t>(*npos) == 0xFFFFFFFF, "npos");
        c.u(fn("5clearEv").c_str(), {made});
        expect(get(made).empty(), "clear");
    }
    {
        // Only wide strings lacked these: the searches and +=.
        const std::string cls = "SbIwSt11char_traitsIwESaIwEE";
        const uint32_t s = c.mem(4);
        c.u(("__ZN" + cls + "C1EPKwRKS1_").c_str(), {s, c.wide("a-b_c"), 0});
        auto q = [&](const char* n, const std::vector<uint32_t>& args) { return c.u(("__ZNK" + cls + n).c_str(), args); };
        check(q("13find_first_ofEPKwm", {s, c.wide("_-"), 0}) == 1 && q("12find_last_ofEPKwm", {s, c.wide("_-"), 0xFFFFFFFF}) == 3 &&
              q("17find_first_not_ofEwm", {s, 'a', 0}) == 1 && q("16find_last_not_ofEwm", {s, 'c', 0xFFFFFFFF}) == 3 &&
              q("4findEPKwm", {s, c.wide("b_"), 0}) == 2 && q("5rfindEPKwm", {s, c.wide("z"), 0xFFFFFFFF}) == 0xFFFFFFFF && !c.missing,
              "std::wstring searches");
        c.u(("__ZN" + cls + "pLEPKw").c_str(), {s, c.wide("++")});
        c.u(("__ZN" + cls + "pLEw").c_str(), {s, '!'});
        check(c.narrow(m.read<uint32_t>(s)) == "a-b_c++!" && !c.missing, "std::wstring += text and a letter");
        c.missing = false;
    }
    {
        // Streams the way a game uses them: its own stream buffer, std::ostream around it, and the rest of <istream>.
        const std::string t = "St11char_traitsIcE", sbName = "St15basic_streambufIc" + t + "E", textBuf = "St15basic_stringbufIc" + t + "SaIcEE";
        auto str = [&](const std::string& v) { const uint32_t a = c.mem(4); c.u("__ZNSsC1EPKcRKSaIcE", {a, c.text(v), 0}); return a; };
        auto bufferOf = [&](const std::string& v) { const uint32_t b = c.mem(64); c.u(("__ZN" + textBuf + "C1ERKSsSt13_Ios_Openmode").c_str(), {b, str(v), 8 | 16}); return b; };
        auto textOf = [&](uint32_t b) { const uint32_t a = c.mem(4); c.u(("__ZNK" + textBuf + "3strEv").c_str(), {a, b}); return p.readCString(m.read<uint32_t>(a)); };
        auto input = [&](const std::string& v) { const uint32_t in = c.mem(160); c.u(("__ZNSiC1EPSt15basic_streambufIc" + t + "E").c_str(), {in, bufferOf(v)}); return in; };
        auto stateOf = [&](uint32_t stream) { return c.u(("__ZNKSt9basic_iosIc" + t + "E7rdstateEv").c_str(), {stream + m.read<uint32_t>(m.read<uint32_t>(stream) - 12)}); };

        // A buffer class of the game's own: overflow() and xsputn() replaced in a copy of the base's vtable.
        std::string taken;
        const auto base = p.lookupSymbol("__ZTV" + sbName);
        const uint32_t vtable = c.mem(14 * 4), own = c.mem(64), out = c.mem(160);
        for (uint32_t k = 0; base && k < 14; ++k) m.write<uint32_t>(vtable + k * 4, m.read<uint32_t>(*base + 8 + k * 4));
        m.write<uint32_t>(vtable + 13 * 4, p.registerHostFunction("test overflow", [&taken](Ctx& x) { taken += char(x.cpu.r[1]); x.cpu.r[0] = x.cpu.r[1]; }));
        m.write<uint32_t>(vtable + 12 * 4, p.registerHostFunction("test xsputn", [&taken](Ctx& x) {
            taken.append(reinterpret_cast<const char*>(x.mem.host(x.cpu.r[1])), x.cpu.r[2]); x.cpu.r[0] = x.cpu.r[2]; }));
        c.u(("__ZN" + sbName + "C2Ev").c_str(), {own});
        m.write<uint32_t>(own, vtable);
        c.u(("__ZNSoC1EPSt15basic_streambufIc" + t + "E").c_str(), {out, own});
        c.u("__ZNSolsEi", {out, 42});
        c.u("__ZStlsIcSt11char_traitsIcEERSt13basic_ostreamIT_T0_ES6_St8_Setbase", {out, 16});
        c.u("__ZNSolsEi", {out, 255});
        c.u(("__ZN" + sbName + "5sputcEc").c_str(), {own, '!'});
        c.u(("__ZN" + sbName + "5sputnEPKci").c_str(), {own, c.text("done"), 4});
        check(taken == "42ff!done" && stateOf(out) == 0 && !c.missing, "std::ostream around a game's own stream buffer");
        c.missing = false;

        const uint32_t in = input("ab=cd\nrest"), got = c.mem(32);
        c.u("__ZNSi3getEPcic", {in, got, 32, '='});
        const bool first = p.readCString(got) == "ab" && c.u("__ZNKSi6gcountEv", {in}) == 2 && c.u("__ZNSi4peekEv", {in}) == '=';
        c.u("__ZNSi3getEv", {in});
        c.u("__ZNSi5ungetEv", {in});
        const bool back = c.u("__ZNSi3getEv", {in}) == '=';
        c.u("__ZNSi3getEPci", {in, got, 2});
        const bool bounded = p.readCString(got) == "c";
        c.u("__ZNSi7putbackEc", {in, 'c'});
        const bool ready = c.i("__ZNSi8readsomeEPci", {in, got, 3}) == 3 && std::memcmp(m.host(got), "cd\n", 3) == 0;
        check(first && back && bounded && ready && stateOf(in) == 0 && !c.missing, "istream get, unget, putback, readsome");
        c.u("__ZNSi3getEPcic", {in, got, 32, 'r'});
        check(stateOf(in) == 4 && m.read<uint8_t>(got) == 0, "istream::get with nothing before the delimiter sets failbit and still ends the text");
        c.missing = false;

        const uint32_t words = input("  sword 0x1F"), ios = words + 8;
        c.u(("__ZStrsIcSt11char_traitsIcEERSt13basic_istreamIT_T0_ES6_St5_Setw"), {words, 4});
        c.u("__ZStrsIcSt11char_traitsIcEERSt13basic_istreamIT_T0_ES6_PS3_", {words, got});
        const bool cut = p.readCString(got) == "swo" && m.read<uint32_t>(ios + 8) == 0;
        c.u("__ZStrsIcSt11char_traitsIcEERSt13basic_istreamIT_T0_ES6_PS3_", {words, got});
        const bool rest = p.readCString(got) == "rd";
        const uint32_t cell = c.mem(4);
        c.u("__ZNSirsERPv", {words, cell});
        check(cut && rest && m.read<uint32_t>(cell) == 0x1F && stateOf(words) == 2 && !c.missing, "istream >> char* keeps to setw; >> void* reads hexadecimal");
        c.missing = false;

        const uint32_t from = bufferOf("score: 10"), to = bufferOf(""), copy = c.mem(160);
        c.u(("__ZNSoC1EPSt15basic_streambufIc" + t + "E").c_str(), {copy, to});
        c.u(("__ZNSolsEPSt15basic_streambufIc" + t + "E").c_str(), {copy, from});
        const uint32_t pos = c.mem(136);
        c.u("__ZNSo5tellpEv", {pos, copy});
        check(textOf(to) == "score: 10" && m.read<uint64_t>(pos) == 9 && !c.missing, "ostream << streambuf copies it; tellp says where it is");
        c.missing = false;

        const uint32_t seek = bufferOf("0123456789");
        c.u(("__ZN" + sbName + "10pubseekoffExSt12_Ios_SeekdirSt13_Ios_Openmode").c_str(), {pos, seek, uint32_t(-3), 0xFFFFFFFF, 2, 8});
        const bool at7 = m.read<uint64_t>(pos) == 7 && c.u(("__ZN" + sbName + "5sgetcEv").c_str(), {seek}) == '7';
        const bool next = c.u(("__ZN" + sbName + "6snextcEv").c_str(), {seek}) == '8' && c.u(("__ZN" + sbName + "6sbumpcEv").c_str(), {seek}) == '8' &&
                          c.u(("__ZN" + sbName + "7sungetcEv").c_str(), {seek}) == '8' && c.u(("__ZN" + sbName + "8in_availEv").c_str(), {seek}) == 2;
        check(at7 && next && !c.missing, "streambuf seek, look, step and step back");
        c.missing = false;

        auto constant = [&](const char* n) { const auto a = p.lookupSymbol(std::string("__ZNSt8ios_base") + n + "E"); return a ? m.read<uint32_t>(*a) : 0xDEADu; };
        check(constant("2in") == 8 && constant("3out") == 16 && constant("6binary") == 4 && constant("3end") == 2 && constant("7failbit") == 4 &&
              constant("9basefield") == 74 && constant("11adjustfield") == 176 && constant("10floatfield") == 260, "std::ios_base constants have libstdc++'s values");
        const uint32_t a = c.u("__ZNSt8ios_base6xallocEv", {}), b = c.u("__ZNSt8ios_base6xallocEv", {});
        const uint32_t cellA = c.u("__ZNSt8ios_base13_M_grow_wordsEib", {ios, 20, 1});
        m.write<uint32_t>(cellA + 4, 77);
        c.u("__ZNSt8ios_base13_M_grow_wordsEib", {ios, 30, 1});
        check(b == a + 1 && m.read<uint32_t>(ios + 100) == 31 &&
              m.read<uint32_t>(c.u("__ZNSt8ios_base13_M_grow_wordsEib", {ios, 20, 1}) + 4) == 77 && !c.missing, "ios_base::xalloc and iword keep their values when the array grows");
        c.missing = false;

        const uint32_t sum = c.mem(4);
        c.u("__ZStplIcSt11char_traitsIcESaIcEESbIT_T0_T1_EPKS3_RKS6_", {sum, c.text("Level "), str("12")});
        const bool textFirst = p.readCString(m.read<uint32_t>(sum)) == "Level 12";
        c.u("__ZStplIcSt11char_traitsIcESaIcEESbIT_T0_T1_ES3_RKS6_", {sum, '#', str("12")});
        const bool letterFirst = p.readCString(m.read<uint32_t>(sum)) == "#12";
        c.u("__ZStplIcSt11char_traitsIcESaIcEESbIT_T0_T1_ERKS6_S8_", {sum, str("a"), str("b")});
        check(textFirst && letterFirst && p.readCString(m.read<uint32_t>(sum)) == "ab" && !c.missing, "\"text\" + std::string");
        c.missing = false;

        const uint32_t error = c.mem(8);
        c.u("__ZNSt11range_errorC1ERKSs", {error, str("too far")});
        const bool what = p.readCString(uint32_t(p.callGuest(cpu, m.read<uint32_t>(m.read<uint32_t>(error) + 8), {error}))) == "too far";
        c.u("__ZNSt11range_errorD1Ev", {error});
        check(what && !c.missing, "std::range_error carries its text");
        c.missing = false;
    }
    {
        // new Object[3] and delete[]: built first to last, destroyed last to first, the count kept in front.
        std::string order;
        const uint32_t made = p.registerHostFunction("test ctor", [&order](Ctx& x) { x.mem.write<uint32_t>(x.cpu.r[0], 7); order += '+'; });
        uint32_t array = 0;
        const uint32_t gone = p.registerHostFunction("test dtor", [&order, &array](Ctx& x) { order += char('0' + (x.cpu.r[0] - array) / 12); });
        array = c.u("___cxa_vec_new", {3, 12, 8, made, gone});
        const bool built = !c.missing && order == "+++" && m.read<uint32_t>(array - 4) == 3 && m.read<uint32_t>(array + 24) == 7;
        if (!c.missing) c.u("___cxa_vec_delete", {array, 12, 8, gone});
        check(built && order == "+++210" && !c.missing, "new[] and delete[] of objects");
        c.missing = false;
    }
    {
        const uint32_t from = c.mem(4), wide = c.mem(64);
        m.write<uint32_t>(from, c.text("abcdef"));
        const uint32_t start = m.read<uint32_t>(from);
        check(c.u("_mbsnrtowcs", {wide, from, 4, 16, 0}) == 4 && c.narrow(wide) == "abcd" && m.read<uint32_t>(from) == start + 4 &&
              c.u("_towupper_l", {'q', 0}) == 'Q' && c.u("_localeconv_l", {0}) == c.u("_localeconv", {}) &&
              c.u("_catgets", {0xFFFFFFFF, 1, 1, start}) == start && !c.missing, "bounded wide conversion, locale forms, message catalogues");
        c.missing = false;
    }
    {
        // std::codecvt_utf8<wchar_t>, as std::wstring_convert calls it. The bytes are from RFC 3629 and the Unicode code charts.
        const std::string cv = "__ZNKSt3__114__codecvt_utf8IwE";
        const uint32_t self = c.mem(20), state = c.mem(128), fromNext = c.mem(4), toNext = c.mem(4), wide = c.mem(64), bytes = c.mem(64);
        c.u("__ZNSt3__17codecvtIwc11__mbstate_tEC2Em", {self, 1});
        m.write<uint32_t>(self + 12, 0x10FFFF);
        const std::string text = "a\xC3\xA9\xE2\x82\xAC\xF0\x9F\x98\x80";   // a, e acute, euro sign, a face
        auto in = [&](const std::string& v, uint32_t room = 16) {
            const uint32_t from = c.text(v);
            const uint32_t r = c.u((cv + "5do_inER11__mbstate_tPKcS5_RS5_PwS7_RS7_").c_str(), {self, state, from, from + uint32_t(v.size()), fromNext, wide, wide + room * 4, toNext});
            return std::array<uint32_t, 3>{r, m.read<uint32_t>(fromNext) - from, (m.read<uint32_t>(toNext) - wide) / 4};   // result, bytes read, characters made
        };
        using R = std::array<uint32_t, 3>;
        check(in(text) == R{0, 10, 4} && m.read<uint32_t>(wide) == 'a' && m.read<uint32_t>(wide + 4) == 0xE9 && m.read<uint32_t>(wide + 8) == 0x20AC &&
              m.read<uint32_t>(wide + 12) == 0x1F600 && !c.missing, "codecvt_utf8 reads one, two, three and four byte characters");
        check(in(text, 2) == R{1, 3, 2} && in("a\xE2\x82") == R{1, 1, 1} && in("a\xC0\xAF") == R{2, 1, 1} && in("\xED\xA0\x80") == R{2, 0, 0} && !c.missing,
              "codecvt_utf8 stops at a full buffer, a cut-off character and bytes that are not UTF-8");
        in(text);
        auto out = [&](uint32_t room) {
            return c.u((cv + "6do_outER11__mbstate_tPKwS5_RS5_PcS7_RS7_").c_str(), {self, state, wide, wide + 16, fromNext, bytes, bytes + room, toNext});
        };
        const bool whole = out(64) == 0 && m.read<uint32_t>(toNext) == bytes + 10 && std::memcmp(m.host(bytes), text.data(), 10) == 0;
        const bool full = out(5) == 1 && m.read<uint32_t>(fromNext) == wide + 8 && m.read<uint32_t>(toNext) == bytes + 3 && out(uint32_t(-1)) == 1 && m.read<uint32_t>(toNext) == bytes;
        m.write<uint32_t>(wide + 4, 0xD800);
        check(whole && full && out(64) == 2 && m.read<uint32_t>(fromNext) == wide + 4 && !c.missing, "codecvt_utf8 writes them back, and refuses half a UTF-16 pair");
        m.write<uint32_t>(self + 16, 4);   // consume_header
        const uint32_t from = c.text("\xEF\xBB\xBFhi");
        check(in("\xEF\xBB\xBFhi") == R{0, 5, 2} && m.read<uint32_t>(wide) == 'h' &&
              c.u((cv + "9do_lengthER11__mbstate_tPKcS5_m").c_str(), {self, state, from, from + 5, 1}) == 4 &&
              c.u((cv + "13do_max_lengthEv").c_str(), {self}) == 7 && !c.missing, "codecvt_utf8 skips a byte order mark when told to");
        c.missing = false;
    }
    {
        const std::string xml = "<a><n> -12.5 </n><t>1e3</t></a>";
        const uint32_t ctx = c.u("_xmlXPathNewContext", {c.u("_xmlParseMemory", {c.text(xml), uint32_t(xml.size())})});
        auto number = [&](const char* path) {
            const uint64_t r = c.call("_xmlXPathCastToNumber", {c.u("_xmlXPathEvalExpression", {c.text(path), ctx})});
            double v; std::memcpy(&v, &r, 8); return v;
        };
        check(number("//n") == -12.5 && std::isnan(number("//t")) && std::isnan(number("//none")) && !c.missing, "xmlXPathCastToNumber");
        const uint32_t count = c.mem(4);
        m.write<uint32_t>(count, 99);
        check(c.u("_objc_copyClassNamesForImage", {c.text("/usr/lib/none.dylib"), count}) == 0 && m.read<uint32_t>(count) == 0 && !c.missing,
              "objc_copyClassNamesForImage: nothing for a library that isn't a file here");
        c.missing = false;
    }
    {
        // libxml2 as cocos2d-x and other games use it: files, attributes, saving, and the event parser.
        auto textAt = [&](uint32_t a) { return a ? p.readCString(a) : std::string("(null)"); };
        const std::string folder = p.guestHomePath() + "/Documents";
        std::filesystem::create_directories(p.hostPath(folder));
        const uint32_t path = c.text(folder + "/libxml-test.xml");
        const uint32_t doc = c.u("_xmlParseDoc", {c.text("<save level=\"3\"><name>Tom</name>\n<item/><!-- x --></save>")}), root = c.u("_xmlDocGetRootElement", {doc});
        check(textAt(c.u("_xmlGetProp", {root, c.text("level")})) == "3" && c.u("_xmlGetProp", {root, c.text("lives")}) == 0 &&
              c.u("_xmlChildElementCount", {root}) == 2 && textAt(m.read<uint32_t>(c.u("_xmlNextElementSibling", {c.u("_xmlFirstElementChild", {root})}) + 8)) == "item" && !c.missing,
              "xmlGetProp and the element functions");
        c.u("_xmlSetProp", {root, c.text("level"), c.text("4 < 5")});
        c.u("_xmlNewChild", {root, 0, c.text("note"), c.text("Tom &amp; \"Jerry\" &lt;3")});
        const bool saved = c.i("_xmlSaveFile", {path, doc}) > 0;
        const uint32_t again = c.u("_xmlDocGetRootElement", {c.u("_xmlParseFile", {path})});
        check(saved && textAt(c.u("_xmlGetProp", {again, c.text("level")})) == "4 < 5" &&
              textAt(c.u("_xmlNodeGetContent", {c.u("_xmlLastElementChild", {again})})) == "Tom & \"Jerry\" <3" &&
              c.u("_xmlParseFile", {c.text(folder + "/none.xml")}) == 0 && !c.missing, "xmlSaveFile writes &, < and quotes so that xmlParseFile reads them back");
        std::filesystem::remove(p.hostPath(folder + "/libxml-test.xml"));
        c.missing = false;

        // libxml2 2.9.14 gives no tree for any of these; asked to recover, it keeps what it can. The stray "/" was read for ever.
        bool refused = true;
        for (const char* broken : {"<a>x<</a>", "<a / b='1'></a>", "<a><b></a>", "<a>", "<a", "<a b></a>", "<a/>x", "<a/><b/>", "x<a/>", "</a>", "<a><!-- </a>"})
            refused &= c.u("_xmlParseDoc", {c.text(broken)}) == 0 && c.u("_xmlReadMemory", {c.text(broken), uint32_t(std::strlen(broken)), 0, 0, 0}) == 0;
        const uint32_t kept = c.u("_xmlDocGetRootElement", {c.u("_xmlReadDoc", {c.text("<a / b='1'>x"), 0, 0, 1})});
        check(refused && kept && textAt(m.read<uint32_t>(kept + 8)) == "a" && !c.missing, "a broken XML file is NULL, and with XML_PARSE_RECOVER what could be read");
        c.missing = false;

        std::string events;
        auto hook = [&](const char* name, std::function<void(Ctx&)> f) { return p.registerHostFunction(name, std::move(f)); };
        const uint32_t handler = c.mem(32 * 4);
        m.write<uint32_t>(handler + 27 * 4, 0xDEEDBEAF);
        m.write<uint32_t>(handler + 14 * 4, hook("sax start", [&](Ctx& x) {
            events += "<" + x.proc.readCString(x.cpu.r[1]);
            for (uint32_t a = x.cpu.r[2]; a && x.mem.read<uint32_t>(a); a += 8) events += " " + x.proc.readCString(x.mem.read<uint32_t>(a)) + "=" + x.proc.readCString(x.mem.read<uint32_t>(a + 4));
            events += ">";
        }));
        m.write<uint32_t>(handler + 15 * 4, hook("sax end", [&](Ctx& x) { events += "</" + x.proc.readCString(x.cpu.r[1]) + ">"; }));
        m.write<uint32_t>(handler + 17 * 4, hook("sax text", [&](Ctx& x) { events.append(reinterpret_cast<const char*>(x.mem.host(x.cpu.r[1])), x.cpu.r[2]); }));
        auto sax = [&](const std::string& xml) { events.clear(); return c.i("_xmlSAXUserParseMemory", {handler, 77, c.text(xml), uint32_t(xml.size())}); };
        const std::string plist = "<?xml version=\"1.0\"?>\r\n<!DOCTYPE plist [<!ELEMENT a (b)>]>\n<plist version=\"1.0\"><!-- <no> -->\n<key>a &amp; b</key><x:true c='1' d=\"&#233;\"/><![CDATA[<raw>]]></plist>\n";
        check(sax(plist) == 0 && events == "<plist version=1.0>\n<key>a & b</key><x:true c=1 d=\xC3\xA9></x:true><raw></plist>" && !c.missing, "xmlSAXUserParseMemory reports elements, attributes and text in order");
        // The numbers are what libxml2 2.9.14 answers.
        check(sax("<a><b></a>") == 77 && sax("<a><b></a></a>") == 76 && sax("<a><b>") == 77 && sax("no xml") == 4 && sax("x<a/>") == 4 && sax("<a/>x") == 5 &&
              sax("<a/><b/>") == 5 && sax("") == -1 && sax(" <a/>\n<!-- end -->\n") == 0 && !c.missing, "xmlSAXUserParseMemory says when a file is broken");
        m.write<uint32_t>(handler + 29 * 4, hook("sax2 start", [&](Ctx& x) {
            const uint32_t sp = x.cpu.r[CPU::kSP], count = x.mem.read<uint32_t>(sp + 8), a = x.mem.read<uint32_t>(sp + 16);
            events += "[" + x.proc.readCString(x.cpu.r[1]) + "|" + (x.cpu.r[2] ? x.proc.readCString(x.cpu.r[2]) : "") + "|" + (x.cpu.r[3] ? x.proc.readCString(x.cpu.r[3]) : "");
            for (uint32_t k = 0; k < count; ++k) {
                const uint32_t from = x.mem.read<uint32_t>(a + k * 20 + 12), to = x.mem.read<uint32_t>(a + k * 20 + 16);
                const uint32_t space = x.mem.read<uint32_t>(a + k * 20 + 8);
                events += " " + x.proc.readCString(x.mem.read<uint32_t>(a + k * 20)) + (space ? "{" + x.proc.readCString(space) + "}" : "") + "=" + std::string(reinterpret_cast<const char*>(x.mem.host(from)), to - from);
            }
            events += "]";
        }));
        check(sax("<s:map xmlns:s=\"urn:x\" w=\"10\"><t/></s:map>") == 0 && events == "[map|s|urn:x w=10][t||]" && !c.missing, "and to the namespace callbacks when the handler has them");
        check(sax("<a xmlns='urn:1'><b xmlns='urn:2'><i/></b><c/><d xmlns=''/></a>") == 0 && events == "[a||urn:1][b||urn:2][i||urn:2][c||urn:1][d||]" && !c.missing,
              "a namespace ends with the element that declares it, and xmlns=\"\" takes it away");
        m.write<uint32_t>(handler + 30 * 4, hook("sax2 end", [&](Ctx& x) { events += "[/" + x.proc.readCString(x.cpu.r[1]) + "|" + (x.cpu.r[3] ? x.proc.readCString(x.cpu.r[3]) : "") + "]"; }));
        const std::string builtIn = "http://www.w3.org/XML/1998/namespace";
        check(sax("<r xmlns:p='u' xml:lang='en' p:a='1' b='2'><xml:a/></r>") == 0 && events == "[r|| lang{" + builtIn + "}=en a{u}=1 b=2][a|xml|" + builtIn + "][/a|" + builtIn + "][/r|]" && !c.missing,
              "the prefix xml has its namespace without a declaration");
        m.write<uint32_t>(handler + 29 * 4, 0);
        check(sax("<a xmlns='urn:1'><b xmlns='urn:2'/></a>") == 0 && events == "[/b|urn:2][/a|urn:1]" && !c.missing, "also for a handler that only wants the ends");
        m.write<uint32_t>(handler + 30 * 4, 0);
        m.write<uint32_t>(handler + 27 * 4, 0);
        // libxml2 2.9.14 answers 42 for a name given twice, and nothing against two prefixes of one namespace.
        check(sax("<r a='1' b='2' a='3'/>") == 42 && events.empty() && sax("<r xmlns:p='u' xmlns:p='u'/>") == 42 && sax("<r><b a='1' a='2'>x</b><c/>y</r>") == 42 && events == "<r>xy" &&
              c.u("_xmlParseDoc", {c.text("<r a='1' a='2'/>")}) == 0 && sax("<r xmlns:p='u' xmlns:q='u' p:a='1' q:a='2'/>") == 0 && !c.missing, "an attribute given twice is an error");

        // References. Every number and text here is what libxml2 2.9.14 answers.
        bool numbers = true;
        for (const auto& [text, error] : std::vector<std::pair<std::string, int32_t>>{
                 {"<r>&bogus;</r>", 26}, {"<r a='&bogus;'/>", 26}, {"<!DOCTYPE r><r>&bogus;</r>", 26}, {"<!DOCTYPE r SYSTEM 'r.dtd'><r>&bogus;</r>", 0},
                 {"<r>a & b</r>", 68}, {"<r>&;</r>", 68}, {"<r>&name x</r>", 23}, {"<r>&#0;</r>", 9}, {"<r>&#xZ;</r>", 9}, {"<r>&#65 </r>", 9}, {"<r>&#;</r>", 9},
                 {"<r>&#x110000;</r>", 9}, {"<r>&#xD800;</r>", 9}, {"<r>&#1;</r>", 9}, {"<r><a>&bogus;</b>y</r>", 76}, {"<r>&#x41;&#66;&amp;&lt;&gt;&quot;&apos;</r>", 0}}) {
            const int32_t got = sax(text);
            if (got != error) { std::printf("    %s: %d, not %d\n", text.c_str(), got, error); numbers = false; }
        }
        check(numbers && sax("<r a='1 < 2'/>") != 0 && !c.missing, "a wrong reference in an XML file is an error");
        // What a DOCTYPE has in quotes, in a comment or in an instruction doesn't end it. The numbers are libxml2's again.
        bool typed = true;
        auto& objc = ObjC::rt(p);
        const uint32_t pool = uint32_t(objc.send(c.cpu, uint32_t(objc.send(c.cpu, objc.getClass("NSAutoreleasePool"), "alloc")), "init"));
        for (const auto& [type, error] : std::vector<std::pair<std::string, int32_t>>{
                 {"[<!ELEMENT r ANY><!-- ]> it's --><?x ]> \" ?><!ATTLIST r a CDATA ']>'>]>", 0}, {"SYSTEM 'a>b'>", 0}, {"SYSTEM \"a[b\">", 0}, {"[<!ENTITY e 'a>]'>]>", 0}, {"[<!ELEMENT r ANY>]>", 0},
                 {"SYSTEM 'a>", 4}, {"[<!-- ]>", 4}, {"[<?x ]>", 4}, {"[", 4}}) {
            const std::string text = "<!DOCTYPE r " + type + "<r a='1'>t</r>";
            const int32_t got = sax(text);
            const uint32_t tree = c.u("_xmlParseDoc", {c.text(text)}), first = tree ? c.u("_xmlDocGetRootElement", {tree}) : 0;
            const uint32_t bytes = uint32_t(objc.send(c.cpu, objc.getClass("NSData"), "dataWithBytes:length:", {c.text(text), uint32_t(text.size())}));
            const uint32_t reader = uint32_t(objc.send(c.cpu, uint32_t(objc.send(c.cpu, objc.getClass("NSXMLParser"), "alloc")), "initWithData:", {bytes}));
            const bool cocoa = (uint32_t(objc.send(c.cpu, reader, "parse")) & 0xff) != 0;
            const bool fine = error ? !tree && !cocoa : events == "<r a=1>t</r>" && first && textAt(m.read<uint32_t>(first + 8)) == "r" && textAt(c.u("_xmlNodeGetContent", {first})) == "t" && cocoa;
            if (got != error || !fine) { std::printf("    %s: %d %s, not %d\n", text.c_str(), got, events.c_str(), error); typed = false; }
        }
        objc.send(c.cpu, pool, "drain");
        check(typed && sax("<!DOCTYPE r [<!ENTITY e \"]>\">]><r>&e;</r>") == 0 && sax("<!DOCTYPE r [<!-- ]> --><!ENTITY e 'x'>]><r>&e;</r>") == 0 && !c.missing, "a DOCTYPE ends where it ends");
        check(sax("<r><a>1&bogus;2</a><b/>3</r>") == 26 && events == "<r><a>123" && sax("<r><a b='&bogus;'/></r>") == 26 && events == "<r>" && !c.missing,
              "after it there are no more elements, but the text goes on");
        const char* odd = "<r>x &bogus; y</r>";
        const uint32_t mended = c.u("_xmlDocGetRootElement", {c.u("_xmlReadDoc", {c.text(odd), 0, 0, 1})});
        check(c.u("_xmlParseDoc", {c.text(odd)}) == 0 && mended && textAt(c.u("_xmlNodeGetContent", {mended})) == "x  y" && !c.missing, "and there is no tree, or one without it");

        const auto inside = [&](uint32_t node) { return textAt(c.u("_xmlNodeGetContent", {node})); };
        const uint32_t top = c.u("_xmlDocGetRootElement", {c.u("_xmlParseDoc", {c.text("<r/>")})}), words = c.u("_xmlNewText", {c.text("ab")});
        const bool child = inside(c.u("_xmlNewChild", {top, 0, c.text("n"), c.text("a &lt; b")})) == "a < b" && inside(c.u("_xmlNewTextChild", {top, 0, c.text("t"), c.text("a &lt; b")})) == "a &lt; b";
        c.u("_xmlNodeAddContent", {words, c.text("cd &lt;")});
        const bool longer = inside(words) == "abcd &lt;";
        c.u("_xmlNodeSetContent", {top, c.text("1 &gt; 0")});
        c.u("_xmlSetProp", {top, c.text("p"), c.text("&lt;")});
        check(child && longer && inside(top) == "1 > 0" && textAt(c.u("_xmlGetProp", {top, c.text("p")})) == "&lt;" && !c.missing, "which libxml2 functions read references in their text, and which take it as it is");

        // The same names as in libxml2 2.9.14, and the same numbers for those that can't be one.
        bool names = true;
        for (const auto& [text, error] : std::vector<std::pair<std::string, int32_t>>{
                 {"<1/>", 5}, {"<-a/>", 5}, {"<.a/>", 5}, {"<a$/>", 5}, {"<a,b/>", 5}, {"<a 1='x'/>", 5}, {"<a b$='1'/>", 5}, {"<a b='1' 2='2'>x</a>", 5}, {"<a><1/></a>", 68},
                 {"<r1/>", 0}, {"<a-b.c _d='1'/>", 0}, {"<_:a :b='1'/>", 0}, {"<\xC3\xA9 \xE6\x97\xA5='1'>x</\xC3\xA9>", 0}}) {
            const int32_t got = sax(text);
            const bool tree = c.u("_xmlParseDoc", {c.text(text)}) != 0;
            if (got != error || tree == (error != 0)) { std::printf("    %s: %d, not %d\n", text.c_str(), got, error); names = false; }
        }
        check(names && !c.missing, "what can be a name in an XML file");

        // Also the numbers of libxml2 2.9.14.
        bool strict = true;
        for (const auto& [text, error] : std::vector<std::pair<std::string, int32_t>>{
                 {"<![CDATA[x]]><r/>", 5}, {"  <![CDATA[x]]><r/>", 5}, {"<r/><![CDATA[x]]>", 5}, {"<r/><![CDATA[]]>", 5}, {"<!--c--><r><![CDATA[x]]></r><!--c-->", 0},
                 {"<r a='1'b='2'/>", 65}, {"<r><s a=\"1\"b='2'>x</s></r>", 65}, {"<r a='1'b='2'><s/></r>", 65}, {"<r xmlns:p='u'p:a='1'/>", 65}, {"<r a='1'a='2'/>", 42}, {"<r a='1'?/>", 5},
                 {"<r a='1'/>", 0}, {"<r a='1'></r>", 0}, {"<r a='1'\n\tb='2'/>", 0}, {"<r a='1' ></r>", 0}, {"<r a = '1' b\n=\n'2' />", 0}}) {
            const int32_t got = sax(text);
            const bool tree = c.u("_xmlParseDoc", {c.text(text)}) != 0;
            if (got != error || tree == (error != 0)) { std::printf("    %s: %d, not %d\n", text.c_str(), got, error); strict = false; }
        }
        check(strict && sax("<r><a b='1'c='2'/>x<d/></r>") == 65 && events == "<r>x" && !c.missing, "attributes without a space between them, and CDATA outside of the elements, are errors");

        {
            // Namespaces are saved, and read again. Each text is what libxml2 2.9.14 writes for the same (but for the & in an address, which it leaves as "&#38;").
            const auto written = [&](uint32_t node) {
                const uint32_t buffer = c.u("_xmlBufferCreate", {});
                c.u("_xmlNodeDump", {buffer, 0, node, 0, 0});
                return textAt(c.u("_xmlBufferContent", {buffer}));
            };
            const auto rootOf = [&](uint32_t doc) { return c.u("_xmlDocGetRootElement", {doc}); };
            const uint32_t space = c.u("_xmlNewNode", {0, c.text("r")}), x1 = c.u("_xmlNewNs", {space, c.text("urn:x&<\"y"), c.text("p")}), x2 = c.u("_xmlNewNs", {space, c.text("urn:d"), 0});
            c.u("_xmlSetNs", {space, x1});
            c.u("_xmlNewNsProp", {space, x1, c.text("a"), c.text("1 < 2")});
            c.u("_xmlNewNsProp", {space, x2, c.text("b"), c.text("2")});
            c.u("_xmlNewChild", {space, 0, c.text("c"), c.text("t")});
            const uint32_t bareNs = c.u("_xmlNewChild", {space, x2, c.text("e"), 0});
            c.u("_xmlSetNs", {bareNs, c.u("_xmlNewNs", {bareNs, 0, c.text("q")})});   // one without an address isn't declared
            c.u("_xmlNewNs", {bareNs, c.text(""), 0});
            c.u("_xmlNewNs", {bareNs, c.text("X"), c.text("xml")});
            const std::string byHand = written(space), wantedByHand = "<p:r xmlns:p=\"urn:x&amp;&lt;&quot;y\" xmlns=\"urn:d\" p:a=\"1 &lt; 2\" b=\"2\"><p:c>t</p:c><q:e xmlns=\"\"/></p:r>";
            bool same = byHand == wantedByHand;
            if (!same) std::printf("    %s\n", byHand.c_str());
            for (const std::string text : {"<p:r xmlns:p=\"u\" xmlns=\"d\" p:a=\"1\" b=\"2\"><c/><p:c/><x xmlns=\"\"><y/></x><q:z q:b=\"3\"/></p:r>", "<r xml:space=\"preserve\"><s xml:lang=\"en\"/></r>", "<r><c xmlns:p=\"1\"><p:d/></c><p:e/></r>",
                                           "<r xmlns:p=\"1\"><c xmlns:p=\"2\"><p:d p:i=\"\"/></c><p:e/></r>", "<p:a xmlns:p=\"1\"><p:b xmlns:p=\"a&amp;b\"/><p:c>&lt;</p:c></p:a>", "<a:b:c :x=\"2\"/>"}) {
                const uint32_t read = c.u("_xmlParseDoc", {c.text(text)});
                const uint32_t file = c.text(folder + "/libxml-spaces.xml"), to = c.mem(4), size = c.mem(4);
                const std::string onDisk = p.hostPath(folder + "/libxml-spaces.xml");
                for (const char* save : {"_xmlSaveFile", "_xmlSaveFormatFile", "_xmlSaveFileEnc", "_xmlSaveFormatFileEnc", "_xmlDocDumpMemory", "_xmlDocDumpFormatMemory", "_xmlDocDumpMemoryEnc", "_xmlDocDumpFormatMemoryEnc"}) {
                    const bool toFile = std::string(save).starts_with("_xmlSave"), encoded = std::string(save).ends_with("Enc"), format = std::string(save).find("Format") != std::string::npos;
                    // Nothing of the one before is left that could be taken for this one's.
                    std::filesystem::remove(onDisk);
                    m.write<uint32_t>(to, 0);
                    m.write<uint32_t>(size, 0);
                    int32_t told = 0;
                    if (toFile) told = c.i(save, encoded ? std::vector<uint32_t>{file, read, 0, 0} : std::vector<uint32_t>{file, read, 0});
                    else c.u(save, encoded ? std::vector<uint32_t>{read, to, size, 0, 0} : std::vector<uint32_t>{read, to, size, format});
                    const uint32_t made = m.read<uint32_t>(to);
                    const bool whole = toFile ? std::filesystem::exists(onDisk) && told == int32_t(std::filesystem::file_size(onDisk)) : made && p.readCString(made).size() == m.read<uint32_t>(size);
                    const uint32_t back = !whole ? 0 : toFile ? c.u("_xmlParseFile", {file}) : c.u("_xmlParseDoc", {made});
                    const std::string got = back ? written(rootOf(back)) : "nothing";
                    if (got != text) { std::printf("    %s: %s, not %s\n", save, got.c_str(), text.c_str()); same = false; }
                }
                std::filesystem::remove(onDisk);
            }
            check(same && !c.missing, "namespaces are kept when an XML file is read and saved");
            const uint32_t doc = c.u("_xmlParseDoc", {c.text("<p:r xmlns:p='u' xmlns='d' p:a='1' b='2'><c/><x xmlns=''/><q:z/><y xmlns:p='v' xmlns='w'><p:i/><i/></y><p:j/><k xmlns:p='x'/>"
                                                             "<p:l/><m/><n xmlns:p='' p:o='3' xml:lang='en'/><p:s xml:space='preserve'/></p:r>")});
            const std::string xmlSpace = "http://www.w3.org/XML/1998/namespace";
            const auto namesIn = [&](auto& self, uint32_t node) -> std::string {
                const uint32_t ns = m.read<uint32_t>(node + 36);
                std::string out = textAt(m.read<uint32_t>(node + 8)) + (ns ? "=" + textAt(m.read<uint32_t>(ns + 8)) : std::string());
                for (uint32_t a = m.read<uint32_t>(node + 44); a; a = m.read<uint32_t>(a + 24)) out += " @" + self(self, a);
                if (m.read<uint32_t>(node + 4) == 1) for (uint32_t e = c.u("_xmlFirstElementChild", {node}); e; e = c.u("_xmlNextElementSibling", {e})) out += " " + self(self, e);
                return out;
            };
            // As libxml2 2.9.14 reads it: a namespace ends with its element, and xmlns:p="" is left out.
            const std::string names = namesIn(namesIn, rootOf(doc)), wantedNames = "r=u @a=u @b c=d x q:z y=w i=v i=w j=u k=d l=u m=d n=d @o=u @lang=" + xmlSpace + " s=u @space=" + xmlSpace;
            if (names != wantedNames) std::printf("    %s\n", names.c_str());
            check(names == wantedNames && !c.missing, "and an element or attribute that was read has its namespace");
            // "xml" is the document's (+52), so a copy has one of its own.
            const auto usesOwn = [&](uint32_t d) {
                const uint32_t last = m.read<uint32_t>(rootOf(d) + 16), before = m.read<uint32_t>(last + 28), own = m.read<uint32_t>(d + 52);
                return own && m.read<uint32_t>(c.u("_xmlHasProp", {last, c.text("space")}) + 36) == own && m.read<uint32_t>(c.u("_xmlHasProp", {before, c.text("lang")}) + 36) == own;
            };
            const uint32_t copied = c.u("_xmlCopyNode", {doc, 1});
            check(usesOwn(doc) && usesOwn(copied) && m.read<uint32_t>(doc + 52) != m.read<uint32_t>(copied + 52) && namesIn(namesIn, rootOf(copied)) == wantedNames && written(rootOf(copied)) == written(rootOf(doc)) && !c.missing,
                  "a copied XML document has the namespace of xml:lang itself");
            // Attributes of one name in several namespaces. All of it is what libxml2 2.9.14 answers.
            const uint32_t many = c.u("_xmlParseDoc", {c.text("<r xmlns:p='u' xmlns:q='v' p:id='1' id='2' q:id='3' xml:lang='en'><c p:id='4'/></r>")}), top = rootOf(many), child = c.u("_xmlFirstElementChild", {top});
            const auto look = [&](uint32_t node, const char* name) {
                const uint32_t n = c.text(name);
                std::string out = textAt(c.u("_xmlGetProp", {node, n})) + (c.u("_xmlHasProp", {node, n}) ? "+ " : "- ") + textAt(c.u("_xmlGetNoNsProp", {node, n}));
                for (const char* in : {"", "u", "v", "w", xmlSpace.c_str()}) {
                    const uint32_t address = *in ? c.text(in) : 0, attribute = c.u("_xmlHasNsProp", {node, n, address}), ns = attribute ? m.read<uint32_t>(attribute + 36) : 0;
                    out += " " + textAt(c.u("_xmlGetNsProp", {node, n, address})) + (attribute && textAt(ns ? m.read<uint32_t>(ns + 8) : 0) == (*in ? in : "(null)") ? "+" : "-");
                }
                return out;
            };
            const std::string none = "(null)- (null) (null)- (null)- (null)- (null)- (null)-";
            bool apart = look(top, "id") == "1+ 2 2+ 1+ 3+ (null)- (null)-" && look(top, "lang") == "en+ (null) (null)- (null)- (null)- (null)- en+" && look(top, "p:id") == none && look(top, "none") == none &&
                         look(child, "id") == "4+ (null) (null)- 4+ (null)- (null)- (null)-" && look(child, "lang") == none;
            for (const auto& [name, value] : {std::pair{"p:id", "5"}, {"id", "6"}, {"xml:lang", "de"}, {"xml:space", "preserve"}, {"z:id", "7"}, {"q:new", "8"}, {":x", "9"}})
                for (const uint32_t node : {top, child}) apart = apart && c.u("_xmlSetProp", {node, c.text(name), c.text(value)});
            const std::string set = written(top);
            apart = apart && set == "<r xmlns:p=\"u\" xmlns:q=\"v\" p:id=\"5\" id=\"6\" q:id=\"3\" xml:lang=\"de\" xml:space=\"preserve\" z:id=\"7\" q:new=\"8\" :x=\"9\">"
                                    "<c p:id=\"5\" id=\"6\" xml:lang=\"de\" xml:space=\"preserve\" z:id=\"7\" q:new=\"8\" :x=\"9\"/></r>";
            std::string gone;
            for (const char* name : {"id", "id", "new", "lang", "z:id", "p:id"}) gone += std::to_string(c.i("_xmlUnsetProp", {top, c.text(name)})) + " ";
            for (const char* name : {"id", "id"}) gone += std::to_string(c.i("_xmlUnsetProp", {child, c.text(name)})) + " ";
            const std::string left = written(top);
            apart = apart && gone == "0 -1 -1 -1 0 -1 0 -1 " && left == "<r xmlns:p=\"u\" xmlns:q=\"v\" p:id=\"5\" q:id=\"3\" xml:lang=\"de\" xml:space=\"preserve\" q:new=\"8\" :x=\"9\">"
                                                                      "<c p:id=\"5\" xml:lang=\"de\" xml:space=\"preserve\" z:id=\"7\" q:new=\"8\" :x=\"9\"/></r>";
            if (!apart) std::printf("    %s\n    %s\n    %s\n", set.c_str(), gone.c_str(), left.c_str());
            const uint32_t lone = rootOf(c.u("_xmlParseDoc", {c.text("<r xmlns='d'/>")}));   // an attribute is never in the default one
            for (const auto& [name, value] : {std::pair{":x", "9"}, {"y", "8"}, {"z:", "7"}}) c.u("_xmlSetProp", {lone, c.text(name), c.text(value)});
            apart = apart && written(lone) == "<r xmlns=\"d\" :x=\"9\" y=\"8\" z:=\"7\"/>";
            check(apart && c.u("_xmlSearchNs", {many, child, c.text("xml")}) == m.read<uint32_t>(many + 52) && !c.missing, "attributes of the same name in different namespaces are told apart");
            // The other prefix of the same address: the attribute has that one then.
            const uint32_t two = c.u("_xmlParseDoc", {c.text("<r xmlns:p='u' xmlns:q='u' p:id='1'/>")});
            c.u("_xmlSetProp", {rootOf(two), c.text("q:id"), c.text("2")});
            check(written(rootOf(two)) == "<r xmlns:p=\"u\" xmlns:q=\"u\" q:id=\"2\"/>" && !c.missing, "an attribute that is set again gets the prefix that it is set with");
            // An element that is in no document yet knows xml:lang too, and so does one in it.
            const uint32_t loose = c.u("_xmlNewNode", {0, c.text("r")}), inside = c.u("_xmlNewChild", {loose, 0, c.text("c"), 0}), address = c.text(xmlSpace);
            const auto lang = [&](uint32_t node) { const uint32_t v = c.u("_xmlGetNsProp", {node, c.text("lang"), address}); return v ? p.readCString(v) : std::string("none"); };
            c.u("_xmlSetProp", {inside, c.text("xml:lang"), c.text("de")});
            for (const char* value : {"fr", "en"}) c.u("_xmlSetProp", {loose, c.text("xml:lang"), c.text(value)});
            bool known = written(loose) == "<r xml:lang=\"en\"><c xml:lang=\"de\"/></r>" && lang(loose) == "en" && lang(inside) == "de" &&
                         m.read<uint32_t>(loose + 48) && !m.read<uint32_t>(m.read<uint32_t>(loose + 48));   // kept by the element, once
            const uint32_t home = c.u("_xmlNewDoc", {c.text("1.0")});
            c.u("_xmlDocSetRootElement", {home, loose});
            known = known && lang(loose) == "en" && c.u("_xmlSetProp", {loose, c.text("xml:lang"), c.text("it")}) && written(loose) == "<r xml:lang=\"it\"><c xml:lang=\"de\"/></r>" && lang(loose) == "it";
            // By its address it is the same one as by its prefix, and the document's.
            known = known && c.u("_xmlSearchNsByHref", {home, loose, address}) == m.read<uint32_t>(home + 52) && m.read<uint32_t>(home + 52) == c.u("_xmlSearchNs", {home, loose, c.text("xml")}) &&
                    c.u("_xmlSearchNsByHref", {0, c.u("_xmlNewNode", {0, c.text("r")}), address}) && !c.u("_xmlSearchNsByHref", {0, 0, address});
            check(known && !c.missing, "xml:lang has its namespace in an element without a document");
            const auto roomLeft = [&] { return p.heap().stats().liveBlocks; };
            const uint32_t plain = c.text("<r><c b='1'/></r>"), spaced = c.text("<r xmlns:p='u'><p:c b='1'/></r>");
            const uint64_t b0 = roomLeft();
            c.u("_xmlParseDoc", {plain});
            const uint64_t b1 = roomLeft();
            c.u("_xmlParseDoc", {spaced});
            check(roomLeft() - b1 == b1 - b0 + 3, "a namespace that is read takes no more memory than it has");   // itself, its address and its prefix
        }

        // What is taken out of a tree is given back, but for a node that the game only unlinks: it frees that one itself.
        const uint32_t key = c.text("key"), first = c.text("first"), second = c.text("second"), deep = c.text("a<b>c</b>");
        const uint32_t branch = c.u("_xmlDocGetRootElement", {c.u("_xmlParseDoc", {c.text("<r/>")})}), piece = c.u("_xmlNewText", {first});
        const auto fill = [&] {
            const uint32_t inner = c.u("_xmlNewChild", {c.u("_xmlNewChild", {branch, 0, key, first}), 0, key, second});
            c.u("_xmlNewProp", {inner, key, first});
            c.u("_xmlNewNs", {inner, first, key});
            c.u("_xmlNewNs", {inner, second, first});
        };
        c.u("_xmlNodeSetContent", {branch, first});
        const uint64_t blocks = p.heap().stats().liveBlocks;
        bool same = true;
        for (int turn = 0; turn < 20; ++turn) {
            c.u("_xmlSetProp", {branch, key, first});
            const uint32_t attribute = c.u("_xmlHasProp", {branch, key});
            same &= c.u("_xmlSetProp", {branch, key, second}) == attribute && c.u("_xmlHasProp", {branch, key}) == attribute;
            c.i(turn % 2 ? "_xmlUnsetProp" : "_xmlRemoveProp", turn % 2 ? std::vector<uint32_t>{branch, key} : std::vector<uint32_t>{attribute});
            same &= c.u("_xmlHasProp", {branch, key}) == 0;
            fill();
            c.u("_xmlNodeSetContent", {branch, turn % 2 ? deep : first});
            c.u("_xmlNodeSetContent", {piece, second});
        }
        c.u("_xmlNodeSetContent", {branch, first});
        const uint64_t after = p.heap().stats().liveBlocks;
        if (after != blocks) std::printf("    %llu blocks, then %llu\n", static_cast<unsigned long long>(blocks), static_cast<unsigned long long>(after));
        const uint32_t loose = c.u("_xmlNewProp", {branch, key, first});
        c.u("_xmlUnlinkNode", {loose});
        check(same && after == blocks && inside(branch) == "first" && inside(piece) == "second" && c.u("_xmlHasProp", {branch, key}) == 0 && inside(loose) == "first" && p.heap().blockSize(loose) &&
              p.heap().blockSize(m.read<uint32_t>(loose + 12)) && !c.missing,
              "what an XML tree doesn't need any more is freed, and an unlinked node isn't");

        // A copy has the namespaces that it uses, also when the tree it came from is gone. (As xmlCopyNode of 2.9.14 does it.)
        // <r><b xmlns:p="u" xmlns="d" xmlns:q="n"><c z="3"><e/><f/></c></b></r>, with b and f in "d", c, its z and e in "u"
        const uint32_t from = c.u("_xmlDocGetRootElement", {c.u("_xmlParseDoc", {c.text("<r><b><c><e/><f/></c></b></r>")})});
        const uint32_t outer = c.u("_xmlFirstElementChild", {from}), middle = c.u("_xmlFirstElementChild", {outer}), leaf = c.u("_xmlFirstElementChild", {middle});
        const uint32_t u = c.u("_xmlNewNs", {outer, c.text("u"), c.text("p")}), d = c.u("_xmlNewNs", {outer, c.text("d"), 0});
        c.u("_xmlNewNs", {outer, c.text("n"), c.text("q")});
        for (const auto& [node, ns] : {std::pair{outer, d}, {middle, u}, {leaf, u}, {c.u("_xmlNextElementSibling", {leaf}), d}}) c.u("_xmlSetNs", {node, ns});
        const uint32_t z = c.u("_xmlNewNsProp", {middle, u, c.text("z"), c.text("3")});
        const uint32_t part = c.u("_xmlCopyNode", {middle, 1}), whole = c.u("_xmlCopyNode", {outer, 1}), bare = c.u("_xmlCopyNode", {middle, 0}), start = c.u("_xmlCopyNode", {middle, 2});
        const uint32_t alone = c.u("_xmlCopyNode", {z, 1}), all = c.u("_xmlCopyNode", {m.read<uint32_t>(from + 32), 1});
        c.u("_xmlNodeSetContent", {from, first});
        const auto space = [&](uint32_t node) {   // the namespace of a node, and whether its tree declares it
            const uint32_t ns = m.read<uint32_t>(node + 36);
            if (!ns) return std::string("none");
            bool declared = false;
            for (uint32_t up = node; up; up = m.read<uint32_t>(up + 20)) for (uint32_t d = m.read<uint32_t>(up + 48); d; d = m.read<uint32_t>(d)) declared |= d == ns;
            if (!declared || !p.heap().blockSize(ns)) return std::string("lost");
            return textAt(m.read<uint32_t>(ns + 12)) + "=" + textAt(m.read<uint32_t>(ns + 8));
        };
        const auto spaces = [&](uint32_t node) {
            const uint32_t e = c.u("_xmlFirstElementChild", {node});
            return space(node) + " " + space(c.u("_xmlHasProp", {node, c.text("z")})) + " " + space(e) + " " + space(c.u("_xmlNextElementSibling", {e}));
        };
        const auto declared = [&](uint32_t node) { int n = 0; for (uint32_t ns = m.read<uint32_t>(node + 48); ns; ns = m.read<uint32_t>(ns)) ++n; return std::to_string(n); };
        const std::string copies = spaces(part) + " " + declared(part) + ", " + space(whole) + " " + spaces(c.u("_xmlFirstElementChild", {whole})) + " " + declared(whole) + ", " + space(bare) + ", " + space(start) +
                                   ", " + spaces(c.u("_xmlFirstElementChild", {c.u("_xmlFirstElementChild", {c.u("_xmlDocGetRootElement", {all})})}));
        const std::string wanted = "p=u p=u p=u (null)=d 2, (null)=d p=u p=u p=u (null)=d 3, none, p=u, p=u p=u p=u (null)=d";
        if (copies != wanted) std::printf("    %s\n", copies.c_str());
        const bool amount = !m.read<uint32_t>(bare + 12) && !m.read<uint32_t>(bare + 44) && !m.read<uint32_t>(start + 12) && textAt(c.u("_xmlGetProp", {start, c.text("z")})) == "3" &&
                            inside(alone) == "3" && !m.read<uint32_t>(alone + 36) && !m.read<uint32_t>(alone + 48);
        check(copies == wanted && amount && !c.missing, "a copy of an XML node owns the namespaces it uses");
        c.missing = false;
    }
    {
        // Memory that ends past the last address: the game's own mistake, so a fault in the game and not in HydrogenVM.
        // The last page itself can be used here, so that nothing but the end is wrong.
        const uint32_t end = 0xFFFFFFF8u, small = c.mem(64), lastPage = 0xFFFFF000u;
        const bool wasMapped = m.isMapped(lastPage);
        if (!wasMapped) m.map(lastPage, 0x1000);
        const auto faults = [&](const char* name, const std::vector<uint32_t>& args) {
            try { c.u(name, args); } catch (const CPU::GuestFault& f) { return f.exit == CPU::Exit::MemFault; }
            return false;
        };
        check(faults("_memmem", {end, 0x1000, small, 4}) && faults("_memmem", {small, 64, end, 32}) && faults("_uuid_clear", {end}) && faults("_uuid_copy", {small, end}) &&
              faults("_uuid_compare", {end, small}) && faults("_uuid_is_null", {end}) && faults("_memset_pattern8", {small, end + 4, 16}) &&
              faults("_wcpcpy", {end, c.wide("abcdef")}) && faults("_xmlSAXUserParseMemory", {0xFFFFFF92u, 0, c.text("<r/>"), 4}) && !c.missing,
              "memory past the last address is a guest fault");
        const std::string ws = "SbIwSt11char_traitsIwESaIwEE";
        const uint32_t text = c.mem(4);
        c.u(("__ZN" + ws + "C1EPKwRKS1_").c_str(), {text, c.wide("abcdef"), 0});
        check(faults(("__ZN" + ws + "7_M_moveEPwPKwm").c_str(), {end, small, 8}) && faults(("__ZN" + ws + "7_M_moveEPwPKwm").c_str(), {small, end, 8}) &&
              faults(("__ZNK" + ws + "4copyEPwmm").c_str(), {text, end, 6, 0}) && faults("__ZNSs7_M_moveEPcPKcm", {end, small, 32}) &&
              faults("_xmlSAXUserParseMemory", {small, 0, end, 32}) && faults("_xmlParseMemory", {end, 32}) && faults("_xmlReadMemory", {end, 32, 0, 0, 0}) &&
              faults("_xmlStrndup", {end, 32}) && !c.missing, "also for a wide string and an XML text");
        if (!wasMapped) m.unmap(lastPage, 0x1000);

        // The last bytes of what the game may read: a function with a length looks at no more than that.
        // (The page after them is gone. One that is only protected can still be read by HydrogenVM itself.)
        // What goes has to be a whole page of the host's: the block itself can start in the middle of one.
        const uint32_t page = uint32_t(m.hostPageSize()), pages = c.u("_mmap", {0, page * 3, 3, 0x1002, uint32_t(-1), 0, 0});
        const uint32_t gone = (pages + page + page - 1) / page * page, last = gone - 1;
        m.unmap(gone, page);
        m.write<uint8_t>(last - 1, 0); m.write<uint8_t>(last, 'A');
        bool inside = false;
        try {
            const uint32_t copy = c.u("_xmlStrndup", {last - 1, 2});
            inside = c.i("_xmlStrncmp", {last, c.text("Abc"), 1}) == 0 && c.i("_xmlStrncasecmp", {c.text("abc"), last, 1}) == 0 &&
                     c.i("_xmlStrncmp", {c.text("Abc"), c.text("Abd"), 3}) < 0 && c.i("_xmlStrcasecmp", {c.text("ABC"), c.text("ab")}) > 0 &&
                     m.read<uint8_t>(copy) == 0 && m.read<uint8_t>(copy + 1) == 'A' && m.read<uint8_t>(copy + 2) == 0;
        } catch (const CPU::GuestFault& f) { std::printf("    %s\n", f.what()); }
        inside = inside && !m.isMapped(gone);
        m.map(gone, page);
        c.u("_munmap", {pages, page * 3});
        check(inside && !c.missing, "xmlStrncmp, xmlStrncasecmp and xmlStrndup read as many bytes as they are told");
        c.missing = false;
    }
    {
        // No memory left: nothing the game had is lost, and qsort, which can't fail, still sorts. In a process of its
        // own, as a heap that was full once stays mapped, and other checks need an address that isn't.
        ProcessConfig cfg;
        cfg.homePath = "/tmp/hvm_full_" + std::to_string(getpid());
        {
            Process full(cfg);
            CPU::Cpu cpu2;
            Libc f{full, cpu2};
            auto& fm = full.mem();
            const uint32_t compare = f.mem(20), count = 300, width = 1000, records = f.mem(count * width), first = f.text(std::string(300000, 'a')), more = f.text("b");
            fm.write<uint32_t>(compare + 12, full.registerHostFunction("compare block", [](Ctx& x) {
                const uint32_t l = x.mem.read<uint32_t>(x.cpu.r[1]), r = x.mem.read<uint32_t>(x.cpu.r[2]);
                x.cpu.r[0] = l < r ? uint32_t(-1) : l > r;
            }));
            for (uint32_t k = 0; k < count; ++k) for (uint32_t at : {0u, width - 4}) fm.write<uint32_t>(records + k * width + at, (k * 7919) % count);
            std::vector<uint32_t> all;
            for (uint32_t size = 256u << 20; size >= 1u << 16; size /= 2) while (const uint32_t a = full.heap().alloc(size)) all.push_back(a);
            const bool none = !full.heap().alloc(count * width);
            f.call("_qsort_b", {records, count, width, compare});
            const bool same = f.u("_xmlStrcat", {first, more}) == first;
            const uint32_t length = full.heap().blockSize(first) ? f.u("_strlen", {first}) : 0;
            for (const uint32_t a : all) full.heap().free(a);
            bool order = true;
            for (uint32_t k = 0; k < count; ++k) for (uint32_t at : {0u, width - 4}) order &= fm.read<uint32_t>(records + k * width + at) == k;
            check(none && order && !f.missing, "qsort_b sorts without memory for a copy");
            check(none && same && length == 300000 && f.u("_strlen", {f.u("_xmlStrcat", {first, more})}) == 300001 && !f.missing, "xmlStrcat without memory leaves the first text as it was");
        }
        std::filesystem::remove_all(cfg.homePath);
    }
    {
        // A text in the current character set, the wide forms, and lines that stay until the next one of the same file.
        const std::string folder = p.guestHomePath() + "/Documents";
        std::filesystem::create_directories(p.hostPath(folder));
        const uint32_t one = c.text(folder + "/one.txt"), two = c.text(folder + "/two.txt"), write = c.text("w"), read = c.text("r"), length = c.mem(4);
        const auto content = [&](uint32_t path) {
            const uint32_t fp = c.u("_fopen", {path, read}), room = c.mem(64), n = c.u("_fread", {room, 1, 63, fp});
            c.u("_fclose", {fp});
            return std::string(reinterpret_cast<const char*>(m.host(room)), std::min(n, 63u));
        };
        uint32_t fp = c.u("_fopen", {one, write});
        c.u("_fputs", {c.text("thrown away"), fp});
        c.u("_fpurge", {fp});
        const bool latin = c.i("_fputwc", {0xE9, fp}) == 0xE9;
        m.write<uint32_t>(c.u("___error", {}), 0);
        const bool euro = c.i("_fputwc", {0x20AC, fp}) == -1 && m.read<int32_t>(c.u("___error", {})) == 92 && c.i("_fputws", {c.wide("ab"), fp}) >= 0;
        const uint32_t odd = c.wide("cd?");
        m.write<uint32_t>(odd + 8, 0x20AC);
        const bool none = c.i("_fputws", {odd, fp}) == -1;   // Darwin converts the text before it writes any of it
        c.u("_fclose", {fp});
        check(content(one) == "\xE9" "ab" && latin && euro && none && !c.missing, "fpurge drops what was not written yet; a wide character that is no byte can't be written");

        fp = c.u("_fopen", {one, write}); c.u("_fputs", {c.text("first\nsecond\n"), fp}); c.u("_fclose", {fp});
        fp = c.u("_fopen", {two, write}); c.u("_fputs", {c.text("other\n"), fp}); c.u("_fclose", {fp});
        const auto blocks = p.heap().stats().liveBlocks;
        const uint32_t a = c.u("_fopen", {one, read}), b = c.u("_fopen", {two, read});
        const uint32_t lineA = c.u("_fgetln", {a, length}), lengthA = m.read<uint32_t>(length), lineB = c.u("_fgetln", {b, length});
        const bool both = lineA && lineB && lineA != lineB && lengthA == 6 && std::memcmp(m.host(lineA), "first\n", 6) == 0 && std::memcmp(m.host(lineB), "other\n", 6) == 0;
        check(both && c.i("_ungetwc", {0x20AC, a}) == -1 && !c.missing, "fgetln keeps a line for each file");
        c.u("_fclose", {a}); c.u("_fclose", {b});
        check(p.heap().stats().liveBlocks == blocks, "and gives its memory back when the file is closed");
        std::filesystem::remove(p.hostPath(folder + "/one.txt")); std::filesystem::remove(p.hostPath(folder + "/two.txt"));
        c.missing = false;
    }
    {
        // Where a file stream's buffer is: read from the calls of a real game (Art of Glow), whose is_open() is inlined.
        const std::string t = "IcSt11char_traitsIcEE", folder = p.guestHomePath() + "/Documents";
        std::filesystem::create_directories(p.hostPath(folder));
        const uint32_t path = c.text(folder + "/stream.txt");
        bool found = true;
        for (const auto& [cls, at, mode] : std::vector<std::tuple<std::string, uint32_t, uint32_t>>{{"14basic_ofstream", 8, 16}, {"14basic_ifstream", 8, 8}, {"13basic_fstream", 12, 8 | 16}}) {
            const uint32_t s = c.mem(256);
            c.u(("__ZNSt" + cls + t + "C1EPKcSt13_Ios_Openmode").c_str(), {s, path, mode});
            const auto open = [&] { return c.u(("__ZNKSt13basic_filebuf" + t + "7is_openEv").c_str(), {s + at}) & 0xFF; };
            const bool is = open() == 1, buffer = c.u(("__ZNKSt" + cls + t + "5rdbufEv").c_str(), {s}) == s + at;
            c.u(("__ZNSt" + cls + t + "5closeEv").c_str(), {s});
            if (!is || !buffer || open()) { std::printf("    %s: open %d, rdbuf %d\n", cls.c_str(), is, buffer); found = false; }
            c.u(("__ZNSt" + cls + t + "D1Ev").c_str(), {s});
        }
        check(found && !c.missing, "is_open() and rdbuf() of ofstream, ifstream and fstream");
        std::filesystem::remove(p.hostPath(folder + "/stream.txt"));
        c.missing = false;
    }
    {
        const std::string t = "St11char_traitsIcE", textBuf = "St15basic_stringbufIc" + t + "SaIcEE";
        const auto input = [&](const char* v, uint32_t mode) {
            const uint32_t s = c.mem(4), b = c.mem(64), in = c.mem(160);
            c.u("__ZNSsC1EPKcRKSaIcE", {s, c.text(v), 0});
            c.u(("__ZN" + textBuf + "C1ERKSsSt13_Ios_Openmode").c_str(), {b, s, mode});
            c.u(("__ZNSiC1EPSt15basic_streambufIc" + t + "E").c_str(), {in, b});
            return in;
        };
        // [stringbuf.virtuals]: a character that wasn't there can only be put back in a buffer for writing.
        const auto putBack = [&](uint32_t mode, char letter) {
            const uint32_t in = input("ab", mode);
            c.u("__ZNSi3getEv", {in});
            c.u("__ZNSi7putbackEc", {in, uint32_t(letter)});
            const bool bad = m.read<uint32_t>(in + 8 + 20) & 1;
            return bad ? std::string("bad") : std::string(1, char(c.u("__ZNSi3getEv", {in})));
        };
        check(putBack(8, 'a') == "a" && putBack(8, 'z') == "bad" && putBack(8 | 16, 'z') == "z" && !c.missing, "putback of another character needs a buffer for writing");

        const auto live = [&] { return p.heap().stats().liveBlocks; };
        const auto grow = [&](uint32_t ios, uint32_t slot, uint32_t value) { const uint32_t cell = c.u("__ZNSt8ios_base13_M_grow_wordsEib", {ios, slot, 1}); m.write<uint32_t>(cell + 4, value); return cell; };
        const auto badFrees = p.heap().stats().badFrees;
        const uint32_t in = input("ab", 8);
        auto before = live();
        grow(in + 8, 40, 7);
        const bool grown = live() == before + 1;
        c.u("__ZNSiD1Ev", {in});
        check(grown && live() == before && !c.missing, "a stream's iword() values go with the stream");
        c.u("__ZNSt8ios_baseD2Ev", {in + 8});
        const uint32_t alone = c.mem(136), base = c.mem(136);
        c.u("__ZNSt8ios_baseC2Ev", {alone}); c.u("__ZNSt8ios_baseC2Ev", {base});
        grow(alone, 40, 1); grow(base, 40, 1);
        c.u("__ZNSt8ios_baseD2Ev", {base});
        c.u("__ZNSt9basic_iosIcSt11char_traitsIcEED0Ev", {alone});   // delete
        check(live() == before + 1 && !c.missing, "and with the parts of one");   // `base` itself is left
        // delete, by the stream itself and by its other parts
        const std::string sb = "EPSt15basic_streambufIc" + t + "E";
        bool deleted = true;
        for (const auto& [name, ctor, ios, part] : std::vector<std::tuple<const char*, std::string, uint32_t, uint32_t>>{
                 {"__ZNSiD0Ev", "__ZNSiC1" + sb, 8, 0}, {"__ZTv0_n12_NSiD0Ev", "__ZNSiC1" + sb, 8, 8}, {"__ZNSoD0Ev", "__ZNSoC1" + sb, 4, 0},
                 {"__ZTv0_n12_NSoD0Ev", "__ZNSoC1" + sb, 4, 4}, {"__ZNSdD0Ev", "__ZNSdC1" + sb, 12, 0}, {"__ZThn8_NSdD0Ev", "__ZNSdC1" + sb, 12, 8}}) {
            before = live();
            const uint32_t s = c.mem(160);
            c.u(ctor.c_str(), {s, 0});
            grow(s + ios, 40, 1);
            const auto had = live();
            c.u(name, {s + part});
            if (had != before + 2 || live() != before) { std::printf("    %s: %lld blocks, then %lld\n", name, (long long)(had - before), (long long)(live() - before)); deleted = false; }
        }
        check(deleted && !c.missing, "also when it is deleted");
        // copyfmt() takes the values along, into storage of its own.
        before = live();
        const uint32_t from = c.mem(160), to = c.mem(160), small = c.mem(160);
        for (const uint32_t s : {from, to, small}) c.u(("__ZNSiC1" + sb).c_str(), {s, 0});
        grow(from + 8, 20, 77); grow(to + 8, 60, 5);
        m.write<uint32_t>(m.read<uint32_t>(small + 8 + 104) + 3 * 8 + 4, 33);
        const std::string copyfmt = "__ZNSt9basic_iosIc" + t + "E7copyfmtERKS2_";
        const auto word = [&](uint32_t s, uint32_t slot) { return m.read<uint32_t>(s + 8 + 100) > slot ? m.read<uint32_t>(m.read<uint32_t>(s + 8 + 104) + slot * 8 + 4) : 0; };
        c.u(copyfmt.c_str(), {to + 8, from + 8});
        c.u(copyfmt.c_str(), {to + 8, to + 8});
        const bool taken = word(to, 20) == 77 && word(to, 60) == 0 && m.read<uint32_t>(to + 8 + 104) != m.read<uint32_t>(from + 8 + 104);
        c.u(copyfmt.c_str(), {from + 8, small + 8});
        const bool shrunk = word(from, 3) == 33 && word(from, 20) == 0 && m.read<uint32_t>(from + 8 + 104) == from + 8 + 36 && word(to, 20) == 77;
        for (const uint32_t s : {from, to, small}) c.u("__ZNSiD0Ev", {s});
        check(taken && shrunk && live() == before && p.heap().stats().badFrees == badFrees && !c.missing, "copyfmt copies the iword() values, and nothing is freed twice");

        // begin() marks a string as not to be shared; it still has to be freed.
        const uint32_t s = c.mem(4), w = c.mem(4), wide = c.wide("a wide text"), text = c.text("a text longer than any inline buffer");
        const auto blocks = p.heap().stats().liveBlocks;
        c.u("__ZNSsC1EPKcRKSaIcE", {s, text, 0});
        c.u("__ZNSs5beginEv", {s});
        c.u("__ZNSsD1Ev", {s});
        c.u("__ZNSbIwSt11char_traitsIwESaIwEEC1EPKwRKS1_", {w, wide, 0});
        c.u("__ZNSbIwSt11char_traitsIwESaIwEE5beginEv", {w});
        c.u("__ZNSbIwSt11char_traitsIwESaIwEED1Ev", {w});
        check(p.heap().stats().liveBlocks == blocks && !c.missing, "a std::string that was looked at with begin() is freed too");
        c.missing = false;
    }
    {
        const uint32_t made = p.registerHostFunction("test ctor 2", [](Ctx&) {});
        const uint32_t array = c.u("___cxa_vec_new", {3, 12, 8, made, 0});
        check(m.read<uint32_t>(array - 8) == 12 && m.read<uint32_t>(array - 4) == 3 && !c.missing, "new[] keeps the size of one element in front of the count, as ARM's C++ rules say");
        std::string said;
        try { c.u("__ZSt18__throw_bad_typeidv", {c.text("left in r0")}); } catch (const std::exception& e) { said = e.what(); }
        check(said.find("bad_typeid") != std::string::npos && said.find("left in r0") == std::string::npos && !c.missing, "std::bad_typeid has no text of its own to read");

        {   // funopen: a file that is the game's own functions
            std::string data = "first line\nsecond";
            int64_t at = 0;
            int closed = 0;
            const uint32_t read = p.registerHostFunction("test stream read", [&](Ctx& x) {
                const size_t n = std::min<size_t>(x.cpu.r[2], data.size() - size_t(at));
                std::memcpy(x.mem.host(x.cpu.r[1]), data.data() + at, n);
                at += int64_t(n), x.cpu.r[0] = uint32_t(n);
            });
            const uint32_t write = p.registerHostFunction("test stream write", [&](Ctx& x) { data.append(reinterpret_cast<const char*>(x.mem.host(x.cpu.r[1])), x.cpu.r[2]); x.cpu.r[0] = x.cpu.r[2]; });
            const uint32_t seek = p.registerHostFunction("test stream seek", [&](Ctx& x) {   // (cookie, 64 bits, whence)
                const int64_t by = int64_t(uint64_t(x.cpu.r[2]) << 32 | x.cpu.r[1]);
                at = (x.cpu.r[3] == 0 ? 0 : x.cpu.r[3] == 1 ? at : int64_t(data.size())) + by;
                x.cpu.r[0] = uint32_t(at), x.cpu.r[1] = uint32_t(uint64_t(at) >> 32);
            });
            const uint32_t close = p.registerHostFunction("test stream close", [&](Ctx& x) { closed += x.cpu.r[0] == 77 ? 1 : 100; x.cpu.r[0] = 0; });
            const uint32_t from = c.u("_funopen", {77, read, 0, seek, close}), buf = c.mem(64);
            const bool line = from && c.u("_fgets", {buf, 64, from}) == buf && p.readCString(buf) == "first line\n";
            const bool end = line && c.i("_fseek", {from, uint32_t(-6), 2}) == 0 && c.i("_ftell", {from}) == 11 && c.u("_fread", {buf, 1, 64, from}) == 6 && std::memcmp(m.host(buf), "second", 6) == 0;
            check(end && c.i("_fclose", {from}) == 0 && closed == 1 && !c.missing, "funopen reads and seeks with the game's own functions, and closes once");
            data.clear();
            const uint32_t to = c.u("_funopen", {77, 0, write, 0, close});
            check(to && c.i("_fputs", {c.text("kept"), to}) >= 0 && c.i("_fclose", {to}) == 0 && data == "kept" && closed == 2 && c.u("_funopen", {77, 0, 0, 0, close}) == 0 && !c.missing, "funopen writes with the game's own functions");
        }
        const uint32_t q = c.mem(4);
        std::vector<uint32_t> a;
        Libc::push(a, 1.7e308); Libc::push(a, 1e308); a.push_back(q);
        const uint64_t r = c.call("_remquo", a);
        double rem; std::memcpy(&rem, &r, 8);
        check(rem == std::remainder(1.7e308, 1e308) && m.read<int32_t>(q) == 2 && !c.missing, "remquo of the largest numbers");

        // A recording that is played back has its own time. Here that is ten days from now: ids never go back in time,
        // and this process has made some already.
        char folder[] = "/tmp/hvm-uuid-XXXXXX";
        if (!mkdtemp(folder)) throw std::runtime_error("mkdtemp for the replay test failed");
        const std::string recording = std::string(folder) + "/session.hvmrec";
        const int64_t then = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::system_clock::now().time_since_epoch()).count() + 864'000'000'000'000LL;
        std::ofstream(recording) << "HVMREC 1 seed=1 wall=" << then << " app=Test.app\n";
        int64_t ticks = 0;
        {
            Session replay;
            replay.startReplay(recording);
            const uint32_t id = c.mem(16);
            c.u("_uuid_generate_time", {id});
            const auto big = [&](uint32_t at, uint32_t n) { uint64_t v = 0; for (uint32_t k = 0; k < n; ++k) v = v << 8 | m.read<uint8_t>(id + at + k); return v; };
            ticks = int64_t((big(6, 2) & 0xFFF) << 48 | big(4, 2) << 32 | big(0, 4)) - 0x01B21DD213814000ll;
        }
        std::filesystem::remove_all(folder);
        check(std::llabs(ticks - then / 100) < 100'000'000 && !c.missing, "uuid_generate_time tells the session's time");
        c.missing = false;
    }
}
