// The heap of Java objects by itself: small objects, and several threads at once. Built with -fsanitize=thread it also
// shows a race (see docs/ANDROID_ENGINE_PLAN.md).
#include "runtime/android/dex/Interpreter.hpp"

#include <array>
#include <atomic>
#include <iostream>
#include <thread>

using namespace Hydrogen::Runtime::Android::Dex;
namespace {

int failures = 0;
void test(const char* name, bool passed) {
    std::cout << (passed ? "ok " : "FAIL ") << name << '\n';
    failures += !passed;
}

int objectsThatFit(size_t bytes, int atMost, const char16_t* type, int32_t length) {
    Arena heap(bytes);
    int made = 0;
    try {
        for (; made < atMost; ++made) length < 0 ? heap.object(type) : heap.array(type, length);
    } catch (const JavaException&) {}
    return made;
}

void threads(const File& file) {
    Arena heap;
    auto memory = std::make_shared<std::array<std::atomic<uint64_t>, 64>>();
    const auto backing = std::make_shared<ArrayBacking>(ArrayBacking{
        [memory](uint32_t i) { return Value{ValueKind::Word, (*memory)[i].load()}; },
        [memory](uint32_t i, Value value) { (*memory)[i] = value.bits; }});
    const auto array = heap.array(u"[I", 64), counter = heap.object(u"Ltest/Counter;");
    heap.setElement(array, 63, {ValueKind::Word, 99});
    std::atomic<uint32_t> shared{counter};
    std::atomic<bool> right{true};
    int guarded = 0;
    std::array<std::thread, 4> all;
    for (int k = 0; k < 4; ++k) all[size_t(k)] = std::thread([&, k] {
        for (int i = 0; i < 3000; ++i) {
            const std::u16string letter(1, char16_t('a' + i % 20));
            const auto text = heap.intern(u"text " + letter);
            const auto object = heap.object(u"Ltest/" + letter + u";");
            heap.setField(object, 1, 4, uint64_t(i));
            shared = object;
            const auto other = shared.load();
            if (heap.field(object, 1) != uint64_t(i) || heap.field(object, 0) || heap.intern(u"text " + letter) != text ||
                heap.typeOf(other).size() < 8 || !file.findClass(u"Ltest/Objects;")) right = false;
            for (uint64_t was = heap.field(counter, 2); !heap.swapField(counter, 2, 3, was, was + 1); was = heap.field(counter, 2)) {}
            heap.setElement(array, k, {ValueKind::Word, uint64_t(i)});
            if (heap.element(array, k).bits != uint64_t(i)) right = false;   // each thread has its own place
            if (k == 0 && i == 1500) heap.bindArray(array, backing, true);
            heap.enter(array);
            ++guarded;
            heap.leave(array);
        }
    });
    for (auto& one : all) one.join();
    test("objects, strings and fields are right when four threads use them", right);
    test("no swap of a field is lost", heap.field(counter, 2) == 12000);
    test("a lock lets one thread in", guarded == 12000);
    bool moved = (*memory)[63].load() == 99;
    for (size_t k = 0; k < 4; ++k) moved &= (*memory)[k].load() == 2999;
    test("an array that moves to the game's memory loses nothing that is written meanwhile", moved);
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;
    constexpr size_t kMB = 1024 * 1024;
    test("a million objects fit in 128 MB", objectsThatFit(128 * kMB, 1'000'000, u"Ltest/Small;", -1) == 1'000'000);
    test("100 MB of bytes fit in 128 MB", objectsThatFit(128 * kMB, 100, u"[B", kMB) == 100);
    test("the limit still holds", objectsThatFit(kMB, 1'000'000, u"Ltest/Small;", -1) < 50'000);
    {
        Arena full(64 * 1024);
        bool told = false;
        try { for (;;) full.object(u"Ltest/Small;"); } catch (const JavaException& e) { told = full.object(e.type) != 0; }
        test("a full heap still has room for the error that says so", told);
    }
    threads(File::read(std::string(argv[1]) + "/objects.dex"));
    std::cout << "done: heap of Java objects\n";
    return failures != 0;
}
