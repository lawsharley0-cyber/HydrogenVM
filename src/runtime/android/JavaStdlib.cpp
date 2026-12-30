// HydrogenVM — Standard Java library classes (java.util.concurrent, java.io readers/writers/data,
// java.util.zip, java.util date/locale/tokenizer/bitset, java.text, java.net) for JNI and DEX activities.
#include "runtime/android/Jni.hpp"
#include "runtime/android/dex/GuestScheduler.hpp"
#include "runtime/android/dex/JniBridge.hpp"
#include "runtime/Rest.hpp"
#include <array>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <zlib.h>

namespace Hydrogen::Runtime::Android {
namespace {

std::string str(Jni& j, JValue v) { return j.string(jobject(v)); }

jobject singleton(Jni& j, const std::string& cls) {
    const std::string key = "hvm.singleton." + cls;
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (auto it = j.staticFields.find(key); it != j.staticFields.end()) return jobject(it->second);
    const jobject h = j.newObject(cls);
    if (JObject* o = j.get(h)) o->permanent = true;
    j.staticFields[key] = h;
    return h;
}

std::string objectClass(Jni& j, jobject h) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (JObject* o = j.get(h)) return o->cls;
    return {};
}

// Helper to read all remaining bytes from any Java InputStream via JNI/DEX dispatch.
std::vector<uint8_t> readAllFromInputStream(Jni& j, Ctx& x, jobject stream) {
    std::vector<uint8_t> out;
    if (!stream) return out;
    const jobject chunk = j.newArray('B', 4096);
    const uint32_t mid = j.methodId("java/io/InputStream", "read", "([BII)I", false);
    for (int guard = 0; guard < 16384; ++guard) {
        const int32_t n = int32_t(j.invoke(x, mid, stream, {chunk, 0, 4096}));
        if (n <= 0) break;
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* arr = j.get(chunk)) {
            const size_t avail = std::min<size_t>(size_t(n), arr->data.size());
            out.insert(out.end(), arr->data.begin(), arr->data.begin() + avail);
        }
    }
    return out;
}

int32_t readByteFromInputStream(Jni& j, Ctx& x, jobject stream) {
    if (!stream) return -1;
    const uint32_t mid = j.methodId("java/io/InputStream", "read", "()I", false);
    return int32_t(j.invoke(x, mid, stream, {}));
}

void writeBytesToOutputStream(Jni& j, Ctx& x, jobject stream, const uint8_t* data, size_t len) {
    if (!stream || !len) return;
    const jobject arr = j.newArray('B', uint32_t(len));
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(arr)) std::memcpy(o->data.data(), data, len);
    }
    const uint32_t mid = j.methodId("java/io/OutputStream", "write", "([BII)V", false);
    j.invoke(x, mid, stream, {arr, 0, uint32_t(len)});
}

struct ReaderState {
    std::string text;
    size_t pos = 0;
};

struct WriterState {
    std::string buf;
    jobject wrapped = 0; // Optional OutputStream to flush to
};

struct InflaterState {
    z_stream zs{};
    bool initialized = false;
    bool finished = false;
    std::vector<uint8_t> input;
    ~InflaterState() {
        if (initialized) inflateEnd(&zs);
    }
};

struct DeflaterState {
    int level = Z_DEFAULT_COMPRESSION;
    bool ended = false;
};

struct ZipOutState {
    jobject outStream = 0;
    bool gzip = false;
    std::vector<uint8_t> raw;
    bool closed = false;
};

struct ZipInState {
    std::vector<uint8_t> data;
    size_t pos = 0;
};

struct TokenizerState {
    std::string text;
    std::string delim;
    size_t pos = 0;
};

std::vector<uint8_t> decompressZlib(const std::vector<uint8_t>& in, int windowBits) {
    std::vector<uint8_t> out;
    if (in.empty()) return out;
    z_stream zs{};
    if (inflateInit2(&zs, windowBits) != Z_OK) return out;
    zs.next_in = const_cast<Bytef*>(in.data());
    zs.avail_in = uInt(in.size());
    uint8_t tmp[4096];
    int rc = Z_OK;
    while (rc == Z_OK) {
        zs.next_out = tmp;
        zs.avail_out = sizeof(tmp);
        rc = inflate(&zs, Z_NO_FLUSH);
        const size_t have = sizeof(tmp) - zs.avail_out;
        if (have) out.insert(out.end(), tmp, tmp + have);
        if (rc == Z_STREAM_END) break;
    }
    inflateEnd(&zs);
    return out;
}

std::vector<uint8_t> compressZlib(const std::vector<uint8_t>& in, int windowBits, int level) {
    std::vector<uint8_t> out;
    z_stream zs{};
    if (deflateInit2(&zs, level, Z_DEFLATED, windowBits, 8, Z_DEFAULT_STRATEGY) != Z_OK) return out;
    zs.next_in = const_cast<Bytef*>(in.data());
    zs.avail_in = uInt(in.size());
    uint8_t tmp[4096];
    int rc = Z_OK;
    while (rc != Z_STREAM_END) {
        zs.next_out = tmp;
        zs.avail_out = sizeof(tmp);
        rc = deflate(&zs, Z_FINISH);
        const size_t have = sizeof(tmp) - zs.avail_out;
        if (have) out.insert(out.end(), tmp, tmp + have);
        if (rc != Z_OK && rc != Z_STREAM_END) break;
    }
    deflateEnd(&zs);
    return out;
}

void scheduleRunnable(Jni& j, Ctx& x, jobject target) {
    if (!target) return;
    Process* proc = &x.proc;
    Dex::guestScheduler(*proc)([proc, target] {
        try {
            auto& jniEnv = jni(*proc);
            Ctx wx{*proc, proc->currentThread().cpu, proc->mem()};
            const std::string rcls = objectClass(jniEnv, target);
            JValue ignored = 0;
            if (!rcls.empty()) {
                Dex::invokeFromJni(jniEnv, wx, {rcls, "run", "()V", false}, target, {}, rcls, false, ignored);
            }
        } catch (...) {}
    });
}

} // namespace

