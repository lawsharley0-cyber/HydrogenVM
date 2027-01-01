// The slow work of java.math.BigInteger (boot/java/java/math/BigInt.java), for which Android asks OpenSSL: whole numbers
// without a sign, the lowest 32 bits first.
#include "runtime/android/JavaExtras.hpp"
#include "runtime/android/Jni.hpp"
#include "runtime/android/dex/Machine.hpp"
#include <bit>

namespace Hydrogen::Runtime::Android {
namespace {

using Big = std::vector<uint32_t>;

Big trimmed(Big a) {
    while (!a.empty() && !a.back()) a.pop_back();
    return a;
}

bool below(const Big& a, const Big& b) {
    if (a.size() != b.size()) return a.size() < b.size();
    for (size_t i = a.size(); i-- > 0;) if (a[i] != b[i]) return a[i] < b[i];
    return false;
}

Big product(const Big& a, const Big& b) {
    Big out(a.size() + b.size());
    for (size_t i = 0; i < a.size(); ++i) {
        uint64_t carry = 0;
        for (size_t k = 0; k < b.size(); ++k) {
            carry += uint64_t(a[i]) * b[k] + out[i + k];
            out[i + k] = uint32_t(carry);
            carry >>= 32;
        }
        out[i + b.size()] = uint32_t(carry);
    }
    return trimmed(std::move(out));
}

// a becomes what is left; the answer is how often. Knuth's algorithm D. b is not 0, and has no zeros at the top.
Big divide(Big& a, const Big& b) {
    if (below(a, b)) return {};
    Big q(a.size() - b.size() + 1);
    if (b.size() == 1) {
        uint64_t rest = 0;
        for (size_t i = a.size(); i-- > 0;) {
            rest = rest << 32 | a[i];
            q[i] = uint32_t(rest / b[0]);
            rest %= b[0];
        }
        a = trimmed({uint32_t(rest)});
        return trimmed(std::move(q));
    }
    const int shift = std::countl_zero(b.back());
    const auto shifted = [shift](const Big& from, size_t size) {
        Big out(size);
        for (size_t i = 0; i < size; ++i) out[i] = uint32_t((uint64_t(i < from.size() ? from[i] : 0) << 32 | (i ? from[i - 1] : 0)) >> (32 - shift));
        return out;
    };
    const Big v = shifted(b, b.size());
    Big u = shifted(a, a.size() + 1);
    const size_t n = v.size();
    for (size_t j = q.size(); j-- > 0;) {
        const uint64_t top = uint64_t(u[j + n]) << 32 | u[j + n - 1];
        uint64_t guess = top / v[n - 1], rest = top % v[n - 1];
        while (guess >> 32 || guess * v[n - 2] > (rest << 32 | u[j + n - 2])) {
            --guess;
            rest += v[n - 1];
            if (rest >> 32) break;
        }
        int64_t borrow = 0;
        uint64_t carry = 0;
        for (size_t i = 0; i < n; ++i) {
            carry += guess * v[i];
            borrow += int64_t(u[i + j]) - int64_t(uint32_t(carry));
            u[i + j] = uint32_t(borrow);
            borrow >>= 32;
            carry >>= 32;
        }
        borrow += int64_t(u[j + n]) - int64_t(carry);
        u[j + n] = uint32_t(borrow);
        if (borrow < 0) {   // one too many
            --guess;
            uint64_t back = 0;
            for (size_t i = 0; i < n; ++i) {
                back += uint64_t(u[i + j]) + v[i];
                u[i + j] = uint32_t(back);
                back >>= 32;
            }
            u[j + n] += uint32_t(back);
        }
        q[j] = uint32_t(guess);
    }
    u.push_back(0);
    Big left(n);
    for (size_t i = 0; i < n; ++i) left[i] = uint32_t((uint64_t(u[i + 1]) << 32 | u[i]) >> shift);
    a = trimmed(std::move(left));
    return trimmed(std::move(q));
}

Big power(Big base, const Big& exponent, const Big& modulus) {
    Big result{1};
    divide(result, modulus);
    for (size_t i = exponent.size() * 32; i-- > 0;) {
        result = product(result, result);
        divide(result, modulus);
        if (exponent[i / 32] >> (i % 32) & 1) {
            result = product(result, base);
            divide(result, modulus);
        }
    }
    return result;
}

std::string text(Big a, uint32_t base) {
    if (a.empty()) return "0";
    const uint32_t step = base == 10 ? 1'000'000'000 : 1u << 28;
    const int digits = base == 10 ? 9 : 7;
    std::string out;
    while (!a.empty()) {
        uint64_t rest = 0;
        for (size_t i = a.size(); i-- > 0;) {
            rest = rest << 32 | a[i];
            a[i] = uint32_t(rest / step);
            rest %= step;
        }
        a = trimmed(std::move(a));
        for (int i = 0; i < digits && (rest || !a.empty()); ++i, rest /= base) out += "0123456789abcdef"[rest % base];
    }
    return {out.rbegin(), out.rend()};
}

Big read(const std::string& digits, uint32_t base) {
    Big out;
    for (const char c : digits) {
        uint64_t carry = uint64_t(c <= '9' ? c - '0' : (c | 32) - 'a' + 10);
        for (auto& word : out) {
            carry += uint64_t(word) * base;
            word = uint32_t(carry);
            carry >>= 32;
        }
        if (carry) out.push_back(uint32_t(carry));
    }
    return out;
}

Big numbers(Jni& j, JValue array) {
    std::lock_guard<std::recursive_mutex> lock(j.mu);
    const JObject* o = j.get(jobject(array));
    if (!o) throw Dex::JavaException{u"Ljava/lang/NullPointerException;"};
    Big out(o->data.size() / 4);
    if (!out.empty()) std::memcpy(out.data(), o->data.data(), out.size() * 4);
    return trimmed(std::move(out));
}

JValue made(Jni& j, const Big& a) {
    const jobject array = j.newArray('I', uint32_t(a.size()));
    std::lock_guard<std::recursive_mutex> lock(j.mu);
    if (!a.empty()) std::memcpy(j.get(array)->data.data(), a.data(), a.size() * 4);
    return array;
}

Big divisor(Jni& j, JValue array) {
    Big by = numbers(j, array);
    if (by.empty()) throw Dex::JavaException{u"Ljava/lang/ArithmeticException;"};
    return by;
}

} // namespace

void registerBigNumbers(Jni& j) {
    const std::string cls = "java/math/BigInt";
    j.method(cls, "multiply", "([I[I)[I", [](Jni& j, Ctx&, jobject, const auto& a) { return made(j, product(numbers(j, a[0]), numbers(j, a[1]))); });
    j.method(cls, "divide", "([I[IZ)[I", [](Jni& j, Ctx&, jobject, const auto& a) {
        Big from = numbers(j, a[0]);
        const Big times = divide(from, divisor(j, a[1]));
        return made(j, a[2] & 1 ? from : times);
    });
    j.method(cls, "power", "([I[I[I)[I", [](Jni& j, Ctx&, jobject, const auto& a) { return made(j, power(numbers(j, a[0]), numbers(j, a[1]), divisor(j, a[2]))); });
    j.method(cls, "text", "([II)Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto& a) { return JValue(j.newString(text(numbers(j, a[0]), uint32_t(a[1])))); });
    j.method(cls, "read", "(Ljava/lang/String;I)[I", [](Jni& j, Ctx&, jobject, const auto& a) { return made(j, read(j.string(jobject(a[0])), uint32_t(a[1]))); });
}

} // namespace Hydrogen::Runtime::Android
