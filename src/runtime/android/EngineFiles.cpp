// The native half of libcore.io.EngineFile and LogOutput (boot/java): files by their descriptor, for RandomAccessFile and
// FileChannel, and the lines of System.out.
#include "runtime/android/JavaExtras.hpp"
#include "runtime/android/Jni.hpp"
#include "runtime/android/dex/JavaText.hpp"
#include "runtime/android/dex/Machine.hpp"
#include "runtime/android/dex/TextCodec.hpp"
#include "runtime/foundation/UnicodeNormalize.hpp"
#include "runtime/libc/Digests.hpp"
#include <fcntl.h>
#include <filesystem>
#include <sys/stat.h>
#include <unistd.h>
#include <zlib.h>

namespace Hydrogen::Runtime::Android {
namespace {

const std::string kDescriptor = "java/io/FileDescriptor";

int descriptorOf(Jni& j, JValue object) {
    std::lock_guard<std::recursive_mutex> lock(j.mu);
    const JObject* o = j.get(jobject(object));
    if (!o) return -1;
    const auto it = o->fields.find("descriptor");
    return it == o->fields.end() ? -1 : int(int32_t(uint32_t(it->second)));
}

uint8_t* bytesOf(Jni& j, JValue array, JValue at, JValue count) {
    JObject* o = j.get(jobject(array));
    const uint64_t first = uint32_t(at), many = uint32_t(count);
    return o && first + many <= o->data.size() ? o->data.data() + first : nullptr;
}

jobject keepDigest(Jni& j, std::unique_ptr<Digest> digest) {
    if (!digest) return 0;
    const jobject made = j.newObject("java/lang/Object");
    std::lock_guard<std::recursive_mutex> lock(j.mu);
    j.get(made)->host = std::shared_ptr<Digest>(std::move(digest));
    return made;
}

std::shared_ptr<Digest> digestOf(Jni& j, JValue object) {
    std::lock_guard<std::recursive_mutex> lock(j.mu);
    JObject* o = j.get(jobject(object));
    const auto* digest = o ? std::any_cast<std::shared_ptr<Digest>>(&o->host) : nullptr;
    if (!digest) throw Dex::JavaException{u"Ljava/lang/IllegalStateException;"};
    return *digest;
}

} // namespace

jobject newDescriptor(Jni& j, int fd) {
    const jobject made = j.newObject(kDescriptor);
    std::lock_guard<std::recursive_mutex> lock(j.mu);
    j.get(made)->fields["descriptor"] = uint32_t(fd);
    return made;
}

void registerEngineFiles(Process& p, Jni& j) {
    const std::string codec = "libcore/io/TextCodec";
    j.method(codec, "nameOf", "(Ljava/lang/String;)Ljava/lang/String;", [&p](Jni& j, Ctx&, jobject, const auto& a) {
        const std::string name = Dex::TextCodec::nameOf(j.string(jobject(a[0])));
        if (!name.empty() && !Dex::TextCodec::hasTable(name)) p.reportMissing("character set " + name + " (UTF-8 takes its place)");
        return name.empty() ? JValue(0) : JValue(j.newString(name));
    });
    j.method(codec, "namesOf", "(Ljava/lang/String;)Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto& a) { return JValue(j.newString(Dex::TextCodec::namesOf(j.string(jobject(a[0]))))); });
    j.method(codec, "decode", "(Ljava/lang/String;[BIIZZ[C[I)I", [](Jni& j, Ctx&, jobject, const auto& a) {
        const std::string charset = j.string(jobject(a[0]));
        std::lock_guard<std::recursive_mutex> lock(j.mu);
        const uint8_t* from = bytesOf(j, a[1], a[2], a[3]);
        JObject *to = j.get(jobject(a[6])), *used = j.get(jobject(a[7]));
        if (!from || !to || !used || used->data.size() < 4) throw Dex::JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
        size_t taken = 0;
        const std::u16string text = Dex::TextCodec::decode({reinterpret_cast<const char*>(from), uint32_t(a[3])}, charset, a[4] & 1, a[5] & 1, &taken);
        if (text.size() * 2 > to->data.size()) throw Dex::JavaException{u"Ljava/lang/IndexOutOfBoundsException;"};
        std::memcpy(to->data.data(), text.data(), text.size() * 2);
        const uint32_t count = uint32_t(taken);
        std::memcpy(used->data.data(), &count, 4);
        return JValue(uint32_t(text.size()));
    });

    const std::string sum = "libcore/io/EngineDigest";
    j.method(sum, "open", "(Ljava/lang/String;)Ljava/lang/Object;", [](Jni& j, Ctx&, jobject, const auto& a) { return JValue(keepDigest(j, makeDigest(j.string(jobject(a[0]))))); });
    j.method(sum, "copy", "(Ljava/lang/Object;)Ljava/lang/Object;", [](Jni& j, Ctx&, jobject, const auto& a) { return JValue(keepDigest(j, digestOf(j, a[0])->copy())); });
    j.method(sum, "length", "(Ljava/lang/Object;)I", [](Jni& j, Ctx&, jobject, const auto& a) { return JValue(digestOf(j, a[0])->size()); });
    j.method(sum, "add", "(Ljava/lang/Object;[BII)V", [](Jni& j, Ctx&, jobject, const auto& a) {
        const auto digest = digestOf(j, a[0]);
        std::lock_guard<std::recursive_mutex> lock(j.mu);
        if (const uint8_t* from = bytesOf(j, a[1], a[2], a[3])) digest->update(from, uint32_t(a[3]));
        return JValue(0);
    });
    for (const bool crc : {true, false})
        j.method(sum, crc ? "crc32" : "adler32", "(I[BII)I", [crc](Jni& j, Ctx&, jobject, const auto& a) {
            std::lock_guard<std::recursive_mutex> lock(j.mu);
            const uint8_t* from = bytesOf(j, a[1], a[2], a[3]);
            const auto was = uLong(uint32_t(a[0]));
            return JValue(from ? uint32_t(crc ? ::crc32(was, from, uInt(a[3])) : ::adler32(was, from, uInt(a[3]))) : uint32_t(was));
        });
    j.method(sum, "end", "(Ljava/lang/Object;)[B", [](Jni& j, Ctx&, jobject, const auto& a) {
        const auto bytes = digestOf(j, a[0])->finish();
        const jobject out = j.newArray('B', uint32_t(bytes.size()));
        std::lock_guard<std::recursive_mutex> lock(j.mu);
        std::ranges::copy(bytes, j.get(out)->data.begin());
        return JValue(out);
    });

    const std::string parcel = "android/os/ParcelFileDescriptor";
    j.method(parcel, "number", "(Ljava/io/FileDescriptor;)I", [](Jni& j, Ctx&, jobject, const auto& a) { return JValue(uint32_t(descriptorOf(j, a[0]))); });
    j.method(parcel, "of", "(IZ)Ljava/io/FileDescriptor;", [](Jni& j, Ctx&, jobject, const auto& a) {
        const int fd = int(int32_t(uint32_t(a[0]))), now = a[1] & 1 ? ::dup(fd) : fd;
        return JValue(now < 0 ? 0 : newDescriptor(j, now));
    });
    j.method(parcel, "forget", "(Ljava/io/FileDescriptor;)V", [](Jni& j, Ctx&, jobject, const auto& a) {
        std::lock_guard<std::recursive_mutex> lock(j.mu);
        if (JObject* o = j.get(jobject(a[0]))) o->fields["descriptor"] = uint32_t(-1);
        return JValue(0);
    });

    const std::string file = "libcore/io/EngineFile";
    j.method(file, "open0", "(Ljava/lang/String;I)Ljava/io/FileDescriptor;", [&p](Jni& j, Ctx&, jobject, const auto& a) {
        const std::string path = p.hostPath(j.string(jobject(a[0])));
        const int fd = ::open(path.c_str(), a[1] & 1 ? O_RDWR | O_CREAT | O_CLOEXEC | (a[1] & 2 ? O_SYNC : 0) : O_RDONLY | O_CLOEXEC, 0644);
        struct stat info{};
        if (fd >= 0 && (::fstat(fd, &info) != 0 || S_ISDIR(info.st_mode))) {
            ::close(fd);
            return JValue(0);
        }
        return fd < 0 ? JValue(0) : JValue(newDescriptor(j, fd));
    });
    j.method(file, "read0", "(Ljava/io/FileDescriptor;[BII)I", [](Jni& j, Ctx&, jobject, const auto& a) {
        const int fd = descriptorOf(j, a[0]);
        std::lock_guard<std::recursive_mutex> lock(j.mu);
        uint8_t* to = bytesOf(j, a[1], a[2], a[3]);
        const ssize_t got = fd < 0 || !to ? -1 : ::read(fd, to, uint32_t(a[3]));
        return JValue(uint32_t(got < 0 ? -2 : got == 0 ? -1 : int32_t(got)));
    });
    j.method(file, "write0", "(Ljava/io/FileDescriptor;[BII)I", [](Jni& j, Ctx&, jobject, const auto& a) {
        const int fd = descriptorOf(j, a[0]);
        std::lock_guard<std::recursive_mutex> lock(j.mu);
        const uint8_t* from = bytesOf(j, a[1], a[2], a[3]);
        return JValue(uint32_t(fd < 0 || !from ? -1 : int32_t(::write(fd, from, uint32_t(a[3])))));
    });
    j.method(file, "seek0", "(Ljava/io/FileDescriptor;JZ)J", [](Jni& j, Ctx&, jobject, const auto& a) {
        const int fd = descriptorOf(j, a[0]);
        return JValue(uint64_t(fd < 0 ? -1 : int64_t(::lseek(fd, off_t(int64_t(a[1])), a[2] & 1 ? SEEK_CUR : SEEK_SET))));
    });
    j.method(file, "length0", "(Ljava/io/FileDescriptor;)J", [](Jni& j, Ctx&, jobject, const auto& a) {
        const int fd = descriptorOf(j, a[0]);
        struct stat info{};
        return JValue(uint64_t(fd < 0 || ::fstat(fd, &info) != 0 ? -1 : int64_t(info.st_size)));
    });
    j.method(file, "setLength0", "(Ljava/io/FileDescriptor;J)Z", [](Jni& j, Ctx&, jobject, const auto& a) {
        const int fd = descriptorOf(j, a[0]);
        return JValue(fd >= 0 && ::ftruncate(fd, off_t(int64_t(a[1]))) == 0);
    });
    // A copy of the part: read only, so a game can't tell.
    j.method(file, "map0", "(Ljava/io/FileDescriptor;JI)Ljava/nio/MappedByteBuffer;", [](Jni& j, Ctx& x, jobject, const auto& a) {
        const int fd = descriptorOf(j, a[0]);
        const uint32_t count = uint32_t(a[2]);
        struct stat info{};
        if (fd < 0 || ::fstat(fd, &info) != 0 || int64_t(a[1]) + int64_t(count) > int64_t(info.st_size)) return JValue(0);
        const jobject made = jobject(j.invoke(x, j.methodId("java/nio/ByteBuffer", "allocateDirect", "(I)Ljava/nio/ByteBuffer;", true), 0, {count}));
        uint32_t address = 0;
        {
            std::lock_guard<std::recursive_mutex> lock(j.mu);
            JObject* o = j.get(made);
            if (!o) return JValue(0);
            o->cls = "java/nio/MappedByteBuffer";
            address = uint32_t(o->fields["hvm.address"]);
        }
        if (count && !address) return JValue(0);
        for (uint32_t done = 0; done < count;) {
            const ssize_t got = ::pread(fd, x.mem.host(address + done), count - done, off_t(int64_t(a[1])) + off_t(done));
            if (got <= 0) return JValue(0);
            done += uint32_t(got);
        }
        return JValue(made);
    });
    j.method(file, "close0", "(Ljava/io/FileDescriptor;)V", [](Jni& j, Ctx&, jobject, const auto& a) {
        int fd = -1;
        {
            std::lock_guard<std::recursive_mutex> lock(j.mu);
            fd = descriptorOf(j, a[0]);
            if (JObject* o = j.get(jobject(a[0]))) o->fields["descriptor"] = uint32_t(-1);
        }
        if (fd >= 0) ::close(fd);
        return JValue(0);
    });

    j.method(kDescriptor, "<init>", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lock(j.mu);
        if (JObject* o = j.get(self)) o->fields["descriptor"] = uint32_t(-1);
        return JValue(0);
    });
    j.method(kDescriptor, "valid", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(descriptorOf(j, self) >= 0); });
    j.method(kDescriptor, "sync", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
        const int fd = descriptorOf(j, self);
        if (fd < 0 || ::fsync(fd) != 0) throw Dex::JavaException{u"Ljava/io/SyncFailedException;"};
        return JValue(0);
    });

    // ICU's numbers for the forms: 2 NFD, 3 NFKD, 4 NFC, 5 NFKC.
    static const auto normal = [](const std::u16string& text, uint32_t form) {
        using Foundation::NormalizationForm;
        constexpr NormalizationForm forms[] = {NormalizationForm::D, NormalizationForm::KD, NormalizationForm::C, NormalizationForm::KC};
        return Foundation::unicodeNormalize(text, forms[(form - 2) & 3]);
    };
    j.method("libcore/icu/NativeNormalizer", "normalizeImpl", "(Ljava/lang/String;I)Ljava/lang/String;", [](Jni& j, Ctx&, jobject, const auto& a) {
        return JValue(j.newString(Dex::JavaText::toUtf8(normal(Dex::JavaText::fromUtf8(j.string(jobject(a[0]))), uint32_t(a[1])))));
    });
    j.method("libcore/icu/NativeNormalizer", "isNormalizedImpl", "(Ljava/lang/String;I)Z", [](Jni& j, Ctx&, jobject, const auto& a) {
        const std::u16string text = Dex::JavaText::fromUtf8(j.string(jobject(a[0])));
        return JValue(normal(text, uint32_t(a[1])) == text);
    });

    j.method("libcore/io/LogOutput", "log", "(Ljava/lang/String;)V", [](Jni& j, Ctx& x, jobject, const auto& a) {
        x.proc.logf(LogLevel::Info, "AndroidLog/i [System.out]: %s", j.string(jobject(a[0])).c_str());
        return JValue(0);
    });
}

} // namespace Hydrogen::Runtime::Android