void registerJavaStdlib(Jni& j) {
    // Superclass links
    j.superclasses["java/util/concurrent/ThreadPoolExecutor"] = "java/util/concurrent/AbstractExecutorService";
    j.superclasses["java/util/concurrent/LinkedBlockingQueue"] = "java/lang/Object";
    j.superclasses["java/util/concurrent/SynchronousQueue"] = "java/lang/Object";
    j.superclasses["java/io/BufferedReader"] = "java/io/Reader";
    j.superclasses["java/io/FilterReader"] = "java/io/Reader";
    j.superclasses["java/io/PushbackReader"] = "java/io/FilterReader";
    j.superclasses["java/io/LineNumberReader"] = "java/io/BufferedReader";
    j.superclasses["java/io/PipedReader"] = "java/io/Reader";
    j.superclasses["java/io/CharArrayReader"] = "java/io/Reader";
    j.superclasses["java/io/FileReader"] = "java/io/InputStreamReader";
    j.superclasses["java/io/FilterWriter"] = "java/io/Writer";
    j.superclasses["java/io/PipedWriter"] = "java/io/Writer";
    j.superclasses["java/io/CharArrayWriter"] = "java/io/Writer";
    j.superclasses["java/io/FileWriter"] = "java/io/OutputStreamWriter";
    j.superclasses["java/io/PrintWriter"] = "java/io/Writer";
    j.superclasses["java/io/PipedInputStream"] = "java/io/InputStream";
    j.superclasses["java/io/PipedOutputStream"] = "java/io/OutputStream";
    j.superclasses["java/io/SequenceInputStream"] = "java/io/InputStream";
    j.superclasses["java/io/PushbackInputStream"] = "java/io/FilterInputStream";
    j.superclasses["java/io/ObjectInputStream"] = "java/io/InputStream";
    j.superclasses["java/io/ObjectOutputStream"] = "java/io/OutputStream";
    j.superclasses["java/io/RandomAccessFile"] = "java/lang/Object";
    j.superclasses["java/io/StreamTokenizer"] = "java/lang/Object";
    j.superclasses["java/io/Externalizable"] = "java/io/Serializable";
    j.superclasses["java/io/ObjectInput"] = "java/io/DataInput";
    j.superclasses["java/io/ObjectOutput"] = "java/io/DataOutput";
    j.superclasses["java/io/Flushable"] = "java/lang/Object";
    j.superclasses["java/io/Closeable"] = "java/lang/AutoCloseable";
    j.superclasses["java/lang/AutoCloseable"] = "java/lang/Object";
    j.superclasses["java/io/FileFilter"] = "java/lang/Object";
    j.superclasses["java/io/FilenameFilter"] = "java/lang/Object";
    j.method("java/io/FilterReader", "<init>", "(Ljava/io/Reader;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* dst = j.get(self)) {
            if (JObject* src = j.get(jobject(a[0]))) dst->host = src->host;
            dst->fields["in"] = a[0];
        }
        return JValue(0);
    });
    j.method("java/io/FilterWriter", "<init>", "(Ljava/io/Writer;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* dst = j.get(self)) {
            if (JObject* src = j.get(jobject(a[0]))) dst->host = src->host;
            dst->fields["out"] = a[0];
        }
        return JValue(0);
    });
    j.superclasses["java/io/InputStreamReader"] = "java/io/Reader";
    j.superclasses["java/io/StringReader"] = "java/io/Reader";
    j.superclasses["java/io/BufferedWriter"] = "java/io/Writer";
    j.superclasses["java/io/OutputStreamWriter"] = "java/io/Writer";
    j.superclasses["java/io/StringWriter"] = "java/io/Writer";
    j.superclasses["java/io/PrintWriter"] = "java/io/Writer";
    j.superclasses["java/io/PrintStream"] = "java/io/OutputStream";
    j.superclasses["java/io/DataInputStream"] = "java/io/InputStream";
    j.superclasses["java/io/DataOutputStream"] = "java/io/OutputStream";
    j.superclasses["java/util/zip/InflaterInputStream"] = "java/io/InputStream";
    j.superclasses["java/util/zip/GZIPInputStream"] = "java/util/zip/InflaterInputStream";
    j.superclasses["java/util/zip/DeflaterOutputStream"] = "java/io/OutputStream";
    j.superclasses["java/util/zip/GZIPOutputStream"] = "java/util/zip/DeflaterOutputStream";
    j.superclasses["java/text/DecimalFormat"] = "java/text/NumberFormat";
    j.superclasses["java/text/NumberFormat"] = "java/text/Format";
    j.superclasses["java/text/SimpleDateFormat"] = "java/text/DateFormat";
    j.superclasses["java/text/DateFormat"] = "java/text/Format";
    j.superclasses["java/text/MessageFormat"] = "java/text/Format";
    j.superclasses["java/net/HttpURLConnection"] = "java/net/URLConnection";

    // java.util.concurrent.TimeUnit
    const std::string kTU = "java/util/concurrent/TimeUnit";
    const std::pair<const char*, uint64_t> kUnits[] = {
        {"NANOSECONDS", 1ULL},
        {"MICROSECONDS", 1000ULL},
        {"MILLISECONDS", 1000000ULL},
        {"SECONDS", 1000000000ULL},
        {"MINUTES", 60ULL * 1000000000ULL},
        {"HOURS", 3600ULL * 1000000000ULL},
        {"DAYS", 86400ULL * 1000000000ULL},
    };
    {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        for (const auto& [name, nanos] : kUnits) {
            const jobject u = j.newObject(kTU);
            if (JObject* o = j.get(u)) {
                o->permanent = true;
                o->fields["hvm.nanos"] = nanos;
            }
            j.staticFields[kTU + "." + name] = u;
        }
    }
    auto unitNanos = [](Jni& j, jobject u) -> uint64_t {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(u)) {
            if (auto it = o->fields.find("hvm.nanos"); it != o->fields.end() && it->second) return it->second;
        }
        return 1ULL;
    };
    j.method(kTU, "toNanos", "(J)J", [unitNanos](Jni& j, Ctx&, jobject self, const auto& a) {
        return JValue(uint64_t(int64_t(a[0]) * int64_t(unitNanos(j, self))));
    });
    j.method(kTU, "toMillis", "(J)J", [unitNanos](Jni& j, Ctx&, jobject self, const auto& a) {
        const int64_t ns = int64_t(a[0]) * int64_t(unitNanos(j, self));
        return JValue(uint64_t(ns / 1000000LL));
    });
    j.method(kTU, "convert", "(JLjava/util/concurrent/TimeUnit;)J", [unitNanos](Jni& j, Ctx&, jobject self, const auto& a) {
        const uint64_t src = unitNanos(j, jobject(a[1]));
        const uint64_t dst = unitNanos(j, self);
        if (src >= dst) return JValue(uint64_t(int64_t(a[0]) * int64_t(src / dst)));
        return JValue(uint64_t(int64_t(a[0]) / int64_t(dst / src)));
    });

    // Queues & ThreadPoolExecutor
    {
        const std::string kLBQ = "java/util/concurrent/LinkedBlockingQueue";
        auto queueOf = [](Jni& j, jobject self) -> std::shared_ptr<std::deque<uint64_t>> {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o) return nullptr;
            if (!o->host.has_value()) o->host = std::make_shared<std::deque<uint64_t>>();
            auto* q = std::any_cast<std::shared_ptr<std::deque<uint64_t>>>(&o->host);
            return q ? *q : nullptr;
        };
        j.method(kLBQ, "<init>", "()V", [queueOf](Jni& j, Ctx&, jobject self, const auto&) { queueOf(j, self); return JValue(0); });
        j.method(kLBQ, "<init>", "(I)V", [queueOf](Jni& j, Ctx&, jobject self, const auto&) { queueOf(j, self); return JValue(0); });
        j.method(kLBQ, "size", "()I", [queueOf](Jni& j, Ctx&, jobject self, const auto&) {
            auto q = queueOf(j, self);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            return JValue(q ? uint32_t(q->size()) : 0u);
        });
        j.method(kLBQ, "isEmpty", "()Z", [queueOf](Jni& j, Ctx&, jobject self, const auto&) {
            auto q = queueOf(j, self);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            return JValue(!q || q->empty() ? 1u : 0u);
        });
        j.method(kLBQ, "clear", "()V", [queueOf](Jni& j, Ctx&, jobject self, const auto&) {
            if (auto q = queueOf(j, self)) { std::lock_guard<std::recursive_mutex> lk(j.mu); q->clear(); }
            return JValue(0);
        });
        for (const char* m : {"add", "offer"}) {
            j.method(kLBQ, m, "(Ljava/lang/Object;)Z", [queueOf](Jni& j, Ctx&, jobject self, const auto& a) {
                if (auto q = queueOf(j, self)) { std::lock_guard<std::recursive_mutex> lk(j.mu); q->push_back(a[0]); return JValue(1); }
                return JValue(0);
            });
        }
        j.method(kLBQ, "put", "(Ljava/lang/Object;)V", [queueOf](Jni& j, Ctx&, jobject self, const auto& a) {
            if (auto q = queueOf(j, self)) { std::lock_guard<std::recursive_mutex> lk(j.mu); q->push_back(a[0]); }
            return JValue(0);
        });
        j.method(kLBQ, "poll", "()Ljava/lang/Object;", [queueOf](Jni& j, Ctx&, jobject self, const auto&) {
            if (auto q = queueOf(j, self)) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (!q->empty()) { const uint64_t v = q->front(); q->pop_front(); return JValue(v); }
            }
            return JValue(0);
        });
        j.method(kLBQ, "peek", "()Ljava/lang/Object;", [queueOf](Jni& j, Ctx&, jobject self, const auto&) {
            if (auto q = queueOf(j, self)) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (!q->empty()) return JValue(q->front());
            }
            return JValue(0);
        });
        j.method(kLBQ, "take", "()Ljava/lang/Object;", [queueOf](Jni& j, Ctx&, jobject self, const auto&) {
            if (auto q = queueOf(j, self)) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (!q->empty()) { const uint64_t v = q->front(); q->pop_front(); return JValue(v); }
            }
            return JValue(0);
        });
        j.method(kLBQ, "drainTo", "(Ljava/util/Collection;I)I", [queueOf](Jni& j, Ctx& x, jobject self, const auto& a) {
            auto q = queueOf(j, self);
            if (!q) return JValue(0);
            const int32_t maxElements = int32_t(a[1]);
            std::vector<uint64_t> drained;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                while (!q->empty() && int32_t(drained.size()) < maxElements) {
                    drained.push_back(q->front());
                    q->pop_front();
                }
            }
            const jobject col = jobject(a[0]);
            if (col && !drained.empty()) {
                const uint32_t addMid = j.methodId("java/util/Collection", "add", "(Ljava/lang/Object;)Z", false);
                for (uint64_t v : drained) j.invoke(x, addMid, col, {v});
            }
            return JValue(uint32_t(drained.size()));
        });
        j.method(kLBQ, "drainTo", "(Ljava/util/Collection;)I", [queueOf](Jni& j, Ctx& x, jobject self, const auto& a) {
            auto q = queueOf(j, self);
            if (!q) return JValue(0);
            std::vector<uint64_t> drained;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                while (!q->empty()) { drained.push_back(q->front()); q->pop_front(); }
            }
            const jobject col = jobject(a[0]);
            if (col && !drained.empty()) {
                const uint32_t addMid = j.methodId("java/util/Collection", "add", "(Ljava/lang/Object;)Z", false);
                for (uint64_t v : drained) j.invoke(x, addMid, col, {v});
            }
            return JValue(uint32_t(drained.size()));
        });
    }
    j.method("java/util/concurrent/SynchronousQueue", "<init>", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });

    // java.util.concurrent.atomic.AtomicReference
    {
        const std::string kAR = "java/util/concurrent/atomic/AtomicReference";
        j.superclasses[kAR] = "java/lang/Object";
        j.method(kAR, "<init>", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields["value"] = 0;
            return JValue(0);
        });
        j.method(kAR, "<init>", "(Ljava/lang/Object;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields["value"] = a[0];
            return JValue(0);
        });
        j.method(kAR, "get", "()Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return JValue(o ? o->fields["value"] : 0);
        });
        for (const char* m : {"set", "lazySet"}) {
            j.method(kAR, m, "(Ljava/lang/Object;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self)) o->fields["value"] = a[0];
                return JValue(0);
            });
        }
        j.method(kAR, "getAndSet", "(Ljava/lang/Object;)Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o) return JValue(0);
            const uint64_t prev = o->fields["value"];
            o->fields["value"] = a[0];
            return JValue(prev);
        });
        for (const char* m : {"compareAndSet", "weakCompareAndSet"}) {
            j.method(kAR, m, "(Ljava/lang/Object;Ljava/lang/Object;)Z", [](Jni& j, Ctx&, jobject self, const auto& a) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                JObject* o = j.get(self);
                if (!o || o->fields["value"] != a[0]) return JValue(0);
                o->fields["value"] = a[1];
                return JValue(1);
            });
        }
    }

    // Class.getClassLoader, Thread default uncaught exception handler, File permission checks
    auto defaultClassLoader = [](Jni& j) -> jobject {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        auto& cl = j.staticFields["hvm.classLoader"];
        if (!cl) {
            cl = j.newObject("java/lang/ClassLoader");
            if (JObject* o = j.get(jobject(cl))) o->permanent = true;
        }
        return jobject(cl);
    };
    j.method("java/lang/Class", "getClassLoader", "()Ljava/lang/ClassLoader;", [defaultClassLoader](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(defaultClassLoader(j));
    });
    j.method("java/lang/Class", "getCanonicalName", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        std::string n = o ? o->cls : "java/lang/Object";
        for (char& c : n) if (c == '/' || c == '$') c = '.';
        return JValue(j.newString(n));
    });
    j.method("java/lang/Class", "toString", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        std::string n = o ? o->cls : "java/lang/Object";
        for (char& c : n) if (c == '/') c = '.';
        return JValue(j.newString("class " + n));
    });
    j.method("java/lang/Class", "getDeclaredClasses", "()[Ljava/lang/Class;", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newArray('L', 0));
    });
    j.method("java/lang/Class", "getEnclosingMethod", "()Ljava/lang/reflect/Method;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/Class", "getEnclosingConstructor", "()Ljava/lang/reflect/Constructor;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/Class", "getEnclosingClass", "()Ljava/lang/Class;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/Class", "getDeclaringClass", "()Ljava/lang/Class;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.superclasses["java/lang/reflect/Type"] = "java/lang/Object";
    j.superclasses["java/lang/reflect/ParameterizedType"] = "java/lang/reflect/Type";
    j.superclasses["java/lang/reflect/WildcardType"] = "java/lang/reflect/Type";
    j.superclasses["java/lang/reflect/TypeVariable"] = "java/lang/reflect/Type";
    j.superclasses["java/lang/reflect/GenericArrayType"] = "java/lang/reflect/Type";
    j.superclasses["java/lang/annotation/Annotation"] = "java/lang/Object";
    j.method("java/lang/reflect/ParameterizedType", "getRawType", "()Ljava/lang/reflect/Type;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o ? o->fields["raw"] : 0);
    });
    j.method("java/lang/reflect/ParameterizedType", "getActualTypeArguments", "()[Ljava/lang/reflect/Type;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o && o->fields["args"] ? o->fields["args"] : j.newArray('L', 0));
    });
    j.method("java/lang/reflect/ParameterizedType", "getOwnerType", "()Ljava/lang/reflect/Type;", [](Jni&, Ctx&, jobject, const auto&) {
        return JValue(0);
    });
    j.method("java/lang/Class", "getGenericSuperclass", "()Ljava/lang/reflect/Type;", [](Jni& j, Ctx& x, jobject self, const auto&) {
        std::string cls;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) cls = o->cls;
        }
        const std::string sig = cls.empty() ? std::string{} : Dex::classGenericSignatureFromJni(x.proc, cls);
        if (!sig.empty()) {
            size_t pos = 0;
            // Skip optional class type parameters <T:...;>
            if (pos < sig.size() && sig[pos] == '<') {
                int depth = 0;
                do {
                    if (sig[pos] == '<') ++depth;
                    else if (sig[pos] == '>') --depth;
                    ++pos;
                } while (pos < sig.size() && depth > 0);
            }
            std::function<jobject(size_t&)> parseType = [&](size_t& p) -> jobject {
                if (p >= sig.size()) return j.classFor("java/lang/Object");
                if (sig[p] == '*' || sig[p] == '+' || sig[p] == '-') {
                    const char w = sig[p++];
                    if (w == '*') return j.classFor("java/lang/Object");
                    return parseType(p);
                }
                if (sig[p] == 'T') {
                    ++p;
                    while (p < sig.size() && sig[p] != ';') ++p;
                    if (p < sig.size()) ++p;
                    return j.classFor("java/lang/Object");
                }
                if (sig[p] == '[') {
                    const size_t start = p;
                    while (p < sig.size() && sig[p] == '[') ++p;
                    if (p < sig.size() && sig[p] == 'L') {
                        const size_t ls = p;
                        while (p < sig.size() && sig[p] != ';' && sig[p] != '<') ++p;
                        std::string arrName = sig.substr(start, p - start) + ";";
                        if (p < sig.size() && sig[p] == '<') {
                            int d = 0;
                            do { if (sig[p] == '<') ++d; else if (sig[p] == '>') --d; ++p; } while (p < sig.size() && d > 0);
                        }
                        if (p < sig.size() && sig[p] == ';') ++p;
                        (void)ls;
                        return j.classFor(arrName);
                    }
                    if (p < sig.size()) ++p;
                    return j.classFor(sig.substr(start, p - start));
                }
                if (sig[p] == 'L') {
                    ++p;
                    const size_t ns = p;
                    while (p < sig.size() && sig[p] != ';' && sig[p] != '<') ++p;
                    const std::string rawName = sig.substr(ns, p - ns);
                    const jobject rawCls = j.classFor(rawName);
                    if (p < sig.size() && sig[p] == '<') {
                        ++p;
                        std::vector<jobject> targs;
                        while (p < sig.size() && sig[p] != '>') targs.push_back(parseType(p));
                        if (p < sig.size() && sig[p] == '>') ++p;
                        while (p < sig.size() && sig[p] != ';') ++p;
                        if (p < sig.size() && sig[p] == ';') ++p;
                        const jobject pt = j.newObject("java/lang/reflect/ParameterizedType");
                        const jobject arr = j.newArray('L', uint32_t(targs.size()));
                        std::lock_guard<std::recursive_mutex> lk(j.mu);
                        if (JObject* ao = j.get(arr)) {
                            ao->cls = "[Ljava/lang/reflect/Type;";
                            ao->refs = std::move(targs);
                        }
                        if (JObject* po = j.get(pt)) {
                            po->fields["raw"] = rawCls;
                            po->fields["args"] = arr;
                        }
                        return pt;
                    }
                    if (p < sig.size() && sig[p] == ';') ++p;
                    return rawCls;
                }
                ++p;
                return j.classFor("java/lang/Object");
            };
            if (pos < sig.size() && sig[pos] == 'L') {
                return JValue(parseType(pos));
            }
        }
        return j.invoke(x, j.methodId("java/lang/Class", "getSuperclass", "()Ljava/lang/Class;", false), self, {});
    });
    j.method("java/lang/Class", "getGenericInterfaces", "()[Ljava/lang/reflect/Type;", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newArray('L', 0));
    });
    j.method("java/lang/Class", "getTypeParameters", "()[Ljava/lang/reflect/TypeVariable;", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newArray('L', 0));
    });
    j.method("java/lang/Thread", "getContextClassLoader", "()Ljava/lang/ClassLoader;", [defaultClassLoader](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self); o && o->fields["hvm.ccl"]) return JValue(o->fields["hvm.ccl"]);
        return JValue(defaultClassLoader(j));
    });
    j.method("java/lang/Thread", "setContextClassLoader", "(Ljava/lang/ClassLoader;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["hvm.ccl"] = a[0];
        return JValue(0);
    });
    {
        const std::string kBI = "java/math/BigInteger";
        j.superclasses[kBI] = "java/lang/Number";
        auto valOf = [](Jni& j, jobject o) -> int64_t {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* obj = j.get(o);
            return obj ? int64_t(obj->fields["value"]) : 0;
        };
        auto makeBI = [](Jni& j, int64_t v) -> jobject {
            const jobject o = j.newObject("java/math/BigInteger");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* obj = j.get(o)) obj->fields["value"] = uint64_t(v);
            return o;
        };
        j.method(kBI, "valueOf", "(J)Ljava/math/BigInteger;", [makeBI](Jni& j, Ctx&, jobject, const auto& a) {
            return JValue(makeBI(j, int64_t(a[0])));
        });
        j.method(kBI, "<init>", "(Ljava/lang/String;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
            const int64_t v = std::strtoll(j.string(jobject(a[0])).c_str(), nullptr, 10);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* obj = j.get(self)) obj->fields["value"] = uint64_t(v);
            return JValue(0);
        });
        j.method(kBI, "intValue", "()I", [valOf](Jni& j, Ctx&, jobject self, const auto&) { return JValue(uint32_t(int32_t(valOf(j, self)))); });
        j.method(kBI, "longValue", "()J", [valOf](Jni& j, Ctx&, jobject self, const auto&) { return JValue(uint64_t(valOf(j, self))); });
        j.method(kBI, "toString", "()Ljava/lang/String;", [valOf](Jni& j, Ctx&, jobject self, const auto&) {
            return JValue(j.newString(std::to_string(valOf(j, self))));
        });
        j.method(kBI, "add", "(Ljava/math/BigInteger;)Ljava/math/BigInteger;", [valOf, makeBI](Jni& j, Ctx&, jobject self, const auto& a) {
            return JValue(makeBI(j, valOf(j, self) + valOf(j, jobject(a[0]))));
        });
        j.method(kBI, "subtract", "(Ljava/math/BigInteger;)Ljava/math/BigInteger;", [valOf, makeBI](Jni& j, Ctx&, jobject self, const auto& a) {
            return JValue(makeBI(j, valOf(j, self) - valOf(j, jobject(a[0]))));
        });
        j.method(kBI, "multiply", "(Ljava/math/BigInteger;)Ljava/math/BigInteger;", [valOf, makeBI](Jni& j, Ctx&, jobject self, const auto& a) {
            return JValue(makeBI(j, valOf(j, self) * valOf(j, jobject(a[0]))));
        });
        j.method(kBI, "divide", "(Ljava/math/BigInteger;)Ljava/math/BigInteger;", [valOf, makeBI](Jni& j, Ctx&, jobject self, const auto& a) {
            const int64_t d = valOf(j, jobject(a[0]));
            return JValue(makeBI(j, d ? valOf(j, self) / d : 0));
        });
        j.method(kBI, "compareTo", "(Ljava/math/BigInteger;)I", [valOf](Jni& j, Ctx&, jobject self, const auto& a) {
            const int64_t x = valOf(j, self), y = valOf(j, jobject(a[0]));
            return JValue(uint32_t(x < y ? -1 : x > y ? 1 : 0));
        });
    }
    j.superclasses["java/lang/reflect/Field"] = "java/lang/Object";
    j.method("java/lang/reflect/Field", "setAccessible", "(Z)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/reflect/Field", "set", "(Ljava/lang/Object;Ljava/lang/Object;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/reflect/Field", "setBoolean", "(Ljava/lang/Object;Z)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/reflect/Field", "setInt", "(Ljava/lang/Object;I)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/reflect/Field", "getBoolean", "(Ljava/lang/Object;)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/reflect/Field", "getInt", "(Ljava/lang/Object;)I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/reflect/Field", "get", "(Ljava/lang/Object;)Ljava/lang/Object;", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        jobject decl = 0, nameObj = 0;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) {
                decl = jobject(o->fields["hvm.declaring"]);
                nameObj = jobject(o->fields["name"]);
            }
        }
        const std::string fname = nameObj ? j.string(nameObj) : "";
        if (fname == "theUnsafe") return JValue(j.newObject("sun/misc/Unsafe"));
        if (decl && !fname.empty()) {
            std::string cls;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* co = j.get(decl)) cls = co->cls;
            }
            JValue out = 0;
            if (!cls.empty() && Dex::readFieldFromJni(j, x, cls, fname, jobject(a[0]), out)) return out;
        }
        return JValue(0);
    });
    j.method("java/lang/Class", "getDeclaredField", "(Ljava/lang/String;)Ljava/lang/reflect/Field;", [](Jni& j, Ctx&, jobject self, const auto& a) {
        const jobject f = j.newObject("java/lang/reflect/Field");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(f)) { o->fields["hvm.declaring"] = self; o->fields["name"] = a[0]; }
        return JValue(f);
    });
    j.method("java/lang/Class", "getField", "(Ljava/lang/String;)Ljava/lang/reflect/Field;", [](Jni& j, Ctx&, jobject self, const auto& a) {
        const jobject f = j.newObject("java/lang/reflect/Field");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(f)) { o->fields["hvm.declaring"] = self; o->fields["name"] = a[0]; }
        return JValue(f);
    });
    j.method("java/io/File", "toString", "()Ljava/lang/String;", [](Jni& j, Ctx& x, jobject self, const auto&) {
        const uint32_t mid = j.methodId("java/io/File", "getPath", "()Ljava/lang/String;", false);
        return j.invoke(x, mid, self, {});
    });
    // org.json.JSONObject & JSONArray
    {
        const std::string kJO = "org/json/JSONObject", kJA = "org/json/JSONArray";
        j.superclasses[kJO] = "java/lang/Object";
        j.superclasses[kJA] = "java/lang/Object";
        j.method(kJO, "<init>", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kJO, "<init>", "(Ljava/lang/String;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kJO, "has", "(Ljava/lang/String;)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kJO, "optString", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;", [](Jni&, Ctx&, jobject, const auto& a) { return a[1]; });
        j.method(kJO, "optString", "(Ljava/lang/String;)Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newString("")); });
        j.method(kJO, "optInt", "(Ljava/lang/String;I)I", [](Jni&, Ctx&, jobject, const auto& a) { return a[1]; });
        j.method(kJO, "optBoolean", "(Ljava/lang/String;Z)Z", [](Jni&, Ctx&, jobject, const auto& a) { return a[1]; });
        j.method(kJO, "toString", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newString("{}")); });
        j.method(kJO, "keys", "()Ljava/util/Iterator;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(j.newObject("java/util/Iterator"));
        });
        j.method("java/util/Iterator", "hasNext", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method("java/util/Iterator", "next", "()Ljava/lang/Object;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method("java/util/Iterator", "remove", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kJA, "<init>", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kJA, "<init>", "(Ljava/lang/String;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kJA, "length", "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    }
    j.method("java/lang/System", "getenv", "(Ljava/lang/String;)Ljava/lang/String;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const std::string val = x.proc.getenv(j.string(jobject(a[0])));
        return JValue(val.empty() ? 0 : j.newString(val));
    });
    {
        const jobject outPs = j.newObject("java/io/PrintStream");
        const jobject errPs = j.newObject("java/io/PrintStream");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(outPs)) o->permanent = true;
        if (JObject* o = j.get(errPs)) o->permanent = true;
        j.staticFields["java/lang/System.out"] = outPs;
        j.staticFields["java/lang/System.err"] = errPs;
    }
    j.method("java/lang/Long", "getLong", "(Ljava/lang/String;J)Ljava/lang/Long;", [](Jni& j, Ctx&, jobject, const auto& a) {
        const jobject o = j.newObject("java/lang/Long");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* obj = j.get(o)) obj->fields["value"] = a[1];
        return JValue(o);
    });
    j.method("java/lang/Long", "getLong", "(Ljava/lang/String;)Ljava/lang/Long;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/Integer", "getInteger", "(Ljava/lang/String;I)Ljava/lang/Integer;", [](Jni& j, Ctx&, jobject, const auto& a) {
        const jobject o = j.newObject("java/lang/Integer");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* obj = j.get(o)) obj->fields["value"] = uint32_t(a[1]);
        return JValue(o);
    });
    for (const char* ann : {"java/lang/annotation/Target", "java/lang/annotation/Retention",
                            "java/lang/annotation/RetentionPolicy", "java/lang/annotation/ElementType",
                            "java/lang/annotation/Documented", "java/lang/annotation/Inherited",
                            "java/lang/Deprecated", "java/lang/Override", "java/lang/SuppressWarnings",
                            "java/lang/SafeVarargs", "java/lang/FunctionalInterface"})
        j.superclasses[ann] = "java/lang/Object";

    // java.lang.ThreadLocal
    {
        const std::string kTL = "java/lang/ThreadLocal";
        j.superclasses[kTL] = "java/lang/Object";
        j.method(kTL, "<init>", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kTL, "initialValue", "()Ljava/lang/Object;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kTL, "get", "()Ljava/lang/Object;", [](Jni& j, Ctx& x, jobject self, const auto&) {
            const std::string tk = "tl." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()));
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self); o && o->fields.count(tk)) return JValue(o->fields[tk]);
            }
            const uint32_t mid = j.methodId("java/lang/ThreadLocal", "initialValue", "()Ljava/lang/Object;", false);
            const JValue v = j.invoke(x, mid, self, {});
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields[tk] = v;
            return v;
        });
        j.method(kTL, "set", "(Ljava/lang/Object;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
            const std::string tk = "tl." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()));
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields[tk] = a[0];
            return JValue(0);
        });
        j.method(kTL, "remove", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
            const std::string tk = "tl." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id()));
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields.erase(tk);
            return JValue(0);
        });
    }

    // java.util.concurrent.atomic.AtomicLong
    {
        const std::string kAL = "java/util/concurrent/atomic/AtomicLong";
        j.superclasses[kAL] = "java/lang/Number";
        j.method(kAL, "<init>", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields["value"] = 0;
            return JValue(0);
        });
        j.method(kAL, "<init>", "(J)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields["value"] = a[0];
            return JValue(0);
        });
        j.method(kAL, "get", "()J", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return JValue(o ? o->fields["value"] : 0);
        });
        for (const char* m : {"set", "lazySet"}) {
            j.method(kAL, m, "(J)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self)) o->fields["value"] = a[0];
                return JValue(0);
            });
        }
        j.method(kAL, "getAndSet", "(J)J", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o) return JValue(0);
            const uint64_t prev = o->fields["value"];
            o->fields["value"] = a[0];
            return JValue(prev);
        });
        for (const char* m : {"compareAndSet", "weakCompareAndSet"}) {
            j.method(kAL, m, "(JJ)Z", [](Jni& j, Ctx&, jobject self, const auto& a) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                JObject* o = j.get(self);
                if (!o || o->fields["value"] != a[0]) return JValue(0);
                o->fields["value"] = a[1];
                return JValue(1);
            });
        }
        j.method(kAL, "incrementAndGet", "()J", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o) return JValue(0);
            o->fields["value"] = uint64_t(int64_t(o->fields["value"]) + 1);
            return JValue(o->fields["value"]);
        });
        j.method(kAL, "getAndIncrement", "()J", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o) return JValue(0);
            const uint64_t prev = o->fields["value"];
            o->fields["value"] = uint64_t(int64_t(prev) + 1);
            return JValue(prev);
        });
        j.method(kAL, "decrementAndGet", "()J", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o) return JValue(0);
            o->fields["value"] = uint64_t(int64_t(o->fields["value"]) - 1);
            return JValue(o->fields["value"]);
        });
        j.method(kAL, "addAndGet", "(J)J", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o) return JValue(0);
            o->fields["value"] = uint64_t(int64_t(o->fields["value"]) + int64_t(a[0]));
            return JValue(o->fields["value"]);
        });
        j.method(kAL, "getAndAdd", "(J)J", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o) return JValue(0);
            const uint64_t prev = o->fields["value"];
            o->fields["value"] = uint64_t(int64_t(prev) + int64_t(a[0]));
            return JValue(prev);
        });
    }
    struct EnumState { std::vector<jobject> items; size_t idx = 0; };
    auto makeEnum = [](Jni& j, std::vector<jobject> items) -> jobject {
        const jobject e = j.newObject("java/util/Enumeration");
        auto st = std::make_shared<EnumState>();
        st->items = std::move(items);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(e)) o->host = st;
        return e;
    };
    j.superclasses["java/util/Enumeration"] = "java/lang/Object";
    j.method("java/util/Enumeration", "hasMoreElements", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self))
            if (auto* st = std::any_cast<std::shared_ptr<EnumState>>(&o->host))
                return JValue((*st)->idx < (*st)->items.size() ? 1 : 0);
        return JValue(0);
    });
    j.method("java/util/Enumeration", "nextElement", "()Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self))
            if (auto* st = std::any_cast<std::shared_ptr<EnumState>>(&o->host))
                if ((*st)->idx < (*st)->items.size()) return JValue((*st)->items[(*st)->idx++]);
        return JValue(0);
    });
    auto findResourceGuestPath = [](Ctx& x, std::string name) -> std::string {
        while (!name.empty() && name.front() == '/') name.erase(name.begin());
        if (name.empty()) return {};
        const std::string& bundle = x.proc.config().bundlePath;
        for (const std::string& candidate : {bundle + "/classpath/" + name, bundle + "/assets/" + name, bundle + "/" + name, bundle + "/res/" + name}) {
            const std::string host = x.proc.fenced(candidate);
            std::error_code ec;
            if (std::filesystem::is_regular_file(host, ec)) return x.proc.guestPath(host);
        }
        return {};
    };
    auto makeFileUrl = [](Jni& j, const std::string& guestPath) -> jobject {
        const jobject u = j.newObject("java/net/URL");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(u)) {
            o->fields["hvm.url"] = j.newString("file://" + guestPath);
            o->fields["hvm.path"] = j.newString(guestPath);
        }
        return u;
    };
    j.method("java/lang/ClassLoader", "getResources", "(Ljava/lang/String;)Ljava/util/Enumeration;",
             [findResourceGuestPath, makeFileUrl, makeEnum](Jni& j, Ctx& x, jobject, const auto& a) {
                 std::vector<jobject> out;
                 if (const std::string gp = findResourceGuestPath(x, j.string(jobject(a[0]))); !gp.empty())
                     out.push_back(makeFileUrl(j, gp));
                 return JValue(makeEnum(j, std::move(out)));
             });
    j.method("java/lang/ClassLoader", "getResource", "(Ljava/lang/String;)Ljava/net/URL;",
             [findResourceGuestPath, makeFileUrl](Jni& j, Ctx& x, jobject, const auto& a) {
                 const std::string gp = findResourceGuestPath(x, j.string(jobject(a[0])));
                 return JValue(gp.empty() ? 0 : makeFileUrl(j, gp));
             });
    j.method("java/lang/Class", "getResource", "(Ljava/lang/String;)Ljava/net/URL;",
             [findResourceGuestPath, makeFileUrl](Jni& j, Ctx& x, jobject, const auto& a) {
                 const std::string gp = findResourceGuestPath(x, j.string(jobject(a[0])));
                 return JValue(gp.empty() ? 0 : makeFileUrl(j, gp));
             });
    auto openResourceStream = [findResourceGuestPath](Jni& j, Ctx& x, jobject, const auto& a) -> JValue {
        const std::string gp = findResourceGuestPath(x, j.string(jobject(a[0])));
        if (gp.empty()) return JValue(0);
        const jobject is = j.newObject("java/io/FileInputStream");
        const uint32_t mid = j.methodId("java/io/FileInputStream", "<init>", "(Ljava/lang/String;)V", false);
        j.invoke(x, mid, is, {j.newString(gp)});
        return JValue(is);
    };
    j.method("java/lang/ClassLoader", "getResourceAsStream", "(Ljava/lang/String;)Ljava/io/InputStream;", openResourceStream);
    j.method("java/lang/ClassLoader", "<init>", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/ClassLoader", "<init>", "(Ljava/lang/ClassLoader;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/ClassLoader", "registerAsParallelCapable", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
    j.method("java/lang/ClassLoader", "getSystemClassLoader", "()Ljava/lang/ClassLoader;", [defaultClassLoader](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(defaultClassLoader(j));
    });
    j.method("java/lang/ClassLoader", "getParent", "()Ljava/lang/ClassLoader;", [](Jni&, Ctx&, jobject, const auto&) {
        return JValue(0);
    });
    j.method("java/lang/ClassLoader", "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;", [](Jni& j, Ctx&, jobject, const auto& a) {
        std::string nm = str(j, a[0]);
        std::replace(nm.begin(), nm.end(), '.', '/');
        return JValue(j.classFor(nm));
    });
    j.method("java/lang/Class", "getResourceAsStream", "(Ljava/lang/String;)Ljava/io/InputStream;", openResourceStream);

    // java.lang.ref.{Reference, WeakReference, SoftReference, ReferenceQueue}
    {
        const std::string kRef = "java/lang/ref/Reference";
        const std::string kWeak = "java/lang/ref/WeakReference";
        const std::string kSoft = "java/lang/ref/SoftReference";
        const std::string kRQ = "java/lang/ref/ReferenceQueue";
        j.superclasses[kRef] = "java/lang/Object";
        j.superclasses[kWeak] = kRef;
        j.superclasses[kSoft] = kRef;
        j.superclasses[kRQ] = "java/lang/Object";
        j.method(kRQ, "<init>", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kRQ, "poll", "()Ljava/lang/ref/Reference;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        for (const std::string& c : {kRef, kWeak, kSoft}) {
            j.method(c, "<init>", "(Ljava/lang/Object;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self)) o->fields["referent"] = a[0];
                return JValue(0);
            });
            j.method(c, "<init>", "(Ljava/lang/Object;Ljava/lang/ref/ReferenceQueue;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self)) o->fields["referent"] = a[0];
                return JValue(0);
            });
            j.method(c, "get", "()Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto&) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                JObject* o = j.get(self);
                return JValue(o ? o->fields["referent"] : 0);
            });
            j.method(c, "clear", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self)) o->fields["referent"] = 0;
                return JValue(0);
            });
            j.method(c, "enqueue", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
            j.method(c, "isEnqueued", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        }
    }

    // java.util.concurrent.atomic.AtomicReferenceArray
    {
        const std::string kARA = "java/util/concurrent/atomic/AtomicReferenceArray";
        j.superclasses[kARA] = "java/lang/Object";
        auto arrOf = [](Jni& j, jobject self) -> std::shared_ptr<std::vector<uint64_t>> {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o) return nullptr;
            auto* v = std::any_cast<std::shared_ptr<std::vector<uint64_t>>>(&o->host);
            return v ? *v : nullptr;
        };
        j.method(kARA, "<init>", "(I)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->host = std::make_shared<std::vector<uint64_t>>(size_t(std::max(0, int32_t(a[0]))), 0);
            return JValue(0);
        });
        j.method(kARA, "length", "()I", [arrOf](Jni& j, Ctx&, jobject self, const auto&) {
            auto v = arrOf(j, self);
            return JValue(v ? uint32_t(v->size()) : 0u);
        });
        j.method(kARA, "get", "(I)Ljava/lang/Object;", [arrOf](Jni& j, Ctx&, jobject self, const auto& a) {
            auto v = arrOf(j, self);
            const size_t idx = size_t(int32_t(a[0]));
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            return JValue(v && idx < v->size() ? (*v)[idx] : 0);
        });
        for (const char* m : {"set", "lazySet"}) {
            j.method(kARA, m, "(ILjava/lang/Object;)V", [arrOf](Jni& j, Ctx&, jobject self, const auto& a) {
                auto v = arrOf(j, self);
                const size_t idx = size_t(int32_t(a[0]));
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (v && idx < v->size()) (*v)[idx] = a[1];
                return JValue(0);
            });
        }
        j.method(kARA, "getAndSet", "(ILjava/lang/Object;)Ljava/lang/Object;", [arrOf](Jni& j, Ctx&, jobject self, const auto& a) {
            auto v = arrOf(j, self);
            const size_t idx = size_t(int32_t(a[0]));
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (!v || idx >= v->size()) return JValue(0);
            const uint64_t prev = (*v)[idx];
            (*v)[idx] = a[1];
            return JValue(prev);
        });
        for (const char* m : {"compareAndSet", "weakCompareAndSet"}) {
            j.method(kARA, m, "(ILjava/lang/Object;Ljava/lang/Object;)Z", [arrOf](Jni& j, Ctx&, jobject self, const auto& a) {
                auto v = arrOf(j, self);
                const size_t idx = size_t(int32_t(a[0]));
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (!v || idx >= v->size() || (*v)[idx] != a[1]) return JValue(0);
                (*v)[idx] = a[2];
                return JValue(1);
            });
        }
    }

    // java.util.concurrent.Executors
    {
        const std::string kEx = "java/util/concurrent/Executors";
        j.superclasses[kEx] = "java/lang/Object";
        auto makePool = [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(j.newObject("java/util/concurrent/ThreadPoolExecutor"));
        };
        j.method(kEx, "newFixedThreadPool", "(I)Ljava/util/concurrent/ExecutorService;", makePool);
        j.method(kEx, "newFixedThreadPool", "(ILjava/util/concurrent/ThreadFactory;)Ljava/util/concurrent/ExecutorService;", makePool);
        j.method(kEx, "newSingleThreadExecutor", "()Ljava/util/concurrent/ExecutorService;", makePool);
        j.method(kEx, "newSingleThreadExecutor", "(Ljava/util/concurrent/ThreadFactory;)Ljava/util/concurrent/ExecutorService;", makePool);
        j.method(kEx, "newCachedThreadPool", "()Ljava/util/concurrent/ExecutorService;", makePool);
        j.method(kEx, "newCachedThreadPool", "(Ljava/util/concurrent/ThreadFactory;)Ljava/util/concurrent/ExecutorService;", makePool);
        j.method(kEx, "defaultThreadFactory", "()Ljava/util/concurrent/ThreadFactory;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(j.newObject("java/util/concurrent/ThreadFactory"));
        });
    }

    // java.io.ObjectStreamField
    {
        const std::string kOSF = "java/io/ObjectStreamField";
        j.superclasses[kOSF] = "java/lang/Object";
        j.method(kOSF, "<init>", "(Ljava/lang/String;Ljava/lang/Class;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kOSF, "<init>", "(Ljava/lang/String;Ljava/lang/Class;Z)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    }

    // java.io.OutputStreamWriter charset constructors
    j.method("java/io/OutputStreamWriter", "<init>", "(Ljava/io/OutputStream;Ljava/lang/String;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["hvm.out"] = a[0];
        return JValue(0);
    });
    j.method("java/io/OutputStreamWriter", "<init>", "(Ljava/io/OutputStream;Ljava/nio/charset/Charset;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["hvm.out"] = a[0];
        return JValue(0);
    });

    // sun.misc.Unsafe (minimal stub for AndroidX / Guava / Kotlin / libGDX static initializers)
    {
        const std::string kUnsafe = "sun/misc/Unsafe";
        j.superclasses[kUnsafe] = "java/lang/Object";
        j.method(kUnsafe, "getUnsafe", "()Lsun/misc/Unsafe;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(j.newObject("sun/misc/Unsafe"));
        });
        j.method(kUnsafe, "arrayBaseOffset", "(Ljava/lang/Class;)I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(16); });
        j.method(kUnsafe, "arrayIndexScale", "(Ljava/lang/Class;)I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(4); });
        j.method(kUnsafe, "objectFieldOffset", "(Ljava/lang/reflect/Field;)J", [](Jni&, Ctx&, jobject, const auto&) { return JValue(8); });
        j.method(kUnsafe, "getObjectVolatile", "(Ljava/lang/Object;J)Ljava/lang/Object;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kUnsafe, "putObjectVolatile", "(Ljava/lang/Object;JLjava/lang/Object;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kUnsafe, "getLong", "(Ljava/lang/Object;J)J", [](Jni& j, Ctx&, jobject, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(jobject(a[0]))) {
                if (auto it = o->fields.find("hvm.address"); it != o->fields.end() && it->second)
                    return JValue(it->second);
                auto it = o->fields.find("unsafe." + std::to_string(a[1]));
                if (it != o->fields.end()) return JValue(it->second);
            }
            return JValue(0);
        });
        j.method(kUnsafe, "putLong", "(Ljava/lang/Object;JJ)V", [](Jni& j, Ctx&, jobject, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(jobject(a[0]))) o->fields["unsafe." + std::to_string(a[1])] = a[2];
            return JValue(0);
        });
        j.method(kUnsafe, "getInt", "(Ljava/lang/Object;J)I", [](Jni& j, Ctx&, jobject, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(jobject(a[0]))) {
                auto it = o->fields.find("unsafe." + std::to_string(a[1]));
                if (it != o->fields.end()) return JValue(uint32_t(it->second));
            }
            return JValue(0);
        });
        j.method(kUnsafe, "putInt", "(Ljava/lang/Object;JI)V", [](Jni& j, Ctx&, jobject, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(jobject(a[0]))) o->fields["unsafe." + std::to_string(a[1])] = uint32_t(a[2]);
            return JValue(0);
        });
        j.method(kUnsafe, "getObject", "(Ljava/lang/Object;J)Ljava/lang/Object;", [](Jni& j, Ctx&, jobject, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(jobject(a[0]))) {
                auto it = o->fields.find("unsafe." + std::to_string(a[1]));
                if (it != o->fields.end()) return JValue(it->second);
            }
            return JValue(0);
        });
        j.method(kUnsafe, "putObject", "(Ljava/lang/Object;JLjava/lang/Object;)V", [](Jni& j, Ctx&, jobject, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(jobject(a[0]))) o->fields["unsafe." + std::to_string(a[1])] = a[2];
            return JValue(0);
        });
        j.method(kUnsafe, "getByte", "(J)B", [](Jni&, Ctx& x, jobject, const auto& a) {
            const uint32_t addr = uint32_t(a[0]);
            return JValue(addr ? uint32_t(int32_t(int8_t(x.mem.read<uint8_t>(addr)))) : 0u);
        });
        j.method(kUnsafe, "putByte", "(JB)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            if (uint32_t addr = uint32_t(a[0])) x.mem.write<uint8_t>(addr, uint8_t(a[1]));
            return JValue(0);
        });
        j.method(kUnsafe, "copyMemory", "(JJJ)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            const uint32_t src = uint32_t(a[0]), dst = uint32_t(a[1]), n = uint32_t(a[2]);
            if (src && dst && n) {
                std::vector<uint8_t> tmp(n);
                for (uint32_t i = 0; i < n; ++i) tmp[i] = x.mem.read<uint8_t>(src + i);
                for (uint32_t i = 0; i < n; ++i) x.mem.write<uint8_t>(dst + i, tmp[i]);
            }
            return JValue(0);
        });
        j.method(kUnsafe, "setMemory", "(JJB)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            const uint32_t dst = uint32_t(a[0]), n = uint32_t(a[1]);
            const uint8_t val = uint8_t(a[2]);
            if (dst && n) {
                for (uint32_t i = 0; i < n; ++i) x.mem.write<uint8_t>(dst + i, val);
            }
            return JValue(0);
        });
        j.method(kUnsafe, "allocateMemory", "(J)J", [](Jni&, Ctx& x, jobject, const auto& a) {
            const uint32_t sz = std::max<uint32_t>(1u, uint32_t(a[0]));
            return JValue(uint64_t(x.proc.heap().allocZeroed(sz)));
        });
        j.method(kUnsafe, "freeMemory", "(J)V", [](Jni&, Ctx& x, jobject, const auto& a) {
            if (uint32_t p = uint32_t(a[0])) x.proc.heap().free(p);
            return JValue(0);
        });
        j.method(kUnsafe, "compareAndSwapObject", "(Ljava/lang/Object;JLjava/lang/Object;Ljava/lang/Object;)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
        j.method(kUnsafe, "compareAndSwapInt", "(Ljava/lang/Object;JII)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
        j.method(kUnsafe, "compareAndSwapLong", "(Ljava/lang/Object;JJJ)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
    }

    // java.util.concurrent.Future
    {
        const std::string kFut = "java/util/concurrent/Future";
        j.superclasses[kFut] = "java/lang/Object";
        j.superclasses["java/util/concurrent/FutureTask"] = kFut;
        j.method(kFut, "get", "()Ljava/lang/Object;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kFut, "cancel", "(Z)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
        j.method(kFut, "isDone", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
        j.method(kFut, "isCancelled", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    }

    // java.util.Properties
    {
        const std::string kProp = "java/util/Properties";
        j.superclasses[kProp] = "java/lang/Object";
        j.method(kProp, "<init>", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kProp, "<init>", "(Ljava/util/Properties;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        auto parseProps = [](Jni& j, jobject self, const std::string& content) {
            size_t pos = 0;
            while (pos < content.size()) {
                size_t nl = content.find('\n', pos);
                std::string line = (nl == std::string::npos) ? content.substr(pos) : content.substr(pos, nl - pos);
                pos = (nl == std::string::npos) ? content.size() : nl + 1;
                if (!line.empty() && line.back() == '\r') line.pop_back();
                size_t s = 0;
                while (s < line.size() && (line[s] == ' ' || line[s] == '\t' || line[s] == '\f')) ++s;
                if (s >= line.size() || line[s] == '#' || line[s] == '!') continue;
                size_t sep = s;
                while (sep < line.size() && line[sep] != '=' && line[sep] != ':' && line[sep] != ' ' && line[sep] != '\t') ++sep;
                std::string k = line.substr(s, sep - s);
                while (sep < line.size() && (line[sep] == ' ' || line[sep] == '\t')) ++sep;
                if (sep < line.size() && (line[sep] == '=' || line[sep] == ':')) ++sep;
                while (sep < line.size() && (line[sep] == ' ' || line[sep] == '\t')) ++sep;
                std::string v = line.substr(sep);
                const jobject valObj = j.newString(v);
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self)) o->fields["prop." + k] = valObj;
            }
        };
        j.method(kProp, "load", "(Ljava/io/InputStream;)V", [parseProps](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject is = jobject(a[0]);
            if (!is) return JValue(0);
            const jobject buf = j.newArray('B', 4096);
            const uint32_t readMid = j.methodId("java/io/InputStream", "read", "([BII)I", false);
            std::string content;
            for (int iter = 0; iter < 1024; ++iter) {
                const int32_t n = int32_t(j.invoke(x, readMid, is, {buf, 0, 4096}));
                if (n <= 0) break;
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* bo = j.get(buf)) content.append(reinterpret_cast<const char*>(bo->data.data()), size_t(n));
            }
            parseProps(j, self, content);
            return JValue(0);
        });
        j.method(kProp, "load", "(Ljava/io/Reader;)V", [parseProps](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject rd = jobject(a[0]);
            if (!rd) return JValue(0);
            const jobject buf = j.newArray('C', 2048);
            const uint32_t readMid = j.methodId("java/io/Reader", "read", "([C)I", false);
            std::string content;
            for (int iter = 0; iter < 1024; ++iter) {
                const int32_t n = int32_t(j.invoke(x, readMid, rd, {buf}));
                if (n <= 0) break;
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* bo = j.get(buf)) {
                    for (int32_t i = 0; i < n; ++i) {
                        uint16_t ch = 0;
                        std::memcpy(&ch, bo->data.data() + size_t(i) * 2, 2);
                        content.push_back(ch < 128 ? char(ch) : '?');
                    }
                }
            }
            parseProps(j, self, content);
            return JValue(0);
        });
        j.method(kProp, "getProperty", "(Ljava/lang/String;)Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            const std::string key = "prop." + j.string(jobject(a[0]));
            return JValue(o && o->fields.count(key) ? o->fields[key] : 0);
        });
        j.method(kProp, "get", "(Ljava/lang/Object;)Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            const std::string key = "prop." + j.string(jobject(a[0]));
            return JValue(o && o->fields.count(key) ? o->fields[key] : 0);
        });
        j.method(kProp, "getProperty", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            const std::string key = "prop." + j.string(jobject(a[0]));
            return JValue(o && o->fields.count(key) && o->fields[key] ? o->fields[key] : a[1]);
        });
        j.method(kProp, "setProperty", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields["prop." + j.string(jobject(a[0]))] = a[1];
            return JValue(0);
        });
    }

    // java.util.concurrent.atomic.AtomicIntegerFieldUpdater / AtomicLongFieldUpdater / AtomicReferenceFieldUpdater
    // Backed by real DEX instance fields via Dex::readFieldFromJni / writeFieldFromJni so fields initialized
    // with normal bytecode (e.g. Kotlin coroutines LockFreeTaskQueue._cur) are visible to updaters.
    {
        auto updaterInfo = [](Jni& j, jobject u, std::string& cls, std::string& fname) {
            jobject d = 0, fn = 0;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(u)) { d = jobject(o->fields["declClass"]); fn = jobject(o->fields["fieldName"]); }
                if (d) if (JObject* co = j.get(d)) cls = co->cls;
            }
            if (fn) fname = j.string(fn);
        };
        auto readAtomic = [updaterInfo](Jni& j, Ctx& x, jobject u, jobject target, const char* fallbackPrefix) -> JValue {
            std::string cls, fname;
            updaterInfo(j, u, cls, fname);
            JValue out = 0;
            if (!cls.empty() && !fname.empty() && Dex::readFieldFromJni(j, x, cls, fname, target, out)) return out;
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* obj = j.get(target);
            return JValue(obj ? obj->fields[std::string(fallbackPrefix) + fname] : 0);
        };
        auto writeAtomic = [updaterInfo](Jni& j, Ctx& x, jobject u, jobject target, JValue val, const char* fallbackPrefix) {
            std::string cls, fname;
            updaterInfo(j, u, cls, fname);
            if (!cls.empty() && !fname.empty() && Dex::writeFieldFromJni(j, x, cls, fname, target, val)) return;
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* obj = j.get(target)) obj->fields[std::string(fallbackPrefix) + fname] = val;
        };

        const std::string kAIFU = "java/util/concurrent/atomic/AtomicIntegerFieldUpdater";
        j.superclasses[kAIFU] = "java/lang/Object";
        j.method(kAIFU, "newUpdater", "(Ljava/lang/Class;Ljava/lang/String;)Ljava/util/concurrent/atomic/AtomicIntegerFieldUpdater;",
                 [](Jni& j, Ctx&, jobject, const auto& a) {
                     const jobject u = j.newObject("java/util/concurrent/atomic/AtomicIntegerFieldUpdater");
                     std::lock_guard<std::recursive_mutex> lk(j.mu);
                     if (JObject* o = j.get(u)) { o->fields["declClass"] = a[0]; o->fields["fieldName"] = a[1]; }
                     return JValue(u);
                 });
        j.method(kAIFU, "get", "(Ljava/lang/Object;)I", [readAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            return JValue(uint32_t(readAtomic(j, x, self, jobject(a[0]), "aifu.")));
        });
        for (const char* m : {"set", "lazySet"}) {
            j.method(kAIFU, m, "(Ljava/lang/Object;I)V", [writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
                writeAtomic(j, x, self, jobject(a[0]), uint32_t(a[1]), "aifu.");
                return JValue(0);
            });
        }
        j.method(kAIFU, "compareAndSet", "(Ljava/lang/Object;II)Z", [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (uint32_t(readAtomic(j, x, self, jobject(a[0]), "aifu.")) != uint32_t(a[1])) return JValue(0);
            writeAtomic(j, x, self, jobject(a[0]), uint32_t(a[2]), "aifu.");
            return JValue(1);
        });
        j.method(kAIFU, "incrementAndGet", "(Ljava/lang/Object;)I", [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const uint32_t nv = uint32_t(int32_t(uint32_t(readAtomic(j, x, self, jobject(a[0]), "aifu."))) + 1);
            writeAtomic(j, x, self, jobject(a[0]), nv, "aifu.");
            return JValue(nv);
        });
        j.method(kAIFU, "decrementAndGet", "(Ljava/lang/Object;)I", [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const uint32_t nv = uint32_t(int32_t(uint32_t(readAtomic(j, x, self, jobject(a[0]), "aifu."))) - 1);
            writeAtomic(j, x, self, jobject(a[0]), nv, "aifu.");
            return JValue(nv);
        });
        j.method(kAIFU, "getAndIncrement", "(Ljava/lang/Object;)I", [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const uint32_t prev = uint32_t(readAtomic(j, x, self, jobject(a[0]), "aifu."));
            writeAtomic(j, x, self, jobject(a[0]), uint32_t(int32_t(prev) + 1), "aifu.");
            return JValue(prev);
        });
        j.method(kAIFU, "getAndDecrement", "(Ljava/lang/Object;)I", [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const uint32_t prev = uint32_t(readAtomic(j, x, self, jobject(a[0]), "aifu."));
            writeAtomic(j, x, self, jobject(a[0]), uint32_t(int32_t(prev) - 1), "aifu.");
            return JValue(prev);
        });
        j.method(kAIFU, "addAndGet", "(Ljava/lang/Object;I)I", [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const uint32_t nv = uint32_t(int32_t(uint32_t(readAtomic(j, x, self, jobject(a[0]), "aifu."))) + int32_t(a[1]));
            writeAtomic(j, x, self, jobject(a[0]), nv, "aifu.");
            return JValue(nv);
        });
        j.method(kAIFU, "getAndSet", "(Ljava/lang/Object;I)I", [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const uint32_t prev = uint32_t(readAtomic(j, x, self, jobject(a[0]), "aifu."));
            writeAtomic(j, x, self, jobject(a[0]), uint32_t(a[1]), "aifu.");
            return JValue(prev);
        });

        const std::string kALFU = "java/util/concurrent/atomic/AtomicLongFieldUpdater";
        j.superclasses[kALFU] = "java/lang/Object";
        j.method(kALFU, "newUpdater", "(Ljava/lang/Class;Ljava/lang/String;)Ljava/util/concurrent/atomic/AtomicLongFieldUpdater;",
                 [](Jni& j, Ctx&, jobject, const auto& a) {
                     const jobject u = j.newObject("java/util/concurrent/atomic/AtomicLongFieldUpdater");
                     std::lock_guard<std::recursive_mutex> lk(j.mu);
                     if (JObject* o = j.get(u)) { o->fields["declClass"] = a[0]; o->fields["fieldName"] = a[1]; }
                     return JValue(u);
                 });
        j.method(kALFU, "get", "(Ljava/lang/Object;)J", [readAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            return readAtomic(j, x, self, jobject(a[0]), "alfu.");
        });
        for (const char* m : {"set", "lazySet"}) {
            j.method(kALFU, m, "(Ljava/lang/Object;J)V", [writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
                writeAtomic(j, x, self, jobject(a[0]), a[1], "alfu.");
                return JValue(0);
            });
        }
        j.method(kALFU, "compareAndSet", "(Ljava/lang/Object;JJ)Z", [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (readAtomic(j, x, self, jobject(a[0]), "alfu.") != a[1]) return JValue(0);
            writeAtomic(j, x, self, jobject(a[0]), a[2], "alfu.");
            return JValue(1);
        });
        j.method(kALFU, "addAndGet", "(Ljava/lang/Object;J)J", [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const uint64_t nv = uint64_t(int64_t(readAtomic(j, x, self, jobject(a[0]), "alfu.")) + int64_t(a[1]));
            writeAtomic(j, x, self, jobject(a[0]), nv, "alfu.");
            return JValue(nv);
        });
        j.method(kALFU, "getAndAdd", "(Ljava/lang/Object;J)J", [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const uint64_t prev = readAtomic(j, x, self, jobject(a[0]), "alfu.");
            writeAtomic(j, x, self, jobject(a[0]), uint64_t(int64_t(prev) + int64_t(a[1])), "alfu.");
            return JValue(prev);
        });
        j.method(kALFU, "incrementAndGet", "(Ljava/lang/Object;)J", [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const uint64_t nv = uint64_t(int64_t(readAtomic(j, x, self, jobject(a[0]), "alfu.")) + 1);
            writeAtomic(j, x, self, jobject(a[0]), nv, "alfu.");
            return JValue(nv);
        });
        j.method(kALFU, "decrementAndGet", "(Ljava/lang/Object;)J", [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const uint64_t nv = uint64_t(int64_t(readAtomic(j, x, self, jobject(a[0]), "alfu.")) - 1);
            writeAtomic(j, x, self, jobject(a[0]), nv, "alfu.");
            return JValue(nv);
        });

        const std::string kARFU = "java/util/concurrent/atomic/AtomicReferenceFieldUpdater";
        j.superclasses[kARFU] = "java/lang/Object";
        j.method(kARFU, "newUpdater", "(Ljava/lang/Class;Ljava/lang/Class;Ljava/lang/String;)Ljava/util/concurrent/atomic/AtomicReferenceFieldUpdater;",
                 [](Jni& j, Ctx&, jobject, const auto& a) {
                     const jobject u = j.newObject("java/util/concurrent/atomic/AtomicReferenceFieldUpdater");
                     std::lock_guard<std::recursive_mutex> lk(j.mu);
                     if (JObject* o = j.get(u)) { o->fields["declClass"] = a[0]; o->fields["fieldName"] = a[2]; }
                     return JValue(u);
                 });
        j.method(kARFU, "get", "(Ljava/lang/Object;)Ljava/lang/Object;", [readAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
            return readAtomic(j, x, self, jobject(a[0]), "arfu.");
        });
        for (const char* m : {"set", "lazySet"}) {
            j.method(kARFU, m, "(Ljava/lang/Object;Ljava/lang/Object;)V", [writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
                writeAtomic(j, x, self, jobject(a[0]), a[1], "arfu.");
                return JValue(0);
            });
        }
        j.method(kARFU, "compareAndSet", "(Ljava/lang/Object;Ljava/lang/Object;Ljava/lang/Object;)Z",
                 [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
                     std::lock_guard<std::recursive_mutex> lk(j.mu);
                     if (readAtomic(j, x, self, jobject(a[0]), "arfu.") != a[1]) return JValue(0);
                     writeAtomic(j, x, self, jobject(a[0]), a[2], "arfu.");
                     return JValue(1);
                 });
        j.method(kARFU, "getAndSet", "(Ljava/lang/Object;Ljava/lang/Object;)Ljava/lang/Object;",
                 [readAtomic, writeAtomic](Jni& j, Ctx& x, jobject self, const auto& a) {
                     std::lock_guard<std::recursive_mutex> lk(j.mu);
                     const JValue prev = readAtomic(j, x, self, jobject(a[0]), "arfu.");
                     writeAtomic(j, x, self, jobject(a[0]), a[1], "arfu.");
                     return prev;
                 });
    }

    // java.security.MessageDigest
    {
        const std::string kMD = "java/security/MessageDigest";
        j.superclasses[kMD] = "java/lang/Object";
        j.method(kMD, "getInstance", "(Ljava/lang/String;)Ljava/security/MessageDigest;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(j.newObject("java/security/MessageDigest"));
        });
        j.method(kMD, "update", "([B)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kMD, "update", "([BII)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kMD, "reset", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kMD, "digest", "()[B", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newArray('B', 20)); });
        j.method(kMD, "digest", "([B)[B", [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newArray('B', 20)); });
    }

    j.method("java/lang/Thread", "getDefaultUncaughtExceptionHandler", "()Ljava/lang/Thread$UncaughtExceptionHandler;",
             [](Jni& j, Ctx&, jobject, const auto&) {
                 std::lock_guard<std::recursive_mutex> lk(j.mu);
                 return JValue(j.staticFields["hvm.thread.uncaughtHandler"]);
             });
    j.method("java/lang/Thread", "setDefaultUncaughtExceptionHandler", "(Ljava/lang/Thread$UncaughtExceptionHandler;)V",
             [](Jni& j, Ctx&, jobject, const auto& a) {
                 std::lock_guard<std::recursive_mutex> lk(j.mu);
                 j.staticFields["hvm.thread.uncaughtHandler"] = a[0];
                 return JValue(0);
             });
    for (const char* m : {"canExecute", "canRead", "canWrite"}) {
        j.method("java/io/File", m, "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
    }
    j.method("java/io/File", "setExecutable", "(Z)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
    j.method("java/io/File", "setExecutable", "(ZZ)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
    const std::string kTPE = "java/util/concurrent/ThreadPoolExecutor";
    j.method(kTPE, "<init>", "(IIJLjava/util/concurrent/TimeUnit;Ljava/util/concurrent/BlockingQueue;)V",
             [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kTPE, "<init>", "(IIJLjava/util/concurrent/TimeUnit;Ljava/util/concurrent/BlockingQueue;Ljava/util/concurrent/ThreadFactory;)V",
             [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kTPE, "allowCoreThreadTimeOut", "(Z)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kTPE, "execute", "(Ljava/lang/Runnable;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        scheduleRunnable(j, x, jobject(a[0]));
        return JValue(0);
    });
    j.method("java/util/concurrent/AbstractExecutorService", "submit", "(Ljava/lang/Runnable;)Ljava/util/concurrent/Future;",
             [](Jni& j, Ctx& x, jobject, const auto& a) {
                 scheduleRunnable(j, x, jobject(a[0]));
                 return JValue(j.newObject("java/util/concurrent/FutureTask"));
             });
    auto submitCallable = [](Jni& j, Ctx& x, jobject, const auto& a) {
        const jobject callable = jobject(a[0]);
        JValue res = 0;
        if (callable) {
            const uint32_t mid = j.methodId("java/util/concurrent/Callable", "call", "()Ljava/lang/Object;", false);
            res = j.invoke(x, mid, callable, {});
        }
        const jobject ft = j.newObject("java/util/concurrent/FutureTask");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(ft)) { o->fields["result"] = res; o->fields["done"] = 1; }
        return JValue(ft);
    };
    j.method("java/util/concurrent/AbstractExecutorService", "submit", "(Ljava/util/concurrent/Callable;)Ljava/util/concurrent/Future;", submitCallable);
    j.method("java/util/concurrent/ExecutorService", "submit", "(Ljava/util/concurrent/Callable;)Ljava/util/concurrent/Future;", submitCallable);
    j.method("java/util/concurrent/ExecutorService", "submit", "(Ljava/lang/Runnable;)Ljava/util/concurrent/Future;",
             [](Jni& j, Ctx& x, jobject, const auto& a) {
                 scheduleRunnable(j, x, jobject(a[0]));
                 return JValue(j.newObject("java/util/concurrent/FutureTask"));
             });
    j.superclasses["java/util/concurrent/FutureTask"] = "java/util/concurrent/Future";
    for (const char* fc : {"java/util/concurrent/Future", "java/util/concurrent/FutureTask"}) {
        j.method(fc, "get", "()Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return JValue(o ? o->fields["result"] : 0);
        });
        j.method(fc, "get", "(JLjava/util/concurrent/TimeUnit;)Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return JValue(o ? o->fields["result"] : 0);
        });
        j.method(fc, "isDone", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
        j.method(fc, "isCancelled", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(fc, "cancel", "(Z)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    }
    j.method("java/util/concurrent/Executor", "execute", "(Ljava/lang/Runnable;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        scheduleRunnable(j, x, jobject(a[0]));
        return JValue(0);
    });

    // java.util.concurrent.atomic.AtomicInteger
    const std::string kAI = "java/util/concurrent/atomic/AtomicInteger";
    j.method(kAI, "<init>", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["value"] = 0;
        return JValue(0);
    });
    j.method(kAI, "<init>", "(I)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["value"] = uint32_t(a[0]);
        return JValue(0);
    });
    j.method(kAI, "get", "()I", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o ? uint32_t(o->fields["value"]) : 0u);
    });
    j.method(kAI, "set", "(I)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["value"] = uint32_t(a[0]);
        return JValue(0);
    });
    j.method(kAI, "getAndIncrement", "()I", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        if (!o) return JValue(0);
        const int32_t prev = int32_t(o->fields["value"]);
        o->fields["value"] = uint32_t(prev + 1);
        return JValue(uint32_t(prev));
    });
    j.method(kAI, "incrementAndGet", "()I", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        if (!o) return JValue(0);
        const int32_t next = int32_t(o->fields["value"]) + 1;
        o->fields["value"] = uint32_t(next);
        return JValue(uint32_t(next));
    });
    j.method(kAI, "compareAndSet", "(II)Z", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        if (!o || uint32_t(o->fields["value"]) != uint32_t(a[0])) return JValue(0);
        o->fields["value"] = uint32_t(a[1]);
        return JValue(1);
    });

    // java.util.concurrent.locks.LockSupport
    const std::string kLS = "java/util/concurrent/locks/LockSupport";
    j.method(kLS, "park", "(Ljava/lang/Object;)V", [](Jni&, Ctx&, jobject, const auto&) {
        std::this_thread::yield();
        return JValue(0);
    });
    j.method(kLS, "parkNanos", "(Ljava/lang/Object;J)V", [](Jni&, Ctx&, jobject, const auto& a) {
        const int64_t ns = int64_t(a[1]);
        if (ns > 0) restFor(GuestClock::until(std::chrono::nanoseconds(ns), std::chrono::milliseconds(10)));   // it may return early
        return JValue(0);
    });
    j.method(kLS, "unpark", "(Ljava/lang/Thread;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });

    // java.util.Locale
    const std::string kLoc = "java/util/Locale";
    auto makeLocale = [kLoc](Jni& j, const std::string& lang, const std::string& country, const std::string& variant) {
        const jobject loc = j.newObject(kLoc);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(loc)) {
            o->fields["hvm.lang"] = j.newString(lang);
            o->fields["hvm.country"] = j.newString(country);
            o->fields["hvm.variant"] = j.newString(variant);
        }
        return loc;
    };
    {
        const Loader::PhoneLanguage& phone = j.proc.phoneLanguage();
        const jobject us = makeLocale(j, "en", "US", "");
        const jobject en = makeLocale(j, "en", "", "");
        const jobject root = makeLocale(j, "", "", "");
        const jobject own = makeLocale(j, phone.androidLanguage(), phone.region, "");
        for (const auto& [name, lang, country] : std::initializer_list<std::array<const char*, 3>>{
                 {"UK", "en", "GB"}, {"CANADA", "en", "CA"}, {"CANADA_FRENCH", "fr", "CA"}, {"GERMANY", "de", "DE"},
                 {"GERMAN", "de", ""}, {"FRANCE", "fr", "FR"}, {"FRENCH", "fr", ""}, {"ITALY", "it", "IT"}, {"ITALIAN", "it", ""},
                 {"JAPAN", "ja", "JP"}, {"JAPANESE", "ja", ""}, {"KOREA", "ko", "KR"}, {"KOREAN", "ko", ""}, {"CHINA", "zh", "CN"},
                 {"PRC", "zh", "CN"}, {"TAIWAN", "zh", "TW"}, {"CHINESE", "zh", ""}, {"SIMPLIFIED_CHINESE", "zh", "CN"},
                 {"TRADITIONAL_CHINESE", "zh", "TW"}}) {
            const jobject one = makeLocale(j, lang, country, "");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(one)) o->permanent = true;
            j.staticFields[kLoc + "." + name] = one;
        }
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        for (jobject h : {us, en, root, own}) if (JObject* o = j.get(h)) o->permanent = true;
        j.staticFields[kLoc + ".US"] = us;
        j.staticFields[kLoc + ".ENGLISH"] = en;
        j.staticFields[kLoc + ".ROOT"] = root;
        j.staticFields[kLoc + ".DEFAULT"] = own;
    }
    j.method(kLoc, "<init>", "(Ljava/lang/String;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) {
            o->fields["hvm.lang"] = a[0];
            o->fields["hvm.country"] = j.newString("");
            o->fields["hvm.variant"] = j.newString("");
        }
        return JValue(0);
    });
    j.method(kLoc, "<init>", "(Ljava/lang/String;Ljava/lang/String;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) {
            o->fields["hvm.lang"] = a[0];
            o->fields["hvm.country"] = a[1];
            o->fields["hvm.variant"] = j.newString("");
        }
        return JValue(0);
    });
    j.method(kLoc, "getDefault", "()Ljava/util/Locale;", [kLoc](Jni& j, Ctx&, jobject, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        return JValue(j.staticFields[kLoc + ".DEFAULT"]);
    });
    j.method(kLoc, "getLanguage", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o && o->fields["hvm.lang"] ? o->fields["hvm.lang"] : j.newString("en"));
    });
    j.method(kLoc, "getCountry", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o && o->fields["hvm.country"] ? o->fields["hvm.country"] : j.newString(""));
    });
    j.method(kLoc, "getISO3Language", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(j.newString(Loader::language3(o ? str(j, o->fields["hvm.lang"]) : "")));
    });
    j.method(kLoc, "getISO3Country", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(j.newString(Loader::region3(o ? str(j, o->fields["hvm.country"]) : "")));
    });
    j.method(kLoc, "getVariant", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o && o->fields["hvm.variant"] ? o->fields["hvm.variant"] : j.newString(""));
    });
    j.method(kLoc, "toString", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::string l, c, v;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) {
                l = str(j, o->fields["hvm.lang"]);
                c = str(j, o->fields["hvm.country"]);
                v = str(j, o->fields["hvm.variant"]);
            }
        }
        std::string s = l;
        if (!c.empty() || !v.empty()) s += "_" + c;
        if (!v.empty()) s += "_" + v;
        return JValue(j.newString(s));
    });
    j.method(kLoc, "equals", "(Ljava/lang/Object;)Z", [](Jni& j, Ctx&, jobject self, const auto& a) {
        if (self == jobject(a[0])) return JValue(1);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* A = j.get(self), *B = j.get(jobject(a[0]));
        if (!A || !B || B->cls != "java/util/Locale") return JValue(0);
        return JValue(str(j, A->fields["hvm.lang"]) == str(j, B->fields["hvm.lang"]) &&
                      str(j, A->fields["hvm.country"]) == str(j, B->fields["hvm.country"]) &&
                      str(j, A->fields["hvm.variant"]) == str(j, B->fields["hvm.variant"]) ? 1 : 0);
    });

    // java.util.TimeZone, Date, Calendar
    j.method("java/util/TimeZone", "getTimeZone", "(Ljava/lang/String;)Ljava/util/TimeZone;", [](Jni& j, Ctx&, jobject, const auto& a) {
        const jobject tz = j.newObject("java/util/TimeZone");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(tz)) o->fields["hvm.id"] = a[0];
        return JValue(tz);
    });
    j.method("java/util/TimeZone", "getDefault", "()Ljava/util/TimeZone;", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(singleton(j, "java/util/TimeZone"));
    });
    auto nowMs = []() -> int64_t { return guestWallNowNs() / 1'000'000; };   // the player's date, or a replay's
    const std::string kDate = "java/util/Date";
    // For native code that asks Java; interpreted Java has its own (dex/CoreLang.cpp).
    j.method("java/lang/System", "currentTimeMillis", "()J", [nowMs](Jni&, Ctx&, jobject, const auto&) { return JValue(nowMs()); });
    j.method("java/lang/System", "nanoTime", "()J", [](Jni&, Ctx&, jobject, const auto&) {
        return JValue(GuestClock::nowNs());
    });
    j.method(kDate, "<init>", "()V", [nowMs](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["hvm.ms"] = uint64_t(nowMs());
        return JValue(0);
    });
    j.method(kDate, "<init>", "(J)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["hvm.ms"] = a[0];
        return JValue(0);
    });
    j.method(kDate, "getTime", "()J", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o ? o->fields["hvm.ms"] : 0ULL);
    });
    j.method(kDate, "setTime", "(J)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["hvm.ms"] = a[0];
        return JValue(0);
    });
    j.method(kDate, "after", "(Ljava/util/Date;)Z", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* A = j.get(self), *B = j.get(jobject(a[0]));
        return JValue(A && B && int64_t(A->fields["hvm.ms"]) > int64_t(B->fields["hvm.ms"]) ? 1 : 0);
    });
    const std::string kCal = "java/util/Calendar";
    j.method(kCal, "getInstance", "()Ljava/util/Calendar;", [kCal, nowMs](Jni& j, Ctx&, jobject, const auto&) {
        const jobject cal = j.newObject(kCal);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(cal)) o->fields["hvm.ms"] = uint64_t(nowMs());
        return JValue(cal);
    });
    j.method(kCal, "setTime", "(Ljava/util/Date;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* cal = j.get(self), *d = j.get(jobject(a[0]));
        if (cal && d) cal->fields["hvm.ms"] = d->fields["hvm.ms"];
        return JValue(0);
    });
    j.method(kCal, "get", "(I)I", [](Jni& j, Ctx&, jobject self, const auto& a) {
        int64_t ms = 0;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) ms = int64_t(o->fields["hvm.ms"]);
        }
        const std::time_t tt = std::time_t(ms / 1000);
        std::tm tm{};
        gmtime_r(&tt, &tm);
        switch (int32_t(a[0])) {
            case 1: return JValue(uint32_t(tm.tm_year + 1900)); // YEAR
            case 2: return JValue(uint32_t(tm.tm_mon));         // MONTH (0-based)
            case 5: return JValue(uint32_t(tm.tm_mday));        // DAY_OF_MONTH
            case 6: return JValue(uint32_t(tm.tm_yday + 1));    // DAY_OF_YEAR
            case 7: return JValue(uint32_t(tm.tm_wday + 1));    // DAY_OF_WEEK (1=Sun)
            case 11: return JValue(uint32_t(tm.tm_hour));       // HOUR_OF_DAY
            case 12: return JValue(uint32_t(tm.tm_min));        // MINUTE
            case 13: return JValue(uint32_t(tm.tm_sec));        // SECOND
            default: return JValue(0);
        }
    });

    // java.util.StringTokenizer
    const std::string kST = "java/util/StringTokenizer";
    auto tokOf = [](Jni& j, jobject self) -> std::shared_ptr<TokenizerState> {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self))
            if (auto* sp = std::any_cast<std::shared_ptr<TokenizerState>>(&o->host)) return *sp;
        return nullptr;
    };
    j.method(kST, "<init>", "(Ljava/lang/String;Ljava/lang/String;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        auto st = std::make_shared<TokenizerState>();
        st->text = str(j, a[0]);
        st->delim = str(j, a[1]);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = st;
        return JValue(0);
    });
    j.method(kST, "hasMoreTokens", "()Z", [tokOf](Jni& j, Ctx&, jobject self, const auto&) {
        auto st = tokOf(j, self);
        if (!st) return JValue(0);
        while (st->pos < st->text.size() && st->delim.find(st->text[st->pos]) != std::string::npos) ++st->pos;
        return JValue(st->pos < st->text.size() ? 1 : 0);
    });
    j.method(kST, "nextToken", "()Ljava/lang/String;", [tokOf](Jni& j, Ctx&, jobject self, const auto&) {
        auto st = tokOf(j, self);
        if (!st) return JValue(j.newString(""));
        while (st->pos < st->text.size() && st->delim.find(st->text[st->pos]) != std::string::npos) ++st->pos;
        const size_t start = st->pos;
        while (st->pos < st->text.size() && st->delim.find(st->text[st->pos]) == std::string::npos) ++st->pos;
        return JValue(j.newString(st->text.substr(start, st->pos - start)));
    });

    // java.util.BitSet
    const std::string kBS = "java/util/BitSet";
    j.method(kBS, "valueOf", "([B)Ljava/util/BitSet;", [kBS](Jni& j, Ctx&, jobject, const auto& a) {
        const jobject bs = j.newObject(kBS);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* src = j.get(jobject(a[0])), *dst = j.get(bs);
        if (src && dst) dst->data = src->data;
        return JValue(bs);
    });
    j.method(kBS, "get", "(I)Z", [](Jni& j, Ctx&, jobject self, const auto& a) {
        const int32_t idx = int32_t(a[0]);
        if (idx < 0) return JValue(0);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        if (!o) return JValue(0);
        const size_t byteIdx = size_t(idx) / 8;
        if (byteIdx >= o->data.size()) return JValue(0);
        return JValue((o->data[byteIdx] >> (idx & 7)) & 1);
    });

    // java.io.Reader / InputStreamReader / BufferedReader / StringReader
    auto readerOf = [](Jni& j, jobject self) -> std::shared_ptr<ReaderState> {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self))
            if (auto* sp = std::any_cast<std::shared_ptr<ReaderState>>(&o->host)) return *sp;
        return nullptr;
    };
    j.method("java/io/StringReader", "<init>", "(Ljava/lang/String;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        auto st = std::make_shared<ReaderState>();
        st->text = str(j, a[0]);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = st;
        return JValue(0);
    });
    auto initIsr = [](Jni& j, Ctx& x, jobject self, jobject inStream) {
        auto bytes = readAllFromInputStream(j, x, inStream);
        auto st = std::make_shared<ReaderState>();
        st->text.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = st;
    };
    j.method("java/io/InputStreamReader", "<init>", "(Ljava/io/InputStream;)V", [initIsr](Jni& j, Ctx& x, jobject self, const auto& a) {
        initIsr(j, x, self, jobject(a[0]));
        return JValue(0);
    });
    j.method("java/io/InputStreamReader", "<init>", "(Ljava/io/InputStream;Ljava/lang/String;)V", [initIsr](Jni& j, Ctx& x, jobject self, const auto& a) {
        initIsr(j, x, self, jobject(a[0]));
        return JValue(0);
    });
    auto initBr = [readerOf](Jni& j, jobject self, jobject inner) {
        auto st = readerOf(j, inner);
        if (!st) st = std::make_shared<ReaderState>();
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = st;
    };
    j.method("java/io/BufferedReader", "<init>", "(Ljava/io/Reader;)V", [initBr](Jni& j, Ctx&, jobject self, const auto& a) {
        initBr(j, self, jobject(a[0]));
        return JValue(0);
    });
    j.method("java/io/BufferedReader", "<init>", "(Ljava/io/Reader;I)V", [initBr](Jni& j, Ctx&, jobject self, const auto& a) {
        initBr(j, self, jobject(a[0]));
        return JValue(0);
    });
    j.method("java/io/BufferedReader", "readLine", "()Ljava/lang/String;", [readerOf](Jni& j, Ctx&, jobject self, const auto&) {
        auto st = readerOf(j, self);
        if (!st || st->pos >= st->text.size()) return JValue(0);
        const size_t start = st->pos;
        while (st->pos < st->text.size() && st->text[st->pos] != '\n' && st->text[st->pos] != '\r') ++st->pos;
        const std::string line = st->text.substr(start, st->pos - start);
        if (st->pos < st->text.size() && st->text[st->pos] == '\r') ++st->pos;
        if (st->pos < st->text.size() && st->text[st->pos] == '\n') ++st->pos;
        return JValue(j.newString(line));
    });
    j.method("java/io/BufferedReader", "lines", "()Ljava/util/stream/Stream;", [readerOf](Jni& j, Ctx& x, jobject self, const auto&) {
        std::vector<jobject> lines;
        if (auto st = readerOf(j, self)) {
            while (st->pos < st->text.size()) {
                const size_t start = st->pos;
                while (st->pos < st->text.size() && st->text[st->pos] != '\n' && st->text[st->pos] != '\r') ++st->pos;
                lines.push_back(j.newString(st->text.substr(start, st->pos - start)));
                if (st->pos < st->text.size() && st->text[st->pos] == '\r') ++st->pos;
                if (st->pos < st->text.size() && st->text[st->pos] == '\n') ++st->pos;
            }
        }
        const jobject arr = j.newArray('L', uint32_t(lines.size()));
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(arr)) o->refs = std::move(lines);
        }
        return j.invoke(x, j.methodId("java/util/stream/Stream", "of", "([Ljava/lang/Object;)Ljava/util/stream/Stream;", true),
                        j.classFor("java/util/stream/Stream"), {arr});
    });
    j.method("java/io/Reader", "markSupported", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/io/Reader", "read", "()I", [readerOf](Jni& j, Ctx&, jobject self, const auto&) {
        auto st = readerOf(j, self);
        if (!st || st->pos >= st->text.size()) return JValue(uint32_t(-1));
        return JValue(uint32_t(uint8_t(st->text[st->pos++])));
    });
    j.method("java/io/Reader", "read", "([C)I", [readerOf](Jni& j, Ctx&, jobject self, const auto& a) {
        auto st = readerOf(j, self);
        if (!st || st->pos >= st->text.size()) return JValue(uint32_t(-1));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* arr = j.get(jobject(a[0]));
        if (!arr) return JValue(uint32_t(-1));
        const size_t cap = arr->data.size() / 2;
        const size_t n = std::min<size_t>(cap, st->text.size() - st->pos);
        for (size_t i = 0; i < n; ++i) {
            const uint16_t ch = uint8_t(st->text[st->pos++]);
            std::memcpy(arr->data.data() + i * 2, &ch, 2);
        }
        return JValue(uint32_t(n));
    });
    j.method("java/io/Reader", "read", "([CII)I", [readerOf](Jni& j, Ctx&, jobject self, const auto& a) {
        auto st = readerOf(j, self);
        if (!st || st->pos >= st->text.size()) return JValue(uint32_t(-1));
        const uint32_t off = uint32_t(int32_t(a[1])), len = uint32_t(int32_t(a[2]));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* arr = j.get(jobject(a[0]));
        if (!arr) return JValue(uint32_t(-1));
        const size_t cap = arr->data.size() / 2;
        if (size_t(off) + len > cap) return JValue(uint32_t(-1));
        const size_t n = std::min<size_t>(len, st->text.size() - st->pos);
        for (size_t i = 0; i < n; ++i) {
            const uint16_t ch = uint8_t(st->text[st->pos++]);
            std::memcpy(arr->data.data() + (off + i) * 2, &ch, 2);
        }
        return JValue(uint32_t(n));
    });
    j.method("java/io/Reader", "close", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });

    // java.io.Writer / OutputStreamWriter / BufferedWriter / StringWriter / PrintWriter / PrintStream
    auto writerOf = [](Jni& j, jobject self) -> std::shared_ptr<WriterState> {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self))
            if (auto* sp = std::any_cast<std::shared_ptr<WriterState>>(&o->host)) return *sp;
        return nullptr;
    };
    j.method("java/io/StringWriter", "<init>", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = std::make_shared<WriterState>();
        return JValue(0);
    });
    j.method("java/io/StringWriter", "toString", "()Ljava/lang/String;", [writerOf](Jni& j, Ctx&, jobject self, const auto&) {
        auto st = writerOf(j, self);
        return JValue(j.newString(st ? st->buf : ""));
    });
    j.method("java/io/StringWriter", "getBuffer", "()Ljava/lang/StringBuffer;", [writerOf](Jni& j, Ctx&, jobject self, const auto&) {
        auto st = writerOf(j, self);
        jobject sb = j.newObject("java/lang/StringBuffer");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(sb)) o->str = st ? st->buf : "";
        return JValue(sb);
    });
    j.method("java/io/OutputStreamWriter", "<init>", "(Ljava/io/OutputStream;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        auto st = std::make_shared<WriterState>();
        st->wrapped = jobject(a[0]);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = st;
        return JValue(0);
    });
    for (const char* wcls : {"java/io/BufferedWriter", "java/io/PrintWriter"}) {
        j.method(wcls, "<init>", "(Ljava/io/Writer;)V", [writerOf](Jni& j, Ctx&, jobject self, const auto& a) {
            auto st = writerOf(j, jobject(a[0]));
            if (!st) st = std::make_shared<WriterState>();
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->host = st;
            return JValue(0);
        });
    }
    auto flushWriter = [writerOf](Jni& j, Ctx& x, jobject self) {
        auto st = writerOf(j, self);
        if (st && st->wrapped && !st->buf.empty()) {
            writeBytesToOutputStream(j, x, st->wrapped, reinterpret_cast<const uint8_t*>(st->buf.data()), st->buf.size());
            st->buf.clear();
        }
    };
    j.method("java/io/Writer", "write", "(I)V", [writerOf](Jni& j, Ctx&, jobject self, const auto& a) {
        if (auto st = writerOf(j, self)) st->buf.push_back(char(a[0] & 0xff));
        return JValue(0);
    });
    j.method("java/io/Writer", "write", "(Ljava/lang/String;)V", [writerOf](Jni& j, Ctx&, jobject self, const auto& a) {
        if (auto st = writerOf(j, self)) st->buf += str(j, a[0]);
        return JValue(0);
    });
    j.method("java/io/Writer", "write", "(Ljava/lang/String;II)V", [writerOf](Jni& j, Ctx&, jobject self, const auto& a) {
        if (auto st = writerOf(j, self)) {
            const std::string s = str(j, a[0]);
            const size_t off = size_t(std::max<int32_t>(0, int32_t(a[1])));
            const size_t len = size_t(std::max<int32_t>(0, int32_t(a[2])));
            if (off < s.size()) st->buf += s.substr(off, len);
        }
        return JValue(0);
    });
    j.method("java/io/Writer", "flush", "()V", [flushWriter](Jni& j, Ctx& x, jobject self, const auto&) {
        flushWriter(j, x, self);
        return JValue(0);
    });
    j.method("java/io/Writer", "close", "()V", [flushWriter, writerOf](Jni& j, Ctx& x, jobject self, const auto&) {
        flushWriter(j, x, self);
        if (auto st = writerOf(j, self); st && st->wrapped) {
            j.invoke(x, j.methodId("java/io/OutputStream", "close", "()V", false), st->wrapped, {});
        }
        return JValue(0);
    });
    j.method("java/io/PrintStream", "println", "(Ljava/lang/String;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/io/PrintStream", "println", "(I)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/io/PrintStream", "println", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/io/PrintStream", "print", "(Ljava/lang/String;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });

    // java.io.DataInputStream & DataOutputStream (big-endian per java.io.DataInput/DataOutput spec)
    const std::string kDIS = "java/io/DataInputStream";
    j.method(kDIS, "<init>", "(Ljava/io/InputStream;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["hvm.in"] = a[0];
        return JValue(0);
    });
    auto disInner = [](Jni& j, jobject self) -> jobject {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return o ? jobject(o->fields["hvm.in"]) : 0;
    };
    j.method(kDIS, "read", "()I", [disInner](Jni& j, Ctx& x, jobject self, const auto&) {
        return JValue(uint32_t(readByteFromInputStream(j, x, disInner(j, self))));
    });
    j.method(kDIS, "read", "([B)I", [disInner](Jni& j, Ctx& x, jobject self, const auto& a) {
        const jobject in = disInner(j, self);
        uint32_t len = 0;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* arr = j.get(jobject(a[0]))) len = uint32_t(arr->data.size());
        }
        return j.invoke(x, j.methodId("java/io/InputStream", "read", "([BII)I", false), in, {a[0], 0, len});
    });
    j.method(kDIS, "read", "([BII)I", [disInner](Jni& j, Ctx& x, jobject self, const auto& a) {
        return j.invoke(x, j.methodId("java/io/InputStream", "read", "([BII)I", false), disInner(j, self), a);
    });
    auto disReadN = [disInner](Jni& j, Ctx& x, jobject self, uint8_t* dst, size_t n) {
        const jobject in = disInner(j, self);
        for (size_t i = 0; i < n; ++i) {
            const int32_t b = readByteFromInputStream(j, x, in);
            dst[i] = b < 0 ? 0 : uint8_t(b & 0xff);
        }
    };
    for (const char* cls : {"java/io/DataInputStream", "java/io/DataInput"}) {
        j.method(cls, "readBoolean", "()Z", [disReadN](Jni& j, Ctx& x, jobject self, const auto&) {
            uint8_t b = 0; disReadN(j, x, self, &b, 1); return JValue(b ? 1 : 0);
        });
        j.method(cls, "readByte", "()B", [disReadN](Jni& j, Ctx& x, jobject self, const auto&) {
            uint8_t b = 0; disReadN(j, x, self, &b, 1); return JValue(uint32_t(int32_t(int8_t(b))));
        });
        j.method(cls, "readUnsignedByte", "()I", [disReadN](Jni& j, Ctx& x, jobject self, const auto&) {
            uint8_t b = 0; disReadN(j, x, self, &b, 1); return JValue(uint32_t(b));
        });
        j.method(cls, "readShort", "()S", [disReadN](Jni& j, Ctx& x, jobject self, const auto&) {
            uint8_t b[2]{}; disReadN(j, x, self, b, 2);
            return JValue(uint32_t(int32_t(int16_t((uint16_t(b[0]) << 8) | b[1]))));
        });
        j.method(cls, "readUnsignedShort", "()I", [disReadN](Jni& j, Ctx& x, jobject self, const auto&) {
            uint8_t b[2]{}; disReadN(j, x, self, b, 2);
            return JValue((uint32_t(b[0]) << 8) | b[1]);
        });
        j.method(cls, "readChar", "()C", [disReadN](Jni& j, Ctx& x, jobject self, const auto&) {
            uint8_t b[2]{}; disReadN(j, x, self, b, 2);
            return JValue((uint32_t(b[0]) << 8) | b[1]);
        });
        j.method(cls, "readInt", "()I", [disReadN](Jni& j, Ctx& x, jobject self, const auto&) {
            uint8_t b[4]{}; disReadN(j, x, self, b, 4);
            return JValue((uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) | (uint32_t(b[2]) << 8) | b[3]);
        });
        j.method(cls, "readFloat", "()F", [disReadN](Jni& j, Ctx& x, jobject self, const auto&) {
            uint8_t b[4]{}; disReadN(j, x, self, b, 4);
            return JValue((uint32_t(b[0]) << 24) | (uint32_t(b[1]) << 16) | (uint32_t(b[2]) << 8) | b[3]);
        });
        j.method(cls, "readLong", "()J", [disReadN](Jni& j, Ctx& x, jobject self, const auto&) {
            uint8_t b[8]{}; disReadN(j, x, self, b, 8);
            uint64_t v = 0; for (int i = 0; i < 8; ++i) v = (v << 8) | b[i];
            return JValue(v);
        });
        j.method(cls, "readDouble", "()D", [disReadN](Jni& j, Ctx& x, jobject self, const auto&) {
            uint8_t b[8]{}; disReadN(j, x, self, b, 8);
            uint64_t v = 0; for (int i = 0; i < 8; ++i) v = (v << 8) | b[i];
            return JValue(v);
        });
        j.method(cls, "readUTF", "()Ljava/lang/String;", [disReadN](Jni& j, Ctx& x, jobject self, const auto&) {
            uint8_t hdr[2]{}; disReadN(j, x, self, hdr, 2);
            const size_t n = (size_t(hdr[0]) << 8) | hdr[1];
            std::string s(n, '\0');
            if (n) disReadN(j, x, self, reinterpret_cast<uint8_t*>(s.data()), n);
            return JValue(j.newString(s));
        });
        j.method(cls, "readFully", "([B)V", [disInner](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject in = disInner(j, self);
            uint32_t len = 0;
            { std::lock_guard<std::recursive_mutex> lk(j.mu); if (JObject* arr = j.get(jobject(a[0]))) len = uint32_t(arr->data.size()); }
            uint32_t got = 0;
            const uint32_t mid = j.methodId("java/io/InputStream", "read", "([BII)I", false);
            while (got < len) {
                const int32_t n = int32_t(j.invoke(x, mid, in, {a[0], got, len - got}));
                if (n <= 0) break;
                got += uint32_t(n);
            }
            return JValue(0);
        });
        j.method(cls, "readFully", "([BII)V", [disInner](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject in = disInner(j, self);
            const uint32_t off = uint32_t(int32_t(a[1])), len = uint32_t(int32_t(a[2]));
            uint32_t got = 0;
            const uint32_t mid = j.methodId("java/io/InputStream", "read", "([BII)I", false);
            while (got < len) {
                const int32_t n = int32_t(j.invoke(x, mid, in, {a[0], off + got, len - got}));
                if (n <= 0) break;
                got += uint32_t(n);
            }
            return JValue(0);
        });
        j.method(cls, "skipBytes", "(I)I", [disInner](Jni& j, Ctx& x, jobject self, const auto& a) {
            const int32_t n = std::max<int32_t>(0, int32_t(a[0]));
            const jobject in = disInner(j, self);
            int32_t skipped = 0;
            for (; skipped < n; ++skipped) if (readByteFromInputStream(j, x, in) < 0) break;
            return JValue(uint32_t(skipped));
        });
    }
    j.method(kDIS, "close", "()V", [disInner](Jni& j, Ctx& x, jobject self, const auto&) {
        if (const jobject in = disInner(j, self))
            j.invoke(x, j.methodId("java/io/InputStream", "close", "()V", false), in, {});
        return JValue(0);
    });

    const std::string kDOS = "java/io/DataOutputStream";
    j.superclasses["java/io/DataOutput"] = "java/lang/Object";
    j.method(kDOS, "<init>", "(Ljava/io/OutputStream;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["hvm.out"] = a[0];
        return JValue(0);
    });
    auto dosInner = [](Jni& j, jobject self) -> jobject {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return o ? jobject(o->fields["hvm.out"]) : 0;
    };
    for (const char* cls : {"java/io/DataOutputStream", "java/io/DataOutput"}) {
        j.method(cls, "writeInt", "(I)V", [dosInner](Jni& j, Ctx& x, jobject self, const auto& a) {
            const uint32_t v = uint32_t(a[0]);
            const uint8_t buf[4] = {uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)};
            writeBytesToOutputStream(j, x, dosInner(j, self), buf, 4);
            return JValue(0);
        });
        j.method(cls, "writeBoolean", "(Z)V", [dosInner](Jni& j, Ctx& x, jobject self, const auto& a) {
            const uint8_t b = (a[0] & 1) ? 1 : 0;
            writeBytesToOutputStream(j, x, dosInner(j, self), &b, 1);
            return JValue(0);
        });
        j.method(cls, "writeByte", "(I)V", [dosInner](Jni& j, Ctx& x, jobject self, const auto& a) {
            const uint8_t b = uint8_t(a[0]);
            writeBytesToOutputStream(j, x, dosInner(j, self), &b, 1);
            return JValue(0);
        });
        j.method(cls, "writeShort", "(I)V", [dosInner](Jni& j, Ctx& x, jobject self, const auto& a) {
            const uint16_t v = uint16_t(a[0]);
            const uint8_t buf[2] = {uint8_t(v >> 8), uint8_t(v)};
            writeBytesToOutputStream(j, x, dosInner(j, self), buf, 2);
            return JValue(0);
        });
    }
    j.method(kDOS, "writeLong", "(J)V", [dosInner](Jni& j, Ctx& x, jobject self, const auto& a) {
        const uint64_t v = a[0];
        const uint8_t buf[8] = {
            uint8_t(v >> 56), uint8_t(v >> 48), uint8_t(v >> 40), uint8_t(v >> 32),
            uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v),
        };
        writeBytesToOutputStream(j, x, dosInner(j, self), buf, 8);
        return JValue(0);
    });
    j.method(kDOS, "close", "()V", [dosInner](Jni& j, Ctx& x, jobject self, const auto&) {
        if (const jobject out = dosInner(j, self))
            j.invoke(x, j.methodId("java/io/OutputStream", "close", "()V", false), out, {});
        return JValue(0);
    });

    // java.util.zip.CRC32, Inflater, Deflater, InflaterInputStream, GZIPInputStream, DeflaterOutputStream, GZIPOutputStream
    const std::string kCRC = "java/util/zip/CRC32";
    j.method(kCRC, "<init>", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["hvm.crc"] = uint64_t(::crc32(0L, Z_NULL, 0));
        return JValue(0);
    });
    j.method(kCRC, "update", "([BII)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self), *arr = j.get(jobject(a[0]));
        const uint32_t off = uint32_t(int32_t(a[1])), len = uint32_t(int32_t(a[2]));
        if (o && arr && size_t(off) + len <= arr->data.size()) {
            o->fields["hvm.crc"] = uint64_t(::crc32(uLong(o->fields["hvm.crc"]), arr->data.data() + off, uInt(len)));
        }
        return JValue(0);
    });
    j.method(kCRC, "getValue", "()J", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o ? (o->fields["hvm.crc"] & 0xffffffffULL) : 0ULL);
    });

    const std::string kInf = "java/util/zip/Inflater";
    auto infOf = [](Jni& j, jobject self) -> std::shared_ptr<InflaterState> {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self))
            if (auto* sp = std::any_cast<std::shared_ptr<InflaterState>>(&o->host)) return *sp;
        return nullptr;
    };
    j.method(kInf, "<init>", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
        auto st = std::make_shared<InflaterState>();
        st->initialized = (inflateInit(&st->zs) == Z_OK);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = st;
        return JValue(0);
    });
    j.method(kInf, "setInput", "([BII)V", [infOf](Jni& j, Ctx&, jobject self, const auto& a) {
        auto st = infOf(j, self);
        if (!st) return JValue(0);
        const uint32_t off = uint32_t(int32_t(a[1])), len = uint32_t(int32_t(a[2]));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* arr = j.get(jobject(a[0])); arr && size_t(off) + len <= arr->data.size()) {
            st->input.assign(arr->data.begin() + off, arr->data.begin() + off + len);
            st->zs.next_in = st->input.data();
            st->zs.avail_in = uInt(st->input.size());
        }
        return JValue(0);
    });
    j.method(kInf, "inflate", "([BII)I", [infOf](Jni& j, Ctx&, jobject self, const auto& a) {
        auto st = infOf(j, self);
        if (!st || !st->initialized || st->finished) return JValue(0);
        const uint32_t off = uint32_t(int32_t(a[1])), len = uint32_t(int32_t(a[2]));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* arr = j.get(jobject(a[0]));
        if (!arr || size_t(off) + len > arr->data.size()) return JValue(0);
        st->zs.next_out = arr->data.data() + off;
        st->zs.avail_out = uInt(len);
        const int rc = inflate(&st->zs, Z_NO_FLUSH);
        if (rc == Z_STREAM_END) st->finished = true;
        return JValue(uint32_t(len - st->zs.avail_out));
    });
    j.method(kInf, "finished", "()Z", [infOf](Jni& j, Ctx&, jobject self, const auto&) {
        auto st = infOf(j, self);
        return JValue(st && st->finished ? 1 : 0);
    });
    j.method(kInf, "needsDictionary", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kInf, "end", "()V", [infOf](Jni& j, Ctx&, jobject self, const auto&) {
        if (auto st = infOf(j, self); st && st->initialized) {
            inflateEnd(&st->zs);
            st->initialized = false;
        }
        return JValue(0);
    });

    const std::string kDef = "java/util/zip/Deflater";
    j.method(kDef, "<init>", "(I)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        auto st = std::make_shared<DeflaterState>();
        st->level = int32_t(a[0]);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = st;
        return JValue(0);
    });
    j.method(kDef, "end", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });

    auto zipInOf = [](Jni& j, jobject self) -> std::shared_ptr<ZipInState> {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self))
            if (auto* sp = std::any_cast<std::shared_ptr<ZipInState>>(&o->host)) return *sp;
        return nullptr;
    };
    auto initZipIn = [](Jni& j, Ctx& x, jobject self, jobject inStream, int windowBits) {
        auto raw = readAllFromInputStream(j, x, inStream);
        auto st = std::make_shared<ZipInState>();
        st->data = decompressZlib(raw, windowBits);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = st;
    };
    j.method("java/util/zip/InflaterInputStream", "<init>", "(Ljava/io/InputStream;)V", [initZipIn](Jni& j, Ctx& x, jobject self, const auto& a) {
        initZipIn(j, x, self, jobject(a[0]), 15);
        return JValue(0);
    });
    j.method("java/util/zip/GZIPInputStream", "<init>", "(Ljava/io/InputStream;)V", [initZipIn](Jni& j, Ctx& x, jobject self, const auto& a) {
        initZipIn(j, x, self, jobject(a[0]), 15 + 32);
        return JValue(0);
    });
    j.method("java/util/zip/GZIPInputStream", "<init>", "(Ljava/io/InputStream;I)V", [initZipIn](Jni& j, Ctx& x, jobject self, const auto& a) {
        initZipIn(j, x, self, jobject(a[0]), 15 + 32);
        return JValue(0);
    });
    j.method("java/util/zip/InflaterInputStream", "read", "()I", [zipInOf](Jni& j, Ctx&, jobject self, const auto&) {
        auto st = zipInOf(j, self);
        if (!st || st->pos >= st->data.size()) return JValue(uint32_t(-1));
        return JValue(uint32_t(st->data[st->pos++]));
    });
    j.method("java/util/zip/InflaterInputStream", "read", "([BII)I", [zipInOf](Jni& j, Ctx&, jobject self, const auto& a) {
        auto st = zipInOf(j, self);
        if (!st || st->pos >= st->data.size()) return JValue(uint32_t(-1));
        const uint32_t off = uint32_t(int32_t(a[1])), len = uint32_t(int32_t(a[2]));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* arr = j.get(jobject(a[0]));
        if (!arr || size_t(off) + len > arr->data.size()) return JValue(uint32_t(-1));
        const size_t n = std::min<size_t>(len, st->data.size() - st->pos);
        if (n) std::memcpy(arr->data.data() + off, st->data.data() + st->pos, n);
        st->pos += n;
        return JValue(uint32_t(n));
    });
    j.method("java/util/zip/InflaterInputStream", "close", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });

    auto zipOutOf = [](Jni& j, jobject self) -> std::shared_ptr<ZipOutState> {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self))
            if (auto* sp = std::any_cast<std::shared_ptr<ZipOutState>>(&o->host)) return *sp;
        return nullptr;
    };
    j.method("java/util/zip/DeflaterOutputStream", "<init>", "(Ljava/io/OutputStream;Ljava/util/zip/Deflater;)V",
             [](Jni& j, Ctx&, jobject self, const auto& a) {
                 auto st = std::make_shared<ZipOutState>();
                 st->outStream = jobject(a[0]);
                 st->gzip = false;
                 std::lock_guard<std::recursive_mutex> lk(j.mu);
                 if (JObject* o = j.get(self)) o->host = st;
                 return JValue(0);
             });
    j.method("java/util/zip/GZIPOutputStream", "<init>", "(Ljava/io/OutputStream;I)V",
             [](Jni& j, Ctx&, jobject self, const auto& a) {
                 auto st = std::make_shared<ZipOutState>();
                 st->outStream = jobject(a[0]);
                 st->gzip = true;
                 std::lock_guard<std::recursive_mutex> lk(j.mu);
                 if (JObject* o = j.get(self)) o->host = st;
                 return JValue(0);
             });
    j.method("java/util/zip/DeflaterOutputStream", "write", "([B)V", [zipOutOf](Jni& j, Ctx&, jobject self, const auto& a) {
        auto st = zipOutOf(j, self);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (st) if (JObject* arr = j.get(jobject(a[0]))) st->raw.insert(st->raw.end(), arr->data.begin(), arr->data.end());
        return JValue(0);
    });
    j.method("java/util/zip/DeflaterOutputStream", "write", "([BII)V", [zipOutOf](Jni& j, Ctx&, jobject self, const auto& a) {
        auto st = zipOutOf(j, self);
        const uint32_t off = uint32_t(int32_t(a[1])), len = uint32_t(int32_t(a[2]));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (st) if (JObject* arr = j.get(jobject(a[0])); arr && size_t(off) + len <= arr->data.size())
            st->raw.insert(st->raw.end(), arr->data.begin() + off, arr->data.begin() + off + len);
        return JValue(0);
    });
    j.method("java/util/zip/DeflaterOutputStream", "close", "()V", [zipOutOf](Jni& j, Ctx& x, jobject self, const auto&) {
        auto st = zipOutOf(j, self);
        if (st && !st->closed) {
            st->closed = true;
            auto compressed = compressZlib(st->raw, st->gzip ? (15 + 16) : 15, Z_DEFAULT_COMPRESSION);
            if (st->outStream) {
                writeBytesToOutputStream(j, x, st->outStream, compressed.data(), compressed.size());
                j.invoke(x, j.methodId("java/io/OutputStream", "close", "()V", false), st->outStream, {});
            }
        }
        return JValue(0);
    });

    // java.text.* formatting helpers
    j.method("java/text/DecimalFormatSymbols", "getInstance", "(Ljava/util/Locale;)Ljava/text/DecimalFormatSymbols;",
             [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newObject("java/text/DecimalFormatSymbols")); });
    j.method("java/text/DecimalFormat", "<init>", "(Ljava/lang/String;Ljava/text/DecimalFormatSymbols;)V",
             [](Jni& j, Ctx&, jobject self, const auto& a) {
                 std::lock_guard<std::recursive_mutex> lk(j.mu);
                 if (JObject* o = j.get(self)) o->fields["hvm.pat"] = a[0];
                 return JValue(0);
             });
    for (const char* m : {"getInstance", "getNumberInstance", "getIntegerInstance", "getPercentInstance"}) {
        j.method("java/text/NumberFormat", m, "()Ljava/text/NumberFormat;",
                 [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newObject("java/text/NumberFormat")); });
        j.method("java/text/NumberFormat", m, "(Ljava/util/Locale;)Ljava/text/NumberFormat;",
                 [](Jni& j, Ctx&, jobject, const auto&) { return JValue(j.newObject("java/text/NumberFormat")); });
    }
    j.method("java/text/NumberFormat", "format", "(J)Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto& a) {
        return JValue(j.newString(std::to_string(int64_t(a[0]))));
    });
    j.method("java/text/NumberFormat", "format", "(D)Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto& a) {
        double v = 0;
        std::memcpy(&v, &a[0], sizeof(v));
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.2f", v);
        return JValue(j.newString(buf));
    });
    j.method("java/text/SimpleDateFormat", "<init>", "(Ljava/lang/String;Ljava/util/Locale;)V",
             [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/text/DateFormat", "setTimeZone", "(Ljava/util/TimeZone;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/text/DateFormat", "format", "(Ljava/util/Date;)Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newString("1970-01-01"));
    });
    j.method("java/text/DateFormat", "parse", "(Ljava/lang/String;)Ljava/util/Date;", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newObject("java/util/Date"));
    });
    j.method("java/text/MessageFormat", "<init>", "(Ljava/lang/String;Ljava/util/Locale;)V",
             [](Jni& j, Ctx&, jobject self, const auto& a) {
                 std::lock_guard<std::recursive_mutex> lk(j.mu);
                 if (JObject* o = j.get(self)) o->fields["hvm.pat"] = a[0];
                 return JValue(0);
             });
    j.method("java/text/Format", "format", "(Ljava/lang/Object;)Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        if (o && o->fields["hvm.pat"]) return JValue(o->fields["hvm.pat"]);
        return JValue(j.newString(""));
    });

    // java.net.* offline-safe URLConnection
    j.method("java/net/URL", "<init>", "(Ljava/lang/String;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["hvm.url"] = a[0];
        return JValue(0);
    });
    j.method("java/net/URL", "openConnection", "()Ljava/net/URLConnection;", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newObject("java/net/HttpURLConnection"));
    });
    j.method("java/net/URL", "openStream", "()Ljava/io/InputStream;", [](Jni& j, Ctx& x, jobject self, const auto&) {
        std::string gp;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) {
                if (o->fields["hvm.path"]) gp = j.string(jobject(o->fields["hvm.path"]));
                else if (o->fields["hvm.url"]) {
                    std::string u = j.string(jobject(o->fields["hvm.url"]));
                    if (u.rfind("file://", 0) == 0) gp = u.substr(7);
                }
            }
        }
        if (gp.empty()) return JValue(0);
        const jobject is = j.newObject("java/io/FileInputStream");
        j.invoke(x, j.methodId("java/io/FileInputStream", "<init>", "(Ljava/lang/String;)V", false), is, {j.newString(gp)});
        return JValue(is);
    });
    for (const char* m : {"getPath", "getFile"}) {
        j.method("java/net/URL", m, "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self); o && o->fields["hvm.path"]) return JValue(o->fields["hvm.path"]);
            return JValue(j.newString(""));
        });
    }
    j.method("java/net/URL", "getProtocol", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self); o && o->fields["hvm.path"]) return JValue(j.newString("file"));
        return JValue(j.newString("http"));
    });
    for (const char* m : {"toString", "toExternalForm"}) {
        j.method("java/net/URL", m, "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self); o && o->fields["hvm.url"]) return JValue(o->fields["hvm.url"]);
            return JValue(j.newString(""));
        });
    }
    {
        const std::string kUri = "java/net/URI";
        j.superclasses[kUri] = "java/lang/Object";
        auto makeUri = [](Jni& j, const std::string& raw) -> jobject {
            const jobject u = j.newObject("java/net/URI");
            std::string scheme, path = raw;
            if (auto p = raw.find("://"); p != std::string::npos) {
                scheme = raw.substr(0, p);
                path = raw.substr(p + 3);
            } else if (auto c = raw.find(':'); c != std::string::npos) {
                scheme = raw.substr(0, c);
                path = raw.substr(c + 1);
            }
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(u)) {
                o->fields["hvm.uri"] = j.newString(raw);
                o->fields["hvm.scheme"] = j.newString(scheme);
                o->fields["hvm.path"] = j.newString(path);
            }
            return u;
        };
        j.method(kUri, "<init>", "(Ljava/lang/String;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
            const std::string raw = str(j, a[0]);
            std::string scheme, path = raw;
            if (auto p = raw.find("://"); p != std::string::npos) { scheme = raw.substr(0, p); path = raw.substr(p + 3); }
            else if (auto c = raw.find(':'); c != std::string::npos) { scheme = raw.substr(0, c); path = raw.substr(c + 1); }
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) {
                o->fields["hvm.uri"] = a[0];
                o->fields["hvm.scheme"] = j.newString(scheme);
                o->fields["hvm.path"] = j.newString(path);
            }
            return JValue(0);
        });
        j.method(kUri, "create", "(Ljava/lang/String;)Ljava/net/URI;", [makeUri](Jni& j, Ctx&, jobject, const auto& a) {
            return JValue(makeUri(j, str(j, a[0])));
        });
        j.method(kUri, "getScheme", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return JValue(o && o->fields["hvm.scheme"] ? o->fields["hvm.scheme"] : 0);
        });
        for (const char* m : {"getPath", "getRawPath", "getSchemeSpecificPart", "getRawSchemeSpecificPart"}) {
            j.method(kUri, m, "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                JObject* o = j.get(self);
                return JValue(o && o->fields["hvm.path"] ? o->fields["hvm.path"] : j.newString(""));
            });
        }
        for (const char* m : {"toString", "toASCIIString"}) {
            j.method(kUri, m, "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                JObject* o = j.get(self);
                return JValue(o && o->fields["hvm.uri"] ? o->fields["hvm.uri"] : j.newString(""));
            });
        }
        j.method(kUri, "normalize", "()Ljava/net/URI;", [](Jni&, Ctx&, jobject self, const auto&) { return JValue(self); });
        j.method(kUri, "toURL", "()Ljava/net/URL;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            const jobject u = j.newObject("java/net/URL");
            if (JObject* src = j.get(self)) {
                if (JObject* dst = j.get(u)) {
                    dst->fields["hvm.url"] = src->fields["hvm.uri"];
                    dst->fields["hvm.path"] = src->fields["hvm.path"];
                }
            }
            return JValue(u);
        });
        j.method("java/net/URL", "toURI", "()Ljava/net/URI;", [makeUri](Jni& j, Ctx&, jobject self, const auto&) {
            std::string raw;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self); o && o->fields["hvm.url"]) raw = j.string(jobject(o->fields["hvm.url"]));
            }
            return JValue(makeUri(j, raw));
        });
    }
    j.method("java/net/URLConnection", "addRequestProperty", "(Ljava/lang/String;Ljava/lang/String;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/net/URLConnection", "setConnectTimeout", "(I)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/net/URLConnection", "setReadTimeout", "(I)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/net/URLConnection", "setDoInput", "(Z)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/net/URLConnection", "setDoOutput", "(Z)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/net/URLConnection", "connect", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/net/URLConnection", "getInputStream", "()Ljava/io/InputStream;", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newObject("java/io/ByteArrayInputStream"));
    });
    j.method("java/net/HttpURLConnection", "setFollowRedirects", "(Z)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/net/HttpURLConnection", "setRequestMethod", "(Ljava/lang/String;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/net/HttpURLConnection", "getResponseCode", "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(503); });
    j.method("java/net/HttpURLConnection", "getErrorStream", "()Ljava/io/InputStream;", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newObject("java/io/ByteArrayInputStream"));
    });
    j.method("java/net/HttpURLConnection", "disconnect", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });

    // java.lang.Class and java.lang.reflect.*
    j.superclasses["java/lang/reflect/Constructor"] = "java/lang/reflect/AccessibleObject";
    j.superclasses["java/lang/reflect/Method"] = "java/lang/reflect/AccessibleObject";
    j.superclasses["java/lang/reflect/Field"] = "java/lang/reflect/AccessibleObject";

    auto classTarget = [](Jni& j, jobject clsObj) -> std::string {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(clsObj)) return o->cls;
        return {};
    };
    auto toDescriptor = [](const std::string& internal) -> std::string {
        if (internal.empty()) return "Ljava/lang/Object;";
        if (internal[0] == '[') return internal;
        if (internal == "boolean" || internal == "Z") return "Z";
        if (internal == "byte" || internal == "B") return "B";
        if (internal == "char" || internal == "C") return "C";
        if (internal == "short" || internal == "S") return "S";
        if (internal == "int" || internal == "I") return "I";
        if (internal == "long" || internal == "J") return "J";
        if (internal == "float" || internal == "F") return "F";
        if (internal == "double" || internal == "D") return "D";
        if (internal == "void" || internal == "V") return "V";
        return "L" + internal + ";";
    };
    const std::string kCls = "java/lang/Class";
    j.method(kCls, "forName", "(Ljava/lang/String;ZLjava/lang/ClassLoader;)Ljava/lang/Class;", [](Jni& j, Ctx&, jobject, const auto& a) {
        std::string nm = str(j, a[0]);
        std::replace(nm.begin(), nm.end(), '.', '/');
        return JValue(j.classFor(nm));
    });
    j.method(kCls, "getSimpleName", "()Ljava/lang/String;", [classTarget](Jni& j, Ctx&, jobject self, const auto&) {
        std::string nm = classTarget(j, self);
        const auto dollar = nm.rfind('$');
        const auto slash = nm.rfind('/');
        const auto cut = (dollar != std::string::npos && (slash == std::string::npos || dollar > slash)) ? dollar : slash;
        if (cut != std::string::npos) nm = nm.substr(cut + 1);
        return JValue(j.newString(nm));
    });
    j.method(kCls, "getSuperclass", "()Ljava/lang/Class;", [classTarget](Jni& j, Ctx& x, jobject self, const auto&) {
        const std::string nm = classTarget(j, self);
        if (nm.empty() || nm == "java/lang/Object") return JValue(0);
        std::string sup;
        uint32_t flags = 0;
        if (Dex::classInfoFromJni(x.proc, nm, sup, flags)) {
            if (flags & 0x200) return JValue(0); // interface
            return JValue(sup.empty() ? 0 : j.classFor(sup));
        }
        const std::string jsup = j.superOf(nm);
        return JValue(jsup.empty() ? j.classFor("java/lang/Object") : j.classFor(jsup));
    });
    j.method(kCls, "isArray", "()Z", [classTarget](Jni& j, Ctx&, jobject self, const auto&) {
        const std::string nm = classTarget(j, self);
        return JValue(!nm.empty() && nm[0] == '[' ? 1 : 0);
    });
    j.method(kCls, "getComponentType", "()Ljava/lang/Class;", [classTarget](Jni& j, Ctx&, jobject self, const auto&) {
        const std::string nm = classTarget(j, self);
        if (nm.size() < 2 || nm[0] != '[') return JValue(0);
        std::string comp = nm.substr(1);
        if (comp.size() > 2 && comp.front() == 'L' && comp.back() == ';') comp = comp.substr(1, comp.size() - 2);
        return JValue(j.classFor(comp));
    });
    j.method(kCls, "isInterface", "()Z", [classTarget](Jni& j, Ctx& x, jobject self, const auto&) {
        std::string sup;
        uint32_t flags = 0;
        if (Dex::classInfoFromJni(x.proc, classTarget(j, self), sup, flags)) return JValue((flags & 0x200) ? 1 : 0);
        return JValue(0);
    });
    j.method(kCls, "isMemberClass", "()Z", [classTarget](Jni& j, Ctx&, jobject self, const auto&) {
        return JValue(classTarget(j, self).find('$') != std::string::npos ? 1 : 0);
    });
    j.method(kCls, "isAnonymousClass", "()Z", [classTarget](Jni& j, Ctx&, jobject self, const auto&) {
        const std::string nm = classTarget(j, self);
        const auto p = nm.rfind('$');
        return JValue(p != std::string::npos && p + 1 < nm.size() && nm[p + 1] >= '0' && nm[p + 1] <= '9' ? 1 : 0);
    });
    j.method(kCls, "isLocalClass", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kCls, "isPrimitive", "()Z", [classTarget](Jni& j, Ctx&, jobject self, const auto&) {
        const std::string nm = classTarget(j, self);
        return JValue((nm == "boolean" || nm == "byte" || nm == "char" || nm == "short" ||
                       nm == "int" || nm == "long" || nm == "float" || nm == "double" || nm == "void") ? 1 : 0);
    });
    j.method(kCls, "isEnum", "()Z", [classTarget](Jni& j, Ctx& x, jobject self, const auto&) {
        std::string sup; uint32_t flags = 0;
        if (Dex::classInfoFromJni(x.proc, classTarget(j, self), sup, flags)) return JValue((flags & 0x4000) ? 1 : 0);
        return JValue(0);
    });
    j.method(kCls, "isAnnotation", "()Z", [classTarget](Jni& j, Ctx& x, jobject self, const auto&) {
        std::string sup; uint32_t flags = 0;
        if (Dex::classInfoFromJni(x.proc, classTarget(j, self), sup, flags)) return JValue((flags & 0x2000) ? 1 : 0);
        return JValue(0);
    });
    j.method(kCls, "isSynthetic", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(kCls, "getModifiers", "()I", [classTarget](Jni& j, Ctx& x, jobject self, const auto&) {
        std::string sup;
        uint32_t flags = 1; // ACC_PUBLIC
        Dex::classInfoFromJni(x.proc, classTarget(j, self), sup, flags);
        return JValue(flags);
    });
    j.method(kCls, "isAssignableFrom", "(Ljava/lang/Class;)Z", [classTarget](Jni& j, Ctx& x, jobject self, const auto& a) {
        const std::string to = classTarget(j, self);
        const std::string from = classTarget(j, jobject(a[0]));
        if (from.empty() || to.empty()) return JValue(0);
        if (from == to || to == "java/lang/Object") return JValue(1);
        return JValue((Dex::isAssignableFromJni(x.proc, from, to) || j.isSubclass(from, to)) ? 1 : 0);
    });
    j.method(kCls, "isInstance", "(Ljava/lang/Object;)Z", [classTarget](Jni& j, Ctx& x, jobject self, const auto& a) {
        if (!a[0]) return JValue(0);
        const std::string to = classTarget(j, self);
        const std::string from = objectClass(j, jobject(a[0]));
        return JValue((Dex::isAssignableFromJni(x.proc, from, to) || j.isSubclass(from, to)) ? 1 : 0);
    });
    j.method(kCls, "cast", "(Ljava/lang/Object;)Ljava/lang/Object;", [classTarget](Jni& j, Ctx& x, jobject self, const auto& a) {
        if (!a[0]) return JValue(0);
        const std::string to = classTarget(j, self);
        const std::string from = objectClass(j, jobject(a[0]));
        if (!to.empty() && to != "java/lang/Object" && !Dex::isAssignableFromJni(x.proc, from, to) && !j.isSubclass(from, to))
            throw Dex::JavaException{u"Ljava/lang/ClassCastException;"};
        return JValue(a[0]);
    });
    j.method(kCls, "newInstance", "()Ljava/lang/Object;", [classTarget](Jni& j, Ctx& x, jobject self, const auto&) {
        const std::string cls = classTarget(j, self);
        jobject out = 0;
        if (Dex::instantiateFromJni(j, x, cls, "()V", {}, out)) return JValue(out);
        out = j.newObject(cls);
        const uint32_t mid = j.methodId(cls, "<init>", "()V", false);
        j.invoke(x, mid, out, {});
        return JValue(out);
    });
    auto makeCtor = [classTarget, toDescriptor](Jni& j, jobject self, jobject paramTypesArr) -> jobject {
        const std::string cls = classTarget(j, self);
        std::string sig = "(";
        if (paramTypesArr) {
            std::vector<jobject> ptypes;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* arr = j.get(paramTypesArr)) ptypes = arr->refs;
            }
            for (jobject pt : ptypes) sig += toDescriptor(classTarget(j, pt));
        }
        sig += ")V";
        const jobject ctor = j.newObject("java/lang/reflect/Constructor");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(ctor)) {
            o->fields["hvm.declaring"] = self;
            o->fields["hvm.sig"] = j.newString(sig);
            o->fields["hvm.accessible"] = 1;
        }
        return ctor;
    };
    j.method(kCls, "getConstructor", "([Ljava/lang/Class;)Ljava/lang/reflect/Constructor;", [makeCtor](Jni& j, Ctx&, jobject self, const auto& a) {
        return JValue(makeCtor(j, self, jobject(a[0])));
    });
    j.method(kCls, "getDeclaredConstructor", "([Ljava/lang/Class;)Ljava/lang/reflect/Constructor;", [makeCtor](Jni& j, Ctx&, jobject self, const auto& a) {
        return JValue(makeCtor(j, self, jobject(a[0])));
    });
    auto makeMethod = [](Jni& j, jobject self, jobject nameRef, jobject paramTypesArr) -> jobject {
        const jobject m = j.newObject("java/lang/reflect/Method");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(m)) {
            o->fields["hvm.declaring"] = self;
            o->fields["hvm.name"] = nameRef;
            o->fields["hvm.params"] = paramTypesArr;
            o->fields["hvm.accessible"] = 1;
        }
        return m;
    };
    j.method(kCls, "getMethod", "(Ljava/lang/String;[Ljava/lang/Class;)Ljava/lang/reflect/Method;", [makeMethod](Jni& j, Ctx&, jobject self, const auto& a) {
        return JValue(makeMethod(j, self, jobject(a[0]), jobject(a[1])));
    });
    j.method(kCls, "getDeclaredMethod", "(Ljava/lang/String;[Ljava/lang/Class;)Ljava/lang/reflect/Method;", [makeMethod](Jni& j, Ctx&, jobject self, const auto& a) {
        return JValue(makeMethod(j, self, jobject(a[0]), jobject(a[1])));
    });
    j.superclasses["java/lang/reflect/Method"] = "java/lang/reflect/AccessibleObject";
    j.method("java/lang/reflect/Method", "getName", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o ? o->fields["hvm.name"] : 0);
    });
    j.method("java/lang/reflect/Method", "getDeclaringClass", "()Ljava/lang/Class;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o ? o->fields["hvm.declaring"] : 0);
    });
    j.method("java/lang/reflect/Method", "invoke", "(Ljava/lang/Object;[Ljava/lang/Object;)Ljava/lang/Object;", [](Jni&, Ctx&, jobject, const auto&) {
        return JValue(0);
    });
    j.method("java/lang/Thread", "getId", "()J", [](Jni&, Ctx&, jobject self, const auto&) {
        return JValue(uint64_t(self ? self : 1));
    });
    j.method("java/lang/Thread", "yield", "()V", [](Jni&, Ctx&, jobject, const auto&) {
        std::this_thread::yield();
        return JValue(0);
    });
    j.method(kCls, "getEnumConstants", "()[Ljava/lang/Object;", [classTarget](Jni& j, Ctx& x, jobject self, const auto&) {
        const std::string cls = classTarget(j, self);
        JValue res = 0;
        if (Dex::invokeFromJni(j, x, {cls, "values", "()[L" + cls + ";", true}, 0, {}, cls, false, res)) {
            return res;
        }
        return JValue(0);
    });
    j.method(kCls, "getResourceAsStream", "(Ljava/lang/String;)Ljava/io/InputStream;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        std::string rel = str(j, a[0]);
        while (!rel.empty() && rel[0] == '/') rel.erase(0, 1);
        std::FILE* f = nullptr;
        for (const std::string& base : {"/classpath/", "/", "/assets/", "/res/"}) {
            const std::string path = x.proc.fenced(x.proc.bundlePath() + base + rel);
            f = std::fopen(path.c_str(), "rb");
            if (f) break;
        }
        if (!f) return JValue(0);
        std::fseek(f, 0, SEEK_END);
        const long sz = std::ftell(f);
        std::fseek(f, 0, SEEK_SET);
        std::vector<uint8_t> bytes(sz > 0 ? size_t(sz) : 0);
        if (sz > 0) (void)std::fread(bytes.data(), 1, size_t(sz), f);
        std::fclose(f);
        const jobject arr = j.newArray('B', uint32_t(bytes.size()));
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(arr)) o->data = std::move(bytes);
        }
        const jobject bis = j.newObject("java/io/ByteArrayInputStream");
        j.invoke(x, j.methodId("java/io/ByteArrayInputStream", "<init>", "([B)V", false), bis, {arr});
        return JValue(bis);
    });
    j.method(kCls, "getPackage", "()Ljava/lang/Package;", [](Jni& j, Ctx&, jobject, const auto&) {
        return JValue(j.newObject("java/lang/Package"));
    });
    j.method(kCls, "getInterfaces", "()[Ljava/lang/Class;", [classTarget](Jni& j, Ctx& x, jobject self, const auto&) {
        const auto ifaces = Dex::classInterfacesFromJni(x.proc, classTarget(j, self));
        const jobject arr = j.newArray('L', uint32_t(ifaces.size()));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(arr)) {
            o->cls = "[Ljava/lang/Class;";
            for (size_t i = 0; i < ifaces.size(); ++i) o->refs[i] = j.classFor(ifaces[i]);
        }
        return JValue(arr);
    });
    j.method(kCls, "getDeclaredFields", "()[Ljava/lang/reflect/Field;", [classTarget](Jni& j, Ctx& x, jobject self, const auto&) {
        const std::string cls = classTarget(j, self);
        std::vector<Dex::ReflectedField> fields;
        Dex::declaredFieldsFromJni(x.proc, cls, fields);
        const jobject arr = j.newArray('L', uint32_t(fields.size()));
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(arr)) o->cls = "[Ljava/lang/reflect/Field;";
        }
        for (size_t i = 0; i < fields.size(); ++i) {
            const jobject f = j.newObject("java/lang/reflect/Field");
            std::string fcls = fields[i].typeDesc;
            if (fcls.size() > 2 && fcls.front() == 'L' && fcls.back() == ';') fcls = fcls.substr(1, fcls.size() - 2);
            else if (fcls == "Z") fcls = "boolean";
            else if (fcls == "B") fcls = "byte";
            else if (fcls == "C") fcls = "char";
            else if (fcls == "S") fcls = "short";
            else if (fcls == "I") fcls = "int";
            else if (fcls == "J") fcls = "long";
            else if (fcls == "F") fcls = "float";
            else if (fcls == "D") fcls = "double";
            const jobject typeCls = j.classFor(fcls);
            const jobject nameStr = j.newString(fields[i].name);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* fo = j.get(f)) {
                fo->fields["hvm.declaring"] = self;
                fo->fields["name"] = nameStr;
                fo->fields["hvm.type"] = typeCls;
                fo->fields["hvm.modifiers"] = fields[i].flags;
            }
            if (JObject* ao = j.get(arr)) ao->refs[i] = f;
        }
        return JValue(arr);
    });
    j.method("java/lang/reflect/Field", "getName", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o ? o->fields["name"] : 0);
    });
    j.method("java/lang/reflect/Field", "getType", "()Ljava/lang/Class;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o && o->fields["hvm.type"] ? o->fields["hvm.type"] : j.classFor("java/lang/Object"));
    });
    j.method("java/lang/reflect/Field", "getGenericType", "()Ljava/lang/reflect/Type;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o && o->fields["hvm.type"] ? o->fields["hvm.type"] : j.classFor("java/lang/Object"));
    });
    j.method("java/lang/reflect/Field", "getDeclaringClass", "()Ljava/lang/Class;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o ? o->fields["hvm.declaring"] : 0);
    });
    j.method("java/lang/reflect/Field", "getModifiers", "()I", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o && o->fields.count("hvm.modifiers") ? uint32_t(o->fields["hvm.modifiers"]) : 1u);
    });
    j.method("java/lang/reflect/Field", "isSynthetic", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        if (o && o->fields["name"]) {
            const std::string n = j.string(jobject(o->fields["name"]));
            return JValue(n.find('$') != std::string::npos ? 1 : 0);
        }
        return JValue(0);
    });
    j.method("java/lang/reflect/Field", "isEnumConstant", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/reflect/AccessibleObject", "getAnnotation", "(Ljava/lang/Class;)Ljava/lang/annotation/Annotation;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/reflect/AccessibleObject", "isAnnotationPresent", "(Ljava/lang/Class;)Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method("java/lang/reflect/Field", "set", "(Ljava/lang/Object;Ljava/lang/Object;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        jobject decl = 0, nameObj = 0;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) { decl = jobject(o->fields["hvm.declaring"]); nameObj = jobject(o->fields["name"]); }
        }
        if (decl && nameObj) {
            std::string cls;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* co = j.get(decl)) cls = co->cls;
            }
            if (!cls.empty()) Dex::writeFieldFromJni(j, x, cls, j.string(nameObj), jobject(a[0]), a[1]);
        }
        return JValue(0);
    });
    for (const char* mn : {"getDeclaredMethods", "getMethods"}) {
        j.method(kCls, mn, "()[Ljava/lang/reflect/Method;", [](Jni& j, Ctx&, jobject, const auto&) {
            const jobject arr = j.newArray('L', 0);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(arr)) o->cls = "[Ljava/lang/reflect/Method;";
            return JValue(arr);
        });
    }

    j.method("java/lang/reflect/AccessibleObject", "setAccessible", "(Z)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->fields["hvm.accessible"] = a[0] & 1;
        return JValue(0);
    });
    j.method("java/lang/reflect/AccessibleObject", "isAccessible", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o && o->fields["hvm.accessible"] ? 1 : 0);
    });
    j.method("java/lang/reflect/Constructor", "getDeclaringClass", "()Ljava/lang/Class;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return JValue(o ? o->fields["hvm.declaring"] : 0);
    });
    j.method("java/lang/reflect/Constructor", "newInstance", "([Ljava/lang/Object;)Ljava/lang/Object;", [classTarget](Jni& j, Ctx& x, jobject self, const auto& a) {
        jobject decl = 0;
        std::string sig = "()V";
        std::vector<JValue> cargs;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) {
                decl = jobject(o->fields["hvm.declaring"]);
                if (o->fields["hvm.sig"]) sig = str(j, o->fields["hvm.sig"]);
            }
            if (a[0]) {
                if (JObject* arr = j.get(jobject(a[0]))) {
                    for (jobject el : arr->refs) cargs.push_back(JValue(el));
                }
            }
        }
        const std::string cls = classTarget(j, decl);
        jobject out = 0;
        if (Dex::instantiateFromJni(j, x, cls, sig, cargs, out)) return JValue(out);
        out = j.newObject(cls);
        j.invoke(x, j.methodId(cls, "<init>", sig, false), out, cargs);
        return JValue(out);
    });

    // java.lang.reflect.Array & Modifier
    j.method("java/lang/reflect/Array", "newInstance", "(Ljava/lang/Class;I)Ljava/lang/Object;", [classTarget, toDescriptor](Jni& j, Ctx&, jobject, const auto& a) {
        const std::string comp = classTarget(j, jobject(a[0]));
        const int32_t len = std::max<int32_t>(0, int32_t(a[1]));
        const std::string desc = toDescriptor(comp);
        const char elem = (desc.size() == 1) ? desc[0] : 'L';
        const jobject arr = j.newArray(elem, uint32_t(len));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(arr)) o->cls = "[" + desc;
        return JValue(arr);
    });
    j.method("java/lang/reflect/Array", "newInstance", "(Ljava/lang/Class;[I)Ljava/lang/Object;", [classTarget, toDescriptor](Jni& j, Ctx&, jobject, const auto& a) {
        const std::string comp = classTarget(j, jobject(a[0]));
        const std::string desc = toDescriptor(comp);
        std::vector<int32_t> dims;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* d = j.get(jobject(a[1]))) {
                const size_t n = d->data.size() / 4;
                dims.resize(n);
                if (n) std::memcpy(dims.data(), d->data.data(), n * 4);
            }
        }
        std::function<jobject(size_t)> build = [&](size_t idx) -> jobject {
            if (idx >= dims.size()) return 0;
            const uint32_t len = uint32_t(std::max<int32_t>(0, dims[idx]));
            std::string arrDesc(dims.size() - idx, '[');
            arrDesc += desc;
            if (idx + 1 == dims.size()) {
                const char elem = (desc.size() == 1) ? desc[0] : 'L';
                const jobject arr = j.newArray(elem, len);
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(arr)) o->cls = arrDesc;
                return arr;
            }
            const jobject arr = j.newArray('L', len);
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(arr)) o->cls = arrDesc;
            }
            for (uint32_t i = 0; i < len; ++i) {
                const jobject sub = build(idx + 1);
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(arr)) o->refs[i] = sub;
            }
            return arr;
        };
        return JValue(build(0));
    });
    j.method("java/lang/reflect/Array", "getLength", "(Ljava/lang/Object;)I", [](Jni& j, Ctx&, jobject, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(jobject(a[0]));
        if (!o) return JValue(0);
        if (o->elem == 'L') return JValue(uint32_t(o->refs.size()));
        const size_t w = (o->elem == 'B' || o->elem == 'Z') ? 1 : (o->elem == 'S' || o->elem == 'C') ? 2 : (o->elem == 'J' || o->elem == 'D') ? 8 : 4;
        return JValue(uint32_t(o->data.size() / w));
    });
    j.method("java/lang/reflect/Array", "get", "(Ljava/lang/Object;I)Ljava/lang/Object;", [](Jni& j, Ctx&, jobject, const auto& a) {
        const uint32_t idx = uint32_t(int32_t(a[1]));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(jobject(a[0]));
        if (o && o->elem == 'L' && idx < o->refs.size()) return JValue(o->refs[idx]);
        return JValue(0);
    });
    j.method("java/lang/reflect/Array", "set", "(Ljava/lang/Object;ILjava/lang/Object;)V", [](Jni& j, Ctx&, jobject, const auto& a) {
        const uint32_t idx = uint32_t(int32_t(a[1]));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(jobject(a[0]));
        if (o && o->elem == 'L' && idx < o->refs.size()) o->refs[idx] = jobject(a[2]);
        return JValue(0);
    });
    j.method("java/lang/reflect/Modifier", "isPublic", "(I)Z", [](Jni&, Ctx&, jobject, const auto& a) { return JValue((a[0] & 0x0001) ? 1 : 0); });
    j.method("java/lang/reflect/Modifier", "isStatic", "(I)Z", [](Jni&, Ctx&, jobject, const auto& a) { return JValue((a[0] & 0x0008) ? 1 : 0); });
    j.method("java/lang/reflect/Modifier", "isTransient", "(I)Z", [](Jni&, Ctx&, jobject, const auto& a) { return JValue((a[0] & 0x0080) ? 1 : 0); });

    // java.math.BigDecimal & java.math.RoundingMode
    auto bdVal = [](Jni& j, jobject self) -> double {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) {
            if (auto* d = std::any_cast<double>(&o->host)) return *d;
        }
        return 0.0;
    };
    auto makeBd = [](Jni& j, double v) -> jobject {
        jobject obj = j.newObject("java/math/BigDecimal");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(obj)) o->host = v;
        return obj;
    };
    j.superclasses["java/math/BigDecimal"] = "java/lang/Number";
    j.superclasses["java/math/RoundingMode"] = "java/lang/Enum";
    j.staticFields["java/math/BigDecimal.ZERO"] = JValue(makeBd(j, 0.0));
    j.staticFields["java/math/BigDecimal.ONE"] = JValue(makeBd(j, 1.0));
    j.staticFields["java/math/BigDecimal.TEN"] = JValue(makeBd(j, 10.0));
    j.staticFields["java/math/BigDecimal.ROUND_UP"] = JValue(0);
    j.staticFields["java/math/BigDecimal.ROUND_DOWN"] = JValue(1);
    j.staticFields["java/math/BigDecimal.ROUND_CEILING"] = JValue(2);
    j.staticFields["java/math/BigDecimal.ROUND_FLOOR"] = JValue(3);
    j.staticFields["java/math/BigDecimal.ROUND_HALF_UP"] = JValue(4);
    j.staticFields["java/math/BigDecimal.ROUND_HALF_DOWN"] = JValue(5);
    j.staticFields["java/math/BigDecimal.ROUND_HALF_EVEN"] = JValue(6);
    j.staticFields["java/math/BigDecimal.ROUND_UNNECESSARY"] = JValue(7);
    const char* rmNames[] = {"UP", "DOWN", "CEILING", "FLOOR", "HALF_UP", "HALF_DOWN", "HALF_EVEN", "UNNECESSARY"};
    for (int i = 0; i < 8; ++i) {
        jobject rm = j.newObject("java/math/RoundingMode");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(rm)) { o->host = i; o->str = rmNames[i]; }
        j.staticFields[std::string("java/math/RoundingMode.") + rmNames[i]] = JValue(rm);
    }
    j.method("java/math/BigDecimal", "<init>", "(D)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        double v = 0.0; std::memcpy(&v, &a[0], sizeof(v));
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = v;
        return JValue(0);
    });
    j.method("java/math/BigDecimal", "<init>", "(I)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = double(int32_t(a[0]));
        return JValue(0);
    });
    j.method("java/math/BigDecimal", "<init>", "(J)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = double(int64_t(a[0]));
        return JValue(0);
    });
    j.method("java/math/BigDecimal", "<init>", "(Ljava/lang/String;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        double v = 0.0;
        try { v = std::stod(str(j, a[0])); } catch (...) {}
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = v;
        return JValue(0);
    });
    j.method("java/math/BigDecimal", "valueOf", "(D)Ljava/math/BigDecimal;", [makeBd](Jni& j, Ctx&, jobject, const auto& a) {
        double v = 0.0; std::memcpy(&v, &a[0], sizeof(v));
        return JValue(makeBd(j, v));
    });
    j.method("java/math/BigDecimal", "valueOf", "(J)Ljava/math/BigDecimal;", [makeBd](Jni& j, Ctx&, jobject, const auto& a) {
        return JValue(makeBd(j, double(int64_t(a[0]))));
    });
    j.method("java/math/BigDecimal", "doubleValue", "()D", [bdVal](Jni& j, Ctx&, jobject self, const auto&) {
        double v = bdVal(j, self);
        uint64_t bits = 0; std::memcpy(&bits, &v, sizeof(v));
        return JValue(bits);
    });
    j.method("java/math/BigDecimal", "floatValue", "()F", [bdVal](Jni& j, Ctx&, jobject self, const auto&) {
        float v = float(bdVal(j, self));
        uint32_t bits = 0; std::memcpy(&bits, &v, sizeof(v));
        return JValue(bits);
    });
    j.method("java/math/BigDecimal", "intValue", "()I", [bdVal](Jni& j, Ctx&, jobject self, const auto&) {
        return JValue(uint32_t(int32_t(bdVal(j, self))));
    });
    j.method("java/math/BigDecimal", "longValue", "()J", [bdVal](Jni& j, Ctx&, jobject self, const auto&) {
        return JValue(uint64_t(int64_t(bdVal(j, self))));
    });
    j.method("java/math/BigDecimal", "toString", "()Ljava/lang/String;", [bdVal](Jni& j, Ctx&, jobject self, const auto&) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.15g", bdVal(j, self));
        return JValue(j.newString(buf));
    });
    j.method("java/math/BigDecimal", "toPlainString", "()Ljava/lang/String;", [bdVal](Jni& j, Ctx&, jobject self, const auto&) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%.15g", bdVal(j, self));
        return JValue(j.newString(buf));
    });
    auto roundScaled = [](double v, int32_t scale, int mode) -> double {
        const double factor = std::pow(10.0, double(scale));
        const double x = v * factor;
        double r = x;
        switch (mode) {
            case 0: r = (x >= 0.0) ? std::ceil(x) : std::floor(x); break;
            case 1: r = std::trunc(x); break;
            case 2: r = std::ceil(x); break;
            case 3: r = std::floor(x); break;
            case 5: r = (x >= 0.0) ? std::ceil(x - 0.5) : std::floor(x + 0.5); break;
            case 6: r = std::nearbyint(x); break;
            default: r = std::round(x); break;
        }
        return r / factor;
    };
    j.method("java/math/BigDecimal", "setScale", "(II)Ljava/math/BigDecimal;", [bdVal, makeBd, roundScaled](Jni& j, Ctx&, jobject self, const auto& a) {
        return JValue(makeBd(j, roundScaled(bdVal(j, self), int32_t(a[0]), int32_t(a[1]))));
    });
    j.method("java/math/BigDecimal", "setScale", "(ILjava/math/RoundingMode;)Ljava/math/BigDecimal;", [bdVal, makeBd, roundScaled](Jni& j, Ctx&, jobject self, const auto& a) {
        int mode = 4;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(jobject(a[1]))) {
                if (auto* m = std::any_cast<int>(&o->host)) mode = *m;
            }
        }
        return JValue(makeBd(j, roundScaled(bdVal(j, self), int32_t(a[0]), mode)));
    });
    j.method("java/math/BigDecimal", "add", "(Ljava/math/BigDecimal;)Ljava/math/BigDecimal;", [bdVal, makeBd](Jni& j, Ctx&, jobject self, const auto& a) {
        return JValue(makeBd(j, bdVal(j, self) + bdVal(j, jobject(a[0]))));
    });
    j.method("java/math/BigDecimal", "subtract", "(Ljava/math/BigDecimal;)Ljava/math/BigDecimal;", [bdVal, makeBd](Jni& j, Ctx&, jobject self, const auto& a) {
        return JValue(makeBd(j, bdVal(j, self) - bdVal(j, jobject(a[0]))));
    });
    j.method("java/math/BigDecimal", "multiply", "(Ljava/math/BigDecimal;)Ljava/math/BigDecimal;", [bdVal, makeBd](Jni& j, Ctx&, jobject self, const auto& a) {
        return JValue(makeBd(j, bdVal(j, self) * bdVal(j, jobject(a[0]))));
    });
    j.method("java/math/BigDecimal", "divide", "(Ljava/math/BigDecimal;)Ljava/math/BigDecimal;", [bdVal, makeBd](Jni& j, Ctx&, jobject self, const auto& a) {
        const double d = bdVal(j, jobject(a[0]));
        return JValue(makeBd(j, d != 0.0 ? bdVal(j, self) / d : 0.0));
    });
    j.method("java/math/BigDecimal", "compareTo", "(Ljava/math/BigDecimal;)I", [bdVal](Jni& j, Ctx&, jobject self, const auto& a) {
        const double x = bdVal(j, self), y = bdVal(j, jobject(a[0]));
        return JValue(uint32_t(x < y ? -1 : (x > y ? 1 : 0)));
    });

    // java.text.CharacterIterator / StringCharacterIterator
    j.superclasses["java/text/StringCharacterIterator"] = "java/text/CharacterIterator";
    j.staticFields["java/text/CharacterIterator.DONE"] = 0xFFFFu;
    struct SciState { std::u16string text; int32_t begin = 0, end = 0, pos = 0; };
    auto utf8To16 = [](const std::string& s) {
        std::u16string out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size();) {
            const uint8_t c = uint8_t(s[i]);
            uint32_t cp = 0;
            if (c < 0x80) { cp = c; ++i; }
            else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
                cp = ((c & 0x1Fu) << 6) | (uint8_t(s[i + 1]) & 0x3Fu); i += 2;
            } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
                cp = ((c & 0x0Fu) << 12) | ((uint8_t(s[i + 1]) & 0x3Fu) << 6) | (uint8_t(s[i + 2]) & 0x3Fu); i += 3;
            } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
                cp = ((c & 0x07u) << 18) | ((uint8_t(s[i + 1]) & 0x3Fu) << 12) |
                     ((uint8_t(s[i + 2]) & 0x3Fu) << 6) | (uint8_t(s[i + 3]) & 0x3Fu); i += 4;
            } else { cp = 0xFFFDu; ++i; }
            if (cp > 0xFFFFu) {
                cp -= 0x10000u;
                out.push_back(char16_t(0xD800u + (cp >> 10)));
                out.push_back(char16_t(0xDC00u + (cp & 0x3FFu)));
            } else out.push_back(char16_t(cp));
        }
        return out;
    };
    auto sciInit = [utf8To16](Jni& j, jobject self, jobject sRef, int32_t begin, int32_t end, int32_t pos, bool useFull) {
        auto u = utf8To16(str(j, sRef));
        SciState st;
        st.text = std::move(u);
        st.begin = useFull ? 0 : begin;
        st.end = useFull ? int32_t(st.text.size()) : end;
        st.pos = pos;
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->host = std::move(st);
    };
    j.method("java/text/StringCharacterIterator", "<init>", "(Ljava/lang/String;)V", [sciInit](Jni& j, Ctx&, jobject self, const auto& a) {
        sciInit(j, self, jobject(a[0]), 0, 0, 0, true); return JValue(0);
    });
    j.method("java/text/StringCharacterIterator", "<init>", "(Ljava/lang/String;I)V", [sciInit](Jni& j, Ctx&, jobject self, const auto& a) {
        sciInit(j, self, jobject(a[0]), 0, 0, int32_t(a[1]), true); return JValue(0);
    });
    j.method("java/text/StringCharacterIterator", "<init>", "(Ljava/lang/String;III)V", [sciInit](Jni& j, Ctx&, jobject self, const auto& a) {
        sciInit(j, self, jobject(a[0]), int32_t(a[1]), int32_t(a[2]), int32_t(a[3]), false); return JValue(0);
    });
    auto sciCharAt = [](const SciState& st) -> uint32_t {
        return (st.pos >= st.begin && st.pos < st.end && st.pos < int32_t(st.text.size()))
            ? uint32_t(st.text[size_t(st.pos)]) : 0xFFFFu;
    };
    for (const char* cls : {"java/text/StringCharacterIterator", "java/text/CharacterIterator"}) {
        j.method(cls, "current", "()C", [sciCharAt](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) if (auto* st = std::any_cast<SciState>(&o->host)) return JValue(sciCharAt(*st));
            return JValue(0xFFFFu);
        });
        j.method(cls, "first", "()C", [sciCharAt](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) if (auto* st = std::any_cast<SciState>(&o->host)) { st->pos = st->begin; return JValue(sciCharAt(*st)); }
            return JValue(0xFFFFu);
        });
        j.method(cls, "last", "()C", [sciCharAt](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) if (auto* st = std::any_cast<SciState>(&o->host)) { st->pos = st->end > st->begin ? st->end - 1 : st->end; return JValue(sciCharAt(*st)); }
            return JValue(0xFFFFu);
        });
        j.method(cls, "next", "()C", [sciCharAt](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) if (auto* st = std::any_cast<SciState>(&o->host)) {
                if (st->pos < st->end - 1) { ++st->pos; return JValue(sciCharAt(*st)); }
                st->pos = st->end;
            }
            return JValue(0xFFFFu);
        });
        j.method(cls, "previous", "()C", [sciCharAt](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) if (auto* st = std::any_cast<SciState>(&o->host)) {
                if (st->pos > st->begin) { --st->pos; return JValue(sciCharAt(*st)); }
            }
            return JValue(0xFFFFu);
        });
        j.method(cls, "setIndex", "(I)C", [sciCharAt](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) if (auto* st = std::any_cast<SciState>(&o->host)) {
                st->pos = int32_t(a[0]); return JValue(sciCharAt(*st));
            }
            return JValue(0xFFFFu);
        });
        j.method(cls, "getBeginIndex", "()I", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) if (auto* st = std::any_cast<SciState>(&o->host)) return JValue(uint32_t(st->begin));
            return JValue(0);
        });
        j.method(cls, "getEndIndex", "()I", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) if (auto* st = std::any_cast<SciState>(&o->host)) return JValue(uint32_t(st->end));
            return JValue(0);
        });
        j.method(cls, "getIndex", "()I", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) if (auto* st = std::any_cast<SciState>(&o->host)) return JValue(uint32_t(st->pos));
            return JValue(0);
        });
    }

    // java.text.DateFormat / SimpleDateFormat factory methods
    for (const char* cls : {"java/text/DateFormat", "java/text/SimpleDateFormat"}) {
        for (const char* mn : {"getDateTimeInstance", "getDateInstance", "getTimeInstance", "getInstance"}) {
            j.method(cls, mn, "()Ljava/text/DateFormat;", [](Jni& j, Ctx&, jobject, const auto&) {
                return JValue(j.newObject("java/text/SimpleDateFormat"));
            });
            j.method(cls, mn, "(I)Ljava/text/DateFormat;", [](Jni& j, Ctx&, jobject, const auto&) {
                return JValue(j.newObject("java/text/SimpleDateFormat"));
            });
            j.method(cls, mn, "(II)Ljava/text/DateFormat;", [](Jni& j, Ctx&, jobject, const auto&) {
                return JValue(j.newObject("java/text/SimpleDateFormat"));
            });
            j.method(cls, mn, "(IILjava/util/Locale;)Ljava/text/DateFormat;", [](Jni& j, Ctx&, jobject, const auto&) {
                return JValue(j.newObject("java/text/SimpleDateFormat"));
            });
            j.method(cls, mn, "(ILjava/util/Locale;)Ljava/text/DateFormat;", [](Jni& j, Ctx&, jobject, const auto&) {
                return JValue(j.newObject("java/text/SimpleDateFormat"));
            });
        }
    }

    // java.io.FilterInputStream / FilterOutputStream
    {
        const std::string kFis = "java/io/FilterInputStream";
        j.superclasses[kFis] = "java/io/InputStream";
        j.method(kFis, "<init>", "(Ljava/io/InputStream;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields["in"] = a[0];
            return JValue(0);
        });
        auto fisIn = [](Jni& j, jobject self) -> jobject {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return o ? jobject(o->fields["in"]) : 0;
        };
        j.method(kFis, "read", "()I", [fisIn](Jni& j, Ctx& x, jobject self, const auto&) {
            const jobject in = fisIn(j, self);
            return in ? j.invoke(x, j.methodId("java/io/InputStream", "read", "()I", false), in, {}) : JValue(uint32_t(-1));
        });
        j.method(kFis, "read", "([B)I", [fisIn](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject in = fisIn(j, self);
            uint32_t len = 0;
            { std::lock_guard<std::recursive_mutex> lk(j.mu); if (JObject* arr = j.get(jobject(a[0]))) len = uint32_t(arr->data.size()); }
            return in ? j.invoke(x, j.methodId("java/io/InputStream", "read", "([BII)I", false), in, {a[0], 0, len}) : JValue(uint32_t(-1));
        });
        j.method(kFis, "read", "([BII)I", [fisIn](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject in = fisIn(j, self);
            return in ? j.invoke(x, j.methodId("java/io/InputStream", "read", "([BII)I", false), in, a) : JValue(uint32_t(-1));
        });
        j.method(kFis, "skip", "(J)J", [fisIn](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject in = fisIn(j, self);
            return in ? j.invoke(x, j.methodId("java/io/InputStream", "skip", "(J)J", false), in, a) : JValue(0);
        });
        j.method(kFis, "available", "()I", [fisIn](Jni& j, Ctx& x, jobject self, const auto&) {
            const jobject in = fisIn(j, self);
            return in ? j.invoke(x, j.methodId("java/io/InputStream", "available", "()I", false), in, {}) : JValue(0);
        });
        j.method(kFis, "close", "()V", [fisIn](Jni& j, Ctx& x, jobject self, const auto&) {
            if (const jobject in = fisIn(j, self)) j.invoke(x, j.methodId("java/io/InputStream", "close", "()V", false), in, {});
            return JValue(0);
        });

        const std::string kFos = "java/io/FilterOutputStream";
        j.superclasses[kFos] = "java/io/OutputStream";
        j.method(kFos, "<init>", "(Ljava/io/OutputStream;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) o->fields["out"] = a[0];
            return JValue(0);
        });
        auto fosOut = [](Jni& j, jobject self) -> jobject {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return o ? jobject(o->fields["out"]) : 0;
        };
        j.method(kFos, "write", "(I)V", [fosOut](Jni& j, Ctx& x, jobject self, const auto& a) {
            if (const jobject out = fosOut(j, self)) j.invoke(x, j.methodId("java/io/OutputStream", "write", "(I)V", false), out, a);
            return JValue(0);
        });
        j.method(kFos, "write", "([BII)V", [fosOut](Jni& j, Ctx& x, jobject self, const auto& a) {
            if (const jobject out = fosOut(j, self)) j.invoke(x, j.methodId("java/io/OutputStream", "write", "([BII)V", false), out, a);
            return JValue(0);
        });
        j.method(kFos, "flush", "()V", [fosOut](Jni& j, Ctx& x, jobject self, const auto&) {
            if (const jobject out = fosOut(j, self)) j.invoke(x, j.methodId("java/io/OutputStream", "flush", "()V", false), out, {});
            return JValue(0);
        });
        j.method(kFos, "close", "()V", [fosOut](Jni& j, Ctx& x, jobject self, const auto&) {
            if (const jobject out = fosOut(j, self)) j.invoke(x, j.methodId("java/io/OutputStream", "close", "()V", false), out, {});
            return JValue(0);
        });
    }

    // java.util.Objects
    j.superclasses["java/lang/String$CaseInsensitiveComparator"] = "java/util/Comparator";
    {
        const jobject cic = j.newObject("java/lang/String$CaseInsensitiveComparator");
        if (JObject* o = j.get(cic)) o->permanent = true;
        j.staticFields["java/lang/String.CASE_INSENSITIVE_ORDER"] = cic;
        j.method("java/lang/String$CaseInsensitiveComparator", "compare", "(Ljava/lang/Object;Ljava/lang/Object;)I", [](Jni& j, Ctx&, jobject, const auto& a) {
            std::string x = str(j, a[0]), y = str(j, a[1]);
            for (char& c : x) if (c >= 'A' && c <= 'Z') c += 32;
            for (char& c : y) if (c >= 'A' && c <= 'Z') c += 32;
            return JValue(uint32_t(x < y ? -1 : (x > y ? 1 : 0)));
        });
    }
    j.superclasses["java/util/Objects"] = "java/lang/Object";
    j.method("java/util/Objects", "requireNonNull", "(Ljava/lang/Object;)Ljava/lang/Object;", [](Jni&, Ctx&, jobject, const auto& a) {
        if (!a[0]) throw Dex::JavaException{u"Ljava/lang/NullPointerException;"};
        return JValue(a[0]);
    });
    j.method("java/util/Objects", "requireNonNull", "(Ljava/lang/Object;Ljava/lang/String;)Ljava/lang/Object;", [](Jni&, Ctx&, jobject, const auto& a) {
        if (!a[0]) throw Dex::JavaException{u"Ljava/lang/NullPointerException;"};
        return JValue(a[0]);
    });
    j.method("java/util/Objects", "equals", "(Ljava/lang/Object;Ljava/lang/Object;)Z", [](Jni& j, Ctx&, jobject, const auto& a) {
        if (a[0] == a[1]) return JValue(1);
        if (!a[0] || !a[1]) return JValue(0);
        if (objectClass(j, jobject(a[0])) == "java/lang/String" && objectClass(j, jobject(a[1])) == "java/lang/String")
            return JValue(j.string(jobject(a[0])) == j.string(jobject(a[1])) ? 1 : 0);
        return JValue(0);
    });
    j.method("java/util/Objects", "hashCode", "(Ljava/lang/Object;)I", [](Jni&, Ctx&, jobject, const auto& a) {
        return JValue(uint32_t(a[0]));
    });
    j.method("java/util/Objects", "isNull", "(Ljava/lang/Object;)Z", [](Jni&, Ctx&, jobject, const auto& a) {
        return JValue(a[0] == 0 ? 1 : 0);
    });
    j.method("java/util/Objects", "nonNull", "(Ljava/lang/Object;)Z", [](Jni&, Ctx&, jobject, const auto& a) {
        return JValue(a[0] != 0 ? 1 : 0);
    });
    j.method("java/util/Objects", "toString", "(Ljava/lang/Object;)Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto& a) {
        if (!a[0]) return JValue(j.newString("null"));
        const std::string c = objectClass(j, jobject(a[0]));
        if (c == "java/lang/String") return JValue(a[0]);
        return JValue(j.newString(c));
    });
    j.method("java/util/Objects", "toString", "(Ljava/lang/Object;Ljava/lang/String;)Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto& a) {
        if (!a[0]) return JValue(a[1]);
        const std::string c = objectClass(j, jobject(a[0]));
        if (c == "java/lang/String") return JValue(a[0]);
        return JValue(j.newString(c));
    });

    // java.util.stream.Stream & Collectors
    {
        struct StreamData { std::vector<jobject> items; };
        auto streamItems = [](Jni& j, Ctx& x, jobject self) -> std::vector<jobject> {
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self)) {
                    if (auto* sd = std::any_cast<std::shared_ptr<StreamData>>(&o->host)) return (*sd)->items;
                }
            }
            return Dex::collectionElementsFromJni(x.proc, j, self);
        };
        auto makeStream = [](Jni& j, std::vector<jobject> items) -> jobject {
            const jobject s = j.newObject("java/util/stream/Stream");
            auto sd = std::make_shared<StreamData>();
            sd->items = std::move(items);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(s)) o->host = sd;
            return s;
        };
        const std::string kSt = "java/util/stream/Stream";
        j.superclasses[kSt] = "java/lang/Object";
        j.method(kSt, "empty", "()Ljava/util/stream/Stream;", [makeStream](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(makeStream(j, {}));
        });
        j.method(kSt, "of", "([Ljava/lang/Object;)Ljava/util/stream/Stream;", [makeStream](Jni& j, Ctx&, jobject, const auto& a) {
            std::vector<jobject> items;
            { std::lock_guard<std::recursive_mutex> lk(j.mu); if (JObject* ao = j.get(jobject(a[0]))) items = ao->refs; }
            return JValue(makeStream(j, std::move(items)));
        });
        j.method(kSt, "of", "(Ljava/lang/Object;)Ljava/util/stream/Stream;", [makeStream](Jni& j, Ctx&, jobject, const auto& a) {
            return JValue(makeStream(j, {jobject(a[0])}));
        });
        j.method(kSt, "concat", "(Ljava/util/stream/Stream;Ljava/util/stream/Stream;)Ljava/util/stream/Stream;",
                 [streamItems, makeStream](Jni& j, Ctx& x, jobject, const auto& a) {
                     auto items = streamItems(j, x, jobject(a[0]));
                     auto more = streamItems(j, x, jobject(a[1]));
                     items.insert(items.end(), more.begin(), more.end());
                     return JValue(makeStream(j, std::move(items)));
                 });
        j.method(kSt, "toArray", "()[Ljava/lang/Object;", [streamItems](Jni& j, Ctx& x, jobject self, const auto&) {
            const auto items = streamItems(j, x, self);
            const jobject arr = j.newArray('L', uint32_t(items.size()));
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* ao = j.get(arr)) ao->refs = items;
            return JValue(arr);
        });
        j.method(kSt, "filter", "(Ljava/util/function/Predicate;)Ljava/util/stream/Stream;", [streamItems, makeStream](Jni& j, Ctx& x, jobject self, const auto& a) {
            const auto items = streamItems(j, x, self);
            std::vector<jobject> out;
            const uint32_t mid = j.methodId("java/util/function/Predicate", "test", "(Ljava/lang/Object;)Z", false);
            for (jobject it : items) if (j.invoke(x, mid, jobject(a[0]), {it}) & 1) out.push_back(it);
            return JValue(makeStream(j, std::move(out)));
        });
        j.method(kSt, "map", "(Ljava/util/function/Function;)Ljava/util/stream/Stream;", [streamItems, makeStream](Jni& j, Ctx& x, jobject self, const auto& a) {
            const auto items = streamItems(j, x, self);
            std::vector<jobject> out; out.reserve(items.size());
            const uint32_t mid = j.methodId("java/util/function/Function", "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", false);
            for (jobject it : items) out.push_back(jobject(j.invoke(x, mid, jobject(a[0]), {it})));
            return JValue(makeStream(j, std::move(out)));
        });
        j.method(kSt, "flatMap", "(Ljava/util/function/Function;)Ljava/util/stream/Stream;", [streamItems, makeStream](Jni& j, Ctx& x, jobject self, const auto& a) {
            const auto items = streamItems(j, x, self);
            std::vector<jobject> out;
            const uint32_t mid = j.methodId("java/util/function/Function", "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", false);
            for (jobject it : items) {
                const jobject sub = jobject(j.invoke(x, mid, jobject(a[0]), {it}));
                if (sub) {
                    const auto subItems = streamItems(j, x, sub);
                    out.insert(out.end(), subItems.begin(), subItems.end());
                }
            }
            return JValue(makeStream(j, std::move(out)));
        });
        j.method(kSt, "forEach", "(Ljava/util/function/Consumer;)V", [streamItems](Jni& j, Ctx& x, jobject self, const auto& a) {
            const auto items = streamItems(j, x, self);
            const uint32_t mid = j.methodId("java/util/function/Consumer", "accept", "(Ljava/lang/Object;)V", false);
            for (jobject it : items) j.invoke(x, mid, jobject(a[0]), {it});
            return JValue(0);
        });
        j.method(kSt, "count", "()J", [streamItems](Jni& j, Ctx& x, jobject self, const auto&) {
            return JValue(uint64_t(streamItems(j, x, self).size()));
        });
        j.method(kSt, "anyMatch", "(Ljava/util/function/Predicate;)Z", [streamItems](Jni& j, Ctx& x, jobject self, const auto& a) {
            const uint32_t mid = j.methodId("java/util/function/Predicate", "test", "(Ljava/lang/Object;)Z", false);
            for (jobject it : streamItems(j, x, self)) if (j.invoke(x, mid, jobject(a[0]), {it}) & 1) return JValue(1);
            return JValue(0);
        });
        j.method(kSt, "allMatch", "(Ljava/util/function/Predicate;)Z", [streamItems](Jni& j, Ctx& x, jobject self, const auto& a) {
            const uint32_t mid = j.methodId("java/util/function/Predicate", "test", "(Ljava/lang/Object;)Z", false);
            for (jobject it : streamItems(j, x, self)) if (!(j.invoke(x, mid, jobject(a[0]), {it}) & 1)) return JValue(0);
            return JValue(1);
        });
        j.method(kSt, "noneMatch", "(Ljava/util/function/Predicate;)Z", [streamItems](Jni& j, Ctx& x, jobject self, const auto& a) {
            const uint32_t mid = j.methodId("java/util/function/Predicate", "test", "(Ljava/lang/Object;)Z", false);
            for (jobject it : streamItems(j, x, self)) if (j.invoke(x, mid, jobject(a[0]), {it}) & 1) return JValue(0);
            return JValue(1);
        });
        j.method(kSt, "findFirst", "()Ljava/util/Optional;", [streamItems](Jni& j, Ctx& x, jobject self, const auto&) {
            const auto items = streamItems(j, x, self);
            const jobject opt = j.newObject("java/util/Optional");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(opt)) o->fields["value"] = items.empty() ? 0 : items.front();
            return JValue(opt);
        });
        j.method(kSt, "findAny", "()Ljava/util/Optional;", [streamItems](Jni& j, Ctx& x, jobject self, const auto&) {
            const auto items = streamItems(j, x, self);
            const jobject opt = j.newObject("java/util/Optional");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(opt)) o->fields["value"] = items.empty() ? 0 : items.front();
            return JValue(opt);
        });
        j.method(kSt, "limit", "(J)Ljava/util/stream/Stream;", [streamItems, makeStream](Jni& j, Ctx& x, jobject self, const auto& a) {
            auto items = streamItems(j, x, self);
            const size_t n = size_t(std::max<int64_t>(0, int64_t(a[0])));
            if (items.size() > n) items.resize(n);
            return JValue(makeStream(j, std::move(items)));
        });
        j.method(kSt, "skip", "(J)Ljava/util/stream/Stream;", [streamItems, makeStream](Jni& j, Ctx& x, jobject self, const auto& a) {
            auto items = streamItems(j, x, self);
            const size_t n = std::min(items.size(), size_t(std::max<int64_t>(0, int64_t(a[0]))));
            items.erase(items.begin(), items.begin() + std::ptrdiff_t(n));
            return JValue(makeStream(j, std::move(items)));
        });
        j.method(kSt, "collect", "(Ljava/util/stream/Collector;)Ljava/lang/Object;", [streamItems, makeStream](Jni& j, Ctx& x, jobject self, const auto& a) {
            const auto items = streamItems(j, x, self);
            std::string kind = "list", delim;
            jobject keyFn = 0, valFn = 0;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* co = j.get(jobject(a[0]))) {
                    if (co->fields["kind"]) kind = j.string(jobject(co->fields["kind"]));
                    if (co->fields["delim"]) delim = j.string(jobject(co->fields["delim"]));
                    keyFn = jobject(co->fields["keyFn"]);
                    valFn = jobject(co->fields["valFn"]);
                }
            }
            if (kind == "set") {
                return JValue(Dex::makeCollectionFromJni(x.proc, j, true, items));
            }
            if (kind == "map" && keyFn && valFn) {
                const uint32_t appMid = j.methodId("java/util/function/Function", "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", false);
                std::vector<std::pair<jobject, jobject>> entries;
                entries.reserve(items.size());
                for (jobject it : items) {
                    const jobject k = jobject(j.invoke(x, appMid, keyFn, {it}));
                    const jobject v = jobject(j.invoke(x, appMid, valFn, {it}));
                    entries.emplace_back(k, v);
                }
                return JValue(Dex::makeMapFromJni(x.proc, j, entries));
            }
            if (kind == "groupingBy" && keyFn) {
                const uint32_t appMid = j.methodId("java/util/function/Function", "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", false);
                std::vector<std::pair<jobject, std::vector<jobject>>> groups;
                for (jobject it : items) {
                    const jobject k = jobject(j.invoke(x, appMid, keyFn, {it}));
                    bool found = false;
                    for (auto& g : groups) {
                        bool same = (g.first == k);
                        if (!same && g.first && k) {
                            std::lock_guard<std::recursive_mutex> lk(j.mu);
                            JObject* a1 = j.get(g.first);
                            JObject* a2 = j.get(k);
                            if (a1 && a2 && a1->cls == "java/lang/String" && a2->cls == "java/lang/String")
                                same = (a1->str == a2->str);
                        }
                        if (same) { g.second.push_back(it); found = true; break; }
                    }
                    if (!found) groups.push_back({k, {it}});
                }
                std::vector<std::pair<jobject, jobject>> entries;
                entries.reserve(groups.size());
                for (const auto& g : groups) {
                    jobject v = 0;
                    if (valFn) {
                        const jobject sub = makeStream(j, g.second);
                        v = jobject(j.invoke(x, j.methodId("java/util/stream/Stream", "collect", "(Ljava/util/stream/Collector;)Ljava/lang/Object;", false), sub, {valFn}));
                    } else {
                        v = Dex::makeCollectionFromJni(x.proc, j, false, g.second);
                    }
                    entries.emplace_back(g.first, v);
                }
                return JValue(Dex::makeMapFromJni(x.proc, j, entries));
            }
            if (kind == "joining") {
                std::string joined;
                for (size_t i = 0; i < items.size(); ++i) {
                    if (i) joined += delim;
                    joined += str(j, items[i]);
                }
                return JValue(j.newString(joined));
            }
            return JValue(Dex::makeCollectionFromJni(x.proc, j, false, items));
        });

        const std::string kCol = "java/util/stream/Collectors";
        j.superclasses[kCol] = "java/lang/Object";
        j.superclasses["java/util/stream/Collector"] = "java/lang/Object";
        j.method(kCol, "toList", "()Ljava/util/stream/Collector;", [](Jni& j, Ctx&, jobject, const auto&) {
            const jobject c = j.newObject("java/util/stream/Collector");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(c)) o->fields["kind"] = j.newString("list");
            return JValue(c);
        });
        j.method(kCol, "toSet", "()Ljava/util/stream/Collector;", [](Jni& j, Ctx&, jobject, const auto&) {
            const jobject c = j.newObject("java/util/stream/Collector");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(c)) o->fields["kind"] = j.newString("set");
            return JValue(c);
        });
        j.method(kCol, "toMap", "(Ljava/util/function/Function;Ljava/util/function/Function;)Ljava/util/stream/Collector;", [](Jni& j, Ctx&, jobject, const auto& a) {
            const jobject c = j.newObject("java/util/stream/Collector");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(c)) { o->fields["kind"] = j.newString("map"); o->fields["keyFn"] = a[0]; o->fields["valFn"] = a[1]; }
            return JValue(c);
        });
        j.method(kCol, "joining", "()Ljava/util/stream/Collector;", [](Jni& j, Ctx&, jobject, const auto&) {
            const jobject c = j.newObject("java/util/stream/Collector");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(c)) { o->fields["kind"] = j.newString("joining"); o->fields["delim"] = j.newString(""); }
            return JValue(c);
        });
        j.method(kCol, "joining", "(Ljava/lang/CharSequence;)Ljava/util/stream/Collector;", [](Jni& j, Ctx&, jobject, const auto& a) {
            const jobject c = j.newObject("java/util/stream/Collector");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(c)) { o->fields["kind"] = j.newString("joining"); o->fields["delim"] = a[0]; }
            return JValue(c);
        });
        j.method(kCol, "groupingBy", "(Ljava/util/function/Function;)Ljava/util/stream/Collector;", [](Jni& j, Ctx&, jobject, const auto& a) {
            const jobject c = j.newObject("java/util/stream/Collector");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(c)) { o->fields["kind"] = j.newString("groupingBy"); o->fields["keyFn"] = a[0]; }
            return JValue(c);
        });
        j.method(kCol, "groupingBy", "(Ljava/util/function/Function;Ljava/util/stream/Collector;)Ljava/util/stream/Collector;", [](Jni& j, Ctx&, jobject, const auto& a) {
            const jobject c = j.newObject("java/util/stream/Collector");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(c)) { o->fields["kind"] = j.newString("groupingBy"); o->fields["keyFn"] = a[0]; o->fields["valFn"] = a[1]; }
            return JValue(c);
        });
        // Java 8 default methods: Map.forEach(BiConsumer) and Iterable/Collection/List/Set.forEach(Consumer)
        auto mapForEach = [](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject bc = jobject(a[0]);
            if (!self || !bc) return JValue(0);
            const auto entries = Dex::mapEntriesFromJni(x.proc, j, self);
            const uint32_t acc = j.methodId("java/util/function/BiConsumer", "accept", "(Ljava/lang/Object;Ljava/lang/Object;)V", false);
            for (const auto& [k, v] : entries) j.invoke(x, acc, bc, {k, v});
            return JValue(0);
        };
        for (const char* mc : {"java/util/Map", "java/util/HashMap", "java/util/LinkedHashMap",
                               "java/util/TreeMap", "java/util/IdentityHashMap",
                               "java/util/concurrent/ConcurrentHashMap"})
            j.method(mc, "forEach", "(Ljava/util/function/BiConsumer;)V", mapForEach);
        auto colForEach = [](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject c = jobject(a[0]);
            if (!self || !c) return JValue(0);
            const auto items = Dex::collectionElementsFromJni(x.proc, j, self);
            const uint32_t acc = j.methodId("java/util/function/Consumer", "accept", "(Ljava/lang/Object;)V", false);
            for (jobject it : items) j.invoke(x, acc, c, {it});
            return JValue(0);
        };
        for (const char* cc : {"java/lang/Iterable", "java/util/Collection", "java/util/List",
                               "java/util/ArrayList", "java/util/LinkedList",
                               "java/util/Set", "java/util/HashSet", "java/util/LinkedHashSet"})
            j.method(cc, "forEach", "(Ljava/util/function/Consumer;)V", colForEach);
        for (const char* ec : {"java/util/AbstractMap$SimpleImmutableEntry", "java/util/AbstractMap$SimpleEntry"}) {
            j.superclasses[ec] = "java/util/Map$Entry";
            j.method(ec, "<init>", "(Ljava/lang/Object;Ljava/lang/Object;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(self)) { o->fields["k"] = a[0]; o->fields["v"] = a[1]; }
                return JValue(0);
            });
            j.method(ec, "getKey", "()Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto&) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                JObject* o = j.get(self);
                return JValue(o ? o->fields["k"] : 0);
            });
            j.method(ec, "getValue", "()Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto&) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                JObject* o = j.get(self);
                return JValue(o ? o->fields["v"] : 0);
            });
            j.method(ec, "setValue", "(Ljava/lang/Object;)Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto& a) {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                JObject* o = j.get(self);
                if (!o) return JValue(0);
                const uint64_t prev = o->fields["v"];
                o->fields["v"] = a[0];
                return JValue(prev);
            });
        }
    }

    // java.nio.charset.StandardCharsets
    {
        const std::string kSC = "java/nio/charset/StandardCharsets";
        j.superclasses[kSC] = "java/lang/Object";
        for (const auto& [field, cname] : std::initializer_list<std::pair<const char*, const char*>>{
                 {"UTF_8", "UTF-8"}, {"US_ASCII", "US-ASCII"}, {"ISO_8859_1", "ISO-8859-1"},
                 {"UTF_16", "UTF-16"}, {"UTF_16BE", "UTF-16BE"}, {"UTF_16LE", "UTF-16LE"}}) {
            const jobject cs = j.newObject("java/nio/charset/Charset");
            if (JObject* o = j.get(cs)) { o->permanent = true; o->fields["name"] = j.newString(cname); }
            j.staticFields[kSC + "." + field] = cs;
        }
    }

    // java.util.logging.LogManager
    {
        const std::string kLM = "java/util/logging/LogManager";
        j.superclasses[kLM] = "java/lang/Object";
        j.method(kLM, "getLogManager", "()Ljava/util/logging/LogManager;", [](Jni& j, Ctx&, jobject, const auto&) {
            auto& lm = j.staticFields["hvm.logManager"];
            if (!lm) { lm = j.newObject("java/util/logging/LogManager"); if (JObject* o = j.get(jobject(lm))) o->permanent = true; }
            return JValue(lm);
        });
        j.method(kLM, "readConfiguration", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kLM, "readConfiguration", "(Ljava/io/InputStream;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kLM, "reset", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kLM, "getLogger", "(Ljava/lang/String;)Ljava/util/logging/Logger;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(j.newObject("java/util/logging/Logger"));
        });
        j.method(kLM, "getProperty", "(Ljava/lang/String;)Ljava/lang/String;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    }

    // java.util.Optional
    {
        const std::string kOpt = "java/util/Optional";
        j.superclasses[kOpt] = "java/lang/Object";
        auto makeOpt = [](Jni& j, jobject v) {
            const jobject o = j.newObject("java/util/Optional");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* jo = j.get(o)) jo->fields["value"] = v;
            return o;
        };
        j.method(kOpt, "empty", "()Ljava/util/Optional;", [makeOpt](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(makeOpt(j, 0));
        });
        j.method(kOpt, "of", "(Ljava/lang/Object;)Ljava/util/Optional;", [makeOpt](Jni& j, Ctx&, jobject, const auto& a) {
            if (!a[0]) throw Dex::JavaException{u"Ljava/lang/NullPointerException;"};
            return JValue(makeOpt(j, jobject(a[0])));
        });
        j.method(kOpt, "ofNullable", "(Ljava/lang/Object;)Ljava/util/Optional;", [makeOpt](Jni& j, Ctx&, jobject, const auto& a) {
            return JValue(makeOpt(j, jobject(a[0])));
        });
        j.method(kOpt, "isPresent", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return JValue(o && o->fields["value"] ? 1 : 0);
        });
        j.method(kOpt, "isEmpty", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return JValue(o && o->fields["value"] ? 0 : 1);
        });
        j.method(kOpt, "get", "()Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o || !o->fields["value"]) throw Dex::JavaException{u"Ljava/util/NoSuchElementException;"};
            return JValue(o->fields["value"]);
        });
        j.method(kOpt, "orElse", "(Ljava/lang/Object;)Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return JValue(o && o->fields["value"] ? o->fields["value"] : a[0]);
        });
        j.method(kOpt, "orElseGet", "(Ljava/util/function/Supplier;)Ljava/lang/Object;", [](Jni& j, Ctx& x, jobject self, const auto& a) {
            jobject val = 0;
            { std::lock_guard<std::recursive_mutex> lk(j.mu); if (JObject* o = j.get(self)) val = jobject(o->fields["value"]); }
            if (val) return JValue(val);
            if (!a[0]) return JValue(0);
            return j.invoke(x, j.methodId("java/util/function/Supplier", "get", "()Ljava/lang/Object;", false), jobject(a[0]), {});
        });
        j.method(kOpt, "ifPresent", "(Ljava/util/function/Consumer;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
            jobject val = 0;
            { std::lock_guard<std::recursive_mutex> lk(j.mu); if (JObject* o = j.get(self)) val = jobject(o->fields["value"]); }
            if (val && a[0]) j.invoke(x, j.methodId("java/util/function/Consumer", "accept", "(Ljava/lang/Object;)V", false), jobject(a[0]), {val});
            return JValue(0);
        });
        j.method(kOpt, "map", "(Ljava/util/function/Function;)Ljava/util/Optional;", [makeOpt](Jni& j, Ctx& x, jobject self, const auto& a) {
            jobject val = 0;
            { std::lock_guard<std::recursive_mutex> lk(j.mu); if (JObject* o = j.get(self)) val = jobject(o->fields["value"]); }
            if (!val || !a[0]) return JValue(makeOpt(j, 0));
            const JValue r = j.invoke(x, j.methodId("java/util/function/Function", "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", false), jobject(a[0]), {val});
            return JValue(makeOpt(j, jobject(r)));
        });
        j.method(kOpt, "filter", "(Ljava/util/function/Predicate;)Ljava/util/Optional;", [makeOpt](Jni& j, Ctx& x, jobject self, const auto& a) {
            jobject val = 0;
            { std::lock_guard<std::recursive_mutex> lk(j.mu); if (JObject* o = j.get(self)) val = jobject(o->fields["value"]); }
            if (!val || !a[0]) return JValue(makeOpt(j, 0));
            const JValue ok = j.invoke(x, j.methodId("java/util/function/Predicate", "test", "(Ljava/lang/Object;)Z", false), jobject(a[0]), {val});
            return JValue(makeOpt(j, (ok & 1) ? val : 0));
        });
        j.method(kOpt, "flatMap", "(Ljava/util/function/Function;)Ljava/util/Optional;", [makeOpt](Jni& j, Ctx& x, jobject self, const auto& a) {
            jobject val = 0;
            { std::lock_guard<std::recursive_mutex> lk(j.mu); if (JObject* o = j.get(self)) val = jobject(o->fields["value"]); }
            if (!val || !a[0]) return JValue(makeOpt(j, 0));
            return j.invoke(x, j.methodId("java/util/function/Function", "apply", "(Ljava/lang/Object;)Ljava/lang/Object;", false), jobject(a[0]), {val});
        });
        j.method(kOpt, "orElseThrow", "(Ljava/util/function/Supplier;)Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o || !o->fields["value"]) throw Dex::JavaException{u"Ljava/util/NoSuchElementException;"};
            return JValue(o->fields["value"]);
        });
    }

    // java.util.concurrent.locks.LockSupport
    {
        const std::string kLS = "java/util/concurrent/locks/LockSupport";
        j.superclasses[kLS] = "java/lang/Object";
        j.method(kLS, "park", "()V", [](Jni&, Ctx&, jobject, const auto&) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return JValue(0);
        });
        j.method(kLS, "park", "(Ljava/lang/Object;)V", [](Jni&, Ctx&, jobject, const auto&) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            return JValue(0);
        });
        j.method(kLS, "parkNanos", "(J)V", [](Jni&, Ctx&, jobject, const auto& a) {
            const int64_t ns = std::clamp<int64_t>(int64_t(a[0]), 0, 10'000'000);
            if (ns > 0) std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
            return JValue(0);
        });
        j.method(kLS, "parkNanos", "(Ljava/lang/Object;J)V", [](Jni&, Ctx&, jobject, const auto& a) {
            const int64_t ns = std::clamp<int64_t>(int64_t(a[1]), 0, 10'000'000);
            if (ns > 0) std::this_thread::sleep_for(std::chrono::nanoseconds(ns));
            return JValue(0);
        });
        j.method(kLS, "unpark", "(Ljava/lang/Thread;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    }

    // java.util.concurrent.locks.ReentrantLock
    {
        const std::string kRL = "java/util/concurrent/locks/ReentrantLock";
        j.superclasses[kRL] = "java/util/concurrent/locks/Lock";
        auto lockOf = [](Jni& j, jobject self) -> std::shared_ptr<std::recursive_mutex> {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o) return nullptr;
            if (auto* p = std::any_cast<std::shared_ptr<std::recursive_mutex>>(&o->host)) return *p;
            auto m = std::make_shared<std::recursive_mutex>();
            o->host = m;
            return m;
        };
        j.method(kRL, "<init>", "()V", [lockOf](Jni& j, Ctx&, jobject self, const auto&) { (void)lockOf(j, self); return JValue(0); });
        j.method(kRL, "<init>", "(Z)V", [lockOf](Jni& j, Ctx&, jobject self, const auto&) { (void)lockOf(j, self); return JValue(0); });
        for (const char* cls : {"java/util/concurrent/locks/ReentrantLock", "java/util/concurrent/locks/Lock"}) {
            j.method(cls, "lock", "()V", [lockOf](Jni& j, Ctx&, jobject self, const auto&) {
                if (auto m = lockOf(j, self)) m->lock();
                return JValue(0);
            });
            j.method(cls, "lockInterruptibly", "()V", [lockOf](Jni& j, Ctx&, jobject self, const auto&) {
                if (auto m = lockOf(j, self)) m->lock();
                return JValue(0);
            });
            j.method(cls, "tryLock", "()Z", [lockOf](Jni& j, Ctx&, jobject self, const auto&) {
                if (auto m = lockOf(j, self)) return JValue(m->try_lock() ? 1 : 0);
                return JValue(0);
            });
            j.method(cls, "unlock", "()V", [lockOf](Jni& j, Ctx&, jobject self, const auto&) {
                if (auto m = lockOf(j, self)) m->unlock();
                return JValue(0);
            });
        }
    }

    // java.util.ServiceLoader (reads META-INF/services/<fqcn> from extracted classpath/)
    j.superclasses["java/util/ServiceLoader"] = "java/lang/Object";
    auto makeServiceLoader = [](Jni& j, jobject svcCls) {
        const jobject sl = j.newObject("java/util/ServiceLoader");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(sl)) o->fields["hvm.serviceClass"] = svcCls;
        return sl;
    };
    j.method("java/util/ServiceLoader", "load", "(Ljava/lang/Class;)Ljava/util/ServiceLoader;", [makeServiceLoader](Jni& j, Ctx&, jobject, const auto& a) {
        return JValue(makeServiceLoader(j, jobject(a[0])));
    });
    j.method("java/util/ServiceLoader", "load", "(Ljava/lang/Class;Ljava/lang/ClassLoader;)Ljava/util/ServiceLoader;", [makeServiceLoader](Jni& j, Ctx&, jobject, const auto& a) {
        return JValue(makeServiceLoader(j, jobject(a[0])));
    });
    j.method("java/util/ServiceLoader", "iterator", "()Ljava/util/Iterator;", [](Jni& j, Ctx& x, jobject self, const auto&) {
        jobject svcCls = 0;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) svcCls = jobject(o->fields["hvm.serviceClass"]);
        }
        std::string svcName;
        if (svcCls) {
            const jobject nmObj = jobject(j.invoke(x, j.methodId("java/lang/Class", "getName", "()Ljava/lang/String;", false), svcCls, {}));
            if (nmObj) svcName = j.string(nmObj);
        }
        std::replace(svcName.begin(), svcName.end(), '/', '.');
        std::vector<jobject> providers;
        if (!svcName.empty()) {
            const std::string p1 = x.proc.config().bundlePath + "/classpath/META-INF/services/" + svcName;
            std::ifstream in(p1);
            if (!in) in.open(x.proc.config().bundlePath + "/assets/META-INF/services/" + svcName);
            std::string line;
            while (std::getline(in, line)) {
                if (auto hash = line.find('#'); hash != std::string::npos) line.resize(hash);
                size_t s = 0;
                while (s < line.size() && std::isspace(static_cast<unsigned char>(line[s]))) ++s;
                size_t e = line.size();
                while (e > s && std::isspace(static_cast<unsigned char>(line[e - 1]))) --e;
                if (e <= s) continue;
                std::string impl = line.substr(s, e - s);
                std::replace(impl.begin(), impl.end(), '.', '/');
                try {
                    jobject inst = 0;
                    if (!Dex::instantiateFromJni(j, x, impl, "()V", {}, inst)) {
                        inst = j.newObject(impl);
                        j.invoke(x, j.methodId(impl, "<init>", "()V", false), inst, {});
                    }
                    if (inst) providers.push_back(inst);
                } catch (...) {}
            }
        }
        const jobject it = j.newObject("java/util/Iterator");
        auto st = std::make_shared<std::vector<jobject>>(std::move(providers));
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(it)) { o->host = st; o->fields["hvm.idx"] = 0; }
        }
        return JValue(it);
    });
    j.method("java/util/Iterator", "hasNext", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) {
            if (auto* st = std::any_cast<std::shared_ptr<std::vector<jobject>>>(&o->host))
                return JValue(o->fields["hvm.idx"] < (*st)->size() ? 1 : 0);
        }
        return JValue(0);
    });
    j.method("java/util/Iterator", "next", "()Ljava/lang/Object;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) {
            if (auto* st = std::any_cast<std::shared_ptr<std::vector<jobject>>>(&o->host)) {
                const size_t idx = size_t(o->fields["hvm.idx"]);
                if (idx < (*st)->size()) {
                    o->fields["hvm.idx"] = idx + 1;
                    return JValue((*st)->at(idx));
                }
            }
        }
        return JValue(0);
    });
    j.superclasses["java/util/concurrent/ThreadLocalRandom"] = "java/util/Random";
    j.method("java/util/concurrent/ThreadLocalRandom", "current", "()Ljava/util/concurrent/ThreadLocalRandom;", [](Jni& j, Ctx&, jobject, const auto&) {
        auto& inst = j.staticFields["hvm.tlr"];
        if (!inst) {
            inst = j.newObject("java/util/concurrent/ThreadLocalRandom");
            if (JObject* o = j.get(jobject(inst))) o->permanent = true;
        }
        return JValue(inst);
    });

    // java.nio.channels.Selector (offline stub for ArcNet / KryoNet)
    {
        const std::string kSel = "java/nio/channels/Selector";
        j.superclasses[kSel] = "java/lang/Object";
        j.method(kSel, "open", "()Ljava/nio/channels/Selector;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(j.newObject("java/nio/channels/Selector"));
        });
        j.method(kSel, "isOpen", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
        j.method(kSel, "close", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kSel, "wakeup", "()Ljava/nio/channels/Selector;", [](Jni&, Ctx&, jobject self, const auto&) { return JValue(self); });
        j.method(kSel, "select", "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kSel, "select", "(J)I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kSel, "selectNow", "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
        j.method(kSel, "selectedKeys", "()Ljava/util/Set;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(j.newObject("java/util/HashSet"));
        });
        j.method(kSel, "keys", "()Ljava/util/Set;", [](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(j.newObject("java/util/HashSet"));
        });
    }

    // java.net.InetAddress / InetSocketAddress (offline loopback)
    {
        const std::string kIa = "java/net/InetAddress";
        j.superclasses[kIa] = "java/lang/Object";
        auto makeAddr = [](Jni& j, const std::string& host) {
            const jobject a = j.newObject("java/net/InetAddress");
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(a)) o->fields["host"] = j.newString(host.empty() ? "127.0.0.1" : host);
            return a;
        };
        j.method(kIa, "getByName", "(Ljava/lang/String;)Ljava/net/InetAddress;", [makeAddr](Jni& j, Ctx&, jobject, const auto& a) {
            return JValue(makeAddr(j, str(j, a[0])));
        });
        j.method(kIa, "getLocalHost", "()Ljava/net/InetAddress;", [makeAddr](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(makeAddr(j, "127.0.0.1"));
        });
        j.method(kIa, "getLoopbackAddress", "()Ljava/net/InetAddress;", [makeAddr](Jni& j, Ctx&, jobject, const auto&) {
            return JValue(makeAddr(j, "127.0.0.1"));
        });
        j.method(kIa, "getHostAddress", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return JValue(o && o->fields["host"] ? o->fields["host"] : j.newString("127.0.0.1"));
        });
        j.method(kIa, "getHostName", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            return JValue(o && o->fields["host"] ? o->fields["host"] : j.newString("localhost"));
        });
        j.method(kIa, "getAddress", "()[B", [](Jni& j, Ctx&, jobject, const auto&) {
            const jobject arr = j.newArray('B', 4);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(arr)) { o->data = {127, 0, 0, 1}; }
            return JValue(arr);
        });
        j.method(kIa, "isLoopbackAddress", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
        j.method(kIa, "isAnyLocalAddress", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    }
}

} // namespace Hydrogen::Runtime::Android
