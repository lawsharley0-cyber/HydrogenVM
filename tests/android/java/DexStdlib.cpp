// Host DEX verification of CoreLang formatting/Throwable,
// CoreRandom SecureRandom, and Machine reflection mirrors/instantiation per Java SE spec.
#include "runtime/android/dex/CoreLang.hpp"
#include "runtime/android/dex/CoreRandom.hpp"
#include "runtime/android/dex/Machine.hpp"

#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <vector>

using namespace Hydrogen::Runtime::Android::Dex;
namespace {

int failures = 0;
void check(const char* test, bool passed) {
    std::cout << (passed ? "ok " : "FAIL ") << test << '\n';
    failures += !passed;
}

Value word(int32_t v) { return {ValueKind::Word, uint32_t(v)}; }
Value wide(int64_t v) { return {ValueKind::Wide, uint64_t(v)}; }
Value ref(uint32_t id) { return {ValueKind::Reference, id}; }

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    const std::filesystem::path fixtures = argv[1];
    auto loadFile = [&](const std::string& name) {
        const auto filename = name == "classes.dex" ? "linkage-base.dex" : "linkage-child.dex";
        std::ifstream input(fixtures / filename, std::ios::binary);
        if (!input) throw FormatError("missing fixture " + std::string(filename));
        return std::vector<uint8_t>{std::istreambuf_iterator<char>(input), {}};
    };
    const auto classes = std::make_shared<ClassPath>(
        std::vector<std::string>{"classes.dex", "classes2.dex"}, loadFile);

    CoreLang lang;
    CoreRandom random;
    Machine* vmPtr = nullptr;
    Machine::Host host;
    host.hasClass = [](std::u16string_view type) {
        return CoreLang::hasClass(type) || CoreRandom::hasClass(type);
    };
    host.call = [&](std::u16string_view type, std::u16string_view name, std::u16string_view sig,
                    bool isStatic, bool isNative, std::span<const Value> args) -> std::optional<Value> {
        if (isNative) return {};
        if (auto v = lang.invoke(vmPtr->heap(), type, name, sig, isStatic, args)) return v;
        return random.invoke(vmPtr->heap(), type, name, sig, isStatic, args);
    };
    Machine vm(classes, {}, host);
    vmPtr = &vm;
    auto& heap = vm.heap();

    // 1. String.format and Throwable.toString/printStackTrace.
    bool langOk = true;
    const uint32_t fmtArgs = heap.array(u"[Ljava/lang/Object;", 3);
    const auto box42 = lang.invoke(heap, u"Ljava/lang/Integer;", u"valueOf", u"(I)Ljava/lang/Integer;", true, std::array{word(42)});
    const auto boxPi = lang.invoke(heap, u"Ljava/lang/Double;", u"valueOf", u"(D)Ljava/lang/Double;", true,
                                   std::array{Value{ValueKind::Wide, std::bit_cast<uint64_t>(3.14159)}});
    heap.setElement(fmtArgs, 0, ref(heap.newString(u"hero")));
    heap.setElement(fmtArgs, 1, *box42);
    heap.setElement(fmtArgs, 2, *boxPi);
    const auto formatted = lang.invoke(
        heap, u"Ljava/lang/String;", u"format", u"(Ljava/lang/String;[Ljava/lang/Object;)Ljava/lang/String;", true,
        std::array{ref(heap.newString(u"%s:%04x:%.2f%% %2$d")), ref(fmtArgs)});
    langOk &= formatted && heap.string(uint32_t(formatted->bits)) == u"hero:002a:3.14% 42";
    const uint32_t ex = heap.object(u"Ljava/lang/IllegalArgumentException;");
    lang.invoke(heap, u"Ljava/lang/IllegalArgumentException;", u"<init>", u"(Ljava/lang/String;)V", false,
                std::array{ref(ex), ref(heap.newString(u"bad"))});
    const auto exStr = lang.invoke(heap, u"Ljava/lang/Throwable;", u"toString", u"()Ljava/lang/String;", false, std::array{ref(ex)});
    langOk &= exStr && heap.string(uint32_t(exStr->bits)) == u"java.lang.IllegalArgumentException: bad";
    const auto pst = lang.invoke(heap, u"Ljava/lang/Throwable;", u"printStackTrace", u"(Ljava/io/PrintWriter;)V",
                                 false, std::array{ref(ex), ref(0)});
    langOk &= pst.has_value();
    check("String.format and Throwable.toString/printStackTrace match Java SE", langOk);

    // 2. java.security.SecureRandom inherits OpenJDK java.util.Random seeded sequence.
    // OpenJDK Random(0).nextInt(100) == 60 (independently derived from Java SE 48-bit LCG).
    bool randOk = true;
    const uint32_t sr = heap.object(u"Ljava/security/SecureRandom;");
    random.invoke(heap, u"Ljava/security/SecureRandom;", u"<init>", u"()V", false, std::array{ref(sr)});
    random.invoke(heap, u"Ljava/util/Random;", u"setSeed", u"(J)V", false, std::array{ref(sr), wide(0)});
    const auto r0 = random.invoke(heap, u"Ljava/util/Random;", u"nextInt", u"(I)I", false, std::array{ref(sr), word(100)});
    randOk &= r0 && int32_t(r0->bits) == 60;
    check("SecureRandom delegates to java.util.Random LCG", randOk);

    // 3. Machine reflection mirrors, classInfo, assignability, and instantiate.
    bool reflOk = true;
    const uint32_t mChild = vm.classMirror(u"Ltest/Child;");
    const uint32_t mChild2 = vm.classMirror(u"Ltest/Child;");
    reflOk &= mChild != 0 && mChild == mChild2;
    reflOk &= vm.classMirrorType(mChild) == std::optional<std::u16string>(u"Ltest/Child;");
    const auto ci = vm.classInfo(u"Ltest/Child;");
    reflOk &= ci.defined && ci.superName == u"Ltest/Base;" && (ci.flags & 1u) != 0;
    reflOk &= vm.isAssignable(u"Ltest/Child;", u"Ltest/Base;") && !vm.isAssignable(u"Ltest/Base;", u"Ltest/Child;");
    const auto inst = vm.instantiate(u"Ltest/Child;", u"()V", {});
    const auto* instVal = std::get_if<Value>(&inst);
    reflOk &= instVal && instVal->kind == ValueKind::Reference && instVal->bits != 0 &&
              heap.typeOf(uint32_t(instVal->bits)) == u"Ltest/Child;";
    if (instVal && instVal->bits) {
        const auto hc = vm.callInstance(u"Ltest/Child;", u"hashCode", u"()I", std::array{*instVal}, false);
        const auto* hcv = std::get_if<Value>(&hc);
        reflOk &= hcv && int32_t(hcv->bits) == 71;
    }
    check("Machine classMirror, classInfo, isAssignable, and instantiate work on DEX classes", reflOk);

    const auto last = lang.invoke(heap, u"Ljava/lang/String;", u"lastIndexOf", u"(Ljava/lang/String;)I", false,
                                  std::array{ref(heap.newString(u"a/b/c.png")), ref(heap.newString(u"/"))});
    check("String.lastIndexOf finds a text", last && int32_t(last->bits) == 3);

    std::cout << "done: DexStdlib (" << failures << " failures)\n";
    return failures ? 1 : 0;
}
