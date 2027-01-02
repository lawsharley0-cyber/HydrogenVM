// HydrogenVM — <stdio.h>. Guest FILE* values are addresses of small guest
// blocks (sizeof(FILE) == 88 on iOS) mapped to host FILE objects. stdout and
// stderr go to the process log, line by line.
#include "Format.hpp"
#include "runtime/Support.hpp"
#include "runtime/Process.hpp"
#include "Network.hpp"
#include <cerrno>
#include <cmath>
#include <cstdio>
#if !defined(__APPLE__)
#include <stdio_ext.h>
#endif
#include <cstring>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <sys/stat.h>
#include <unistd.h>

namespace Hydrogen::Runtime {
namespace {

constexpr uint32_t kFileSize = 88;

struct Stdio {
    explicit Stdio(Process& p) : proc(p) {}
    Process& proc;
    std::recursive_mutex mu;   // a funopen stream's own functions use other files
    struct File { std::FILE* f = nullptr; int stream = 0; /*1 stdout 2 stderr*/ std::string pending; std::string unget; /* pushed-back bytes, the last one read first */ bool eof = false; uint64_t fileHandle = 0; int64_t bytesRead = 0; uint32_t line = 0; /* fgetln's { char*, capacity } */ };
    std::unordered_map<uint32_t, File> files;
    uint32_t sF = 0;   // __sF[3]

    File* get(uint32_t fp) {
        auto it = files.find(fp);
        return it == files.end() ? nullptr : &it->second;
    }
    void emit(File& f, const std::string& s) {
        f.pending += s;
        size_t nl;
        while ((nl = f.pending.find('\n')) != std::string::npos) {
            proc.log(f.stream == 2 ? LogLevel::GuestStderr : LogLevel::GuestStdout, f.pending.substr(0, nl + 1));
            f.pending.erase(0, nl + 1);
        }
        if (f.pending.size() > 4096) flush(f);
    }
    bool flush(File& f) {
        if (f.stream && !f.pending.empty()) {
            proc.log(f.stream == 2 ? LogLevel::GuestStderr : LogLevel::GuestStdout, f.pending);
            f.pending.clear();
        }
        return !f.f || std::fflush(f.f) == 0;
    }
    // Returns bytes written.
    size_t write(uint32_t fp, const void* data, size_t n) {
        std::lock_guard<std::recursive_mutex> lk(mu);
        File* f = get(fp);
        if (!f) return 0;
        if (f->stream) { emit(*f, std::string(static_cast<const char*>(data), n)); return n; }
        if (!f->f) return 0;
        return std::fwrite(data, 1, n, f->f);
    }
};

Stdio& S(Ctx& x) { return x.proc.service<Stdio>(); }
// A thread without an errno cell (the host test harness calling in directly) has nowhere to write.
inline void setErrno(Ctx& x, int e) { if (const uint32_t a = x.proc.currentThread().errnoAddr) x.mem.write<uint32_t>(a, uint32_t(e)); }

uint32_t newFile(Ctx& x, std::FILE* f) {
    const uint32_t fp = x.proc.heap().allocZeroed(kFileSize);
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    S(x).files[fp].f = f;
    return fp;
}

int32_t outString(Ctx& x, uint32_t fp, const std::string& s) {
    const size_t n = S(x).write(fp, s.data(), s.size());
    return n == s.size() ? int32_t(n) : -1;
}

// ---------------------------------------------------------------- printf ---

int32_t f_printf(Ctx& x, GuestPtr fmt, VarArgs va) {
    return outString(x, S(x).sF + kFileSize, formatGuest(x.proc, x.proc.readCString(fmt), va.args));
}
int32_t f_vprintf(Ctx& x, GuestPtr fmt, VaList ap) {
    ArgReader a(x.mem, ap.ptr);
    return outString(x, S(x).sF + kFileSize, formatGuest(x.proc, x.proc.readCString(fmt), a));
}
int32_t f_fprintf(Ctx& x, GuestPtr fp, GuestPtr fmt, VarArgs va) { return outString(x, fp, formatGuest(x.proc, x.proc.readCString(fmt), va.args)); }
int32_t f_vfprintf(Ctx& x, GuestPtr fp, GuestPtr fmt, VaList ap) {
    ArgReader a(x.mem, ap.ptr);
    return outString(x, fp, formatGuest(x.proc, x.proc.readCString(fmt), a));
}
// `snprintf` may truncate successfully. Only the bytes actually written need
// guest backing; _chk additionally rejects n > the compiler's object size.
int32_t storeFormatted(Ctx& x, GuestPtr buf, uint32_t n, uint32_t objectSize,
                       bool bounded, const std::string& s) {
    if (takeFormatEncodingError()) { setErrno(x, 92 /* Darwin EILSEQ */); return -1; }
    if (bounded && n > objectSize) throw std::runtime_error("__snprintf_chk object bound exceeded");
    if (s.size() > size_t(INT32_MAX)) return -1; // EOVERFLOW-style return
    const uint64_t required = bounded ? (n ? std::min<size_t>(s.size(), size_t(n) - 1) + 1 : 0)
                                      : uint64_t(s.size()) + 1;
    if (required) {
        if (!buf) throw std::runtime_error("null formatted guest destination");
        if (!bounded && required > objectSize)
            throw std::runtime_error("__sprintf_chk object bound exceeded");
        // Keep allocation and page-map locks through the write. A concurrent
        // free or unmap must not invalidate a separate bounds-check result.
        const size_t copied = size_t(required - 1);
        const bool safe = x.proc.heap().owns(buf)
            ? x.proc.heap().copyCStringWithinAllocation(buf, s.data(), copied)
            : x.mem.copyCStringWritable(buf, s.data(), copied);
        if (!safe) throw std::runtime_error("formatted write exceeds guest allocation or writable mapping");
    }
    return int32_t(s.size());
}
int32_t f_sprintf(Ctx& x, GuestPtr buf, GuestPtr fmt, VarArgs va) { return storeFormatted(x, buf, 0, UINT32_MAX, false, formatGuest(x.proc, x.proc.readCString(fmt), va.args)); }
int32_t f_sprintf_chk(Ctx& x, GuestPtr buf, int32_t, uint32_t os, GuestPtr fmt, VarArgs va) { return storeFormatted(x, buf, 0, os, false, formatGuest(x.proc, x.proc.readCString(fmt), va.args)); }
int32_t f_snprintf(Ctx& x, GuestPtr buf, uint32_t n, GuestPtr fmt, VarArgs va) { return storeFormatted(x, buf, n, UINT32_MAX, true, formatGuest(x.proc, x.proc.readCString(fmt), va.args)); }
int32_t f_snprintf_chk(Ctx& x, GuestPtr buf, uint32_t n, int32_t, uint32_t os, GuestPtr fmt, VarArgs va) { return storeFormatted(x, buf, n, os, true, formatGuest(x.proc, x.proc.readCString(fmt), va.args)); }
int32_t f_vsprintf(Ctx& x, GuestPtr buf, GuestPtr fmt, VaList ap) { ArgReader a(x.mem, ap.ptr); return storeFormatted(x, buf, 0, UINT32_MAX, false, formatGuest(x.proc, x.proc.readCString(fmt), a)); }
int32_t f_vsprintf_chk(Ctx& x, GuestPtr buf, int32_t, uint32_t os, GuestPtr fmt, VaList ap) { ArgReader a(x.mem, ap.ptr); return storeFormatted(x, buf, 0, os, false, formatGuest(x.proc, x.proc.readCString(fmt), a)); }
int32_t f_vsnprintf(Ctx& x, GuestPtr buf, uint32_t n, GuestPtr fmt, VaList ap) { ArgReader a(x.mem, ap.ptr); return storeFormatted(x, buf, n, UINT32_MAX, true, formatGuest(x.proc, x.proc.readCString(fmt), a)); }
int32_t f_vsnprintf_chk(Ctx& x, GuestPtr buf, uint32_t n, int32_t, uint32_t os, GuestPtr fmt, VaList ap) { ArgReader a(x.mem, ap.ptr); return storeFormatted(x, buf, n, os, true, formatGuest(x.proc, x.proc.readCString(fmt), a)); }
int32_t f_asprintf(Ctx& x, GuestPtr out, GuestPtr fmt, VarArgs va) {
    const std::string s = formatGuest(x.proc, x.proc.readCString(fmt), va.args);
    x.mem.write<uint32_t>(out, x.proc.allocCString(s));
    return int32_t(s.size());
}
int32_t f_vasprintf(Ctx& x, GuestPtr out, GuestPtr fmt, VaList ap) {
    ArgReader a(x.mem, ap.ptr);
    const std::string s = formatGuest(x.proc, x.proc.readCString(fmt), a);
    x.mem.write<uint32_t>(out, x.proc.allocCString(s));
    return int32_t(s.size());
}

int32_t f_puts(Ctx& x, GuestPtr s) { return outString(x, S(x).sF + kFileSize, x.proc.readCString(s) + "\n") < 0 ? -1 : 1; }
int32_t f_putchar(Ctx& x, int32_t c) { const char ch = char(c); return S(x).write(S(x).sF + kFileSize, &ch, 1) ? (c & 0xFF) : -1; }
int32_t f_fputs(Ctx& x, GuestPtr s, GuestPtr fp) { return outString(x, fp, x.proc.readCString(s)) < 0 ? -1 : 1; }
int32_t f_fputc(Ctx& x, int32_t c, GuestPtr fp) { const char ch = char(c); return S(x).write(fp, &ch, 1) ? (c & 0xFF) : -1; }
int32_t f_swbuf(Ctx& x, int32_t c, GuestPtr fp) { return f_fputc(x, c, fp); }
uint32_t f_fwrite(Ctx& x, GuestPtr ptr, uint32_t size, uint32_t n, GuestPtr fp) {
    const uint64_t total = uint64_t(size) * n;
    if (!total) return 0;
    return uint32_t(S(x).write(fp, x.mem.host(ptr), size_t(total)) / size);
}
void f_perror(Ctx& x, GuestPtr s) {
    const int e = int(x.mem.read<uint32_t>(x.proc.currentThread().errnoAddr));
    std::string msg = s ? x.proc.readCString(s) + ": " : "";
    outString(x, S(x).sF + 2 * kFileSize, msg + std::strerror(e) + "\n");
}

// ----------------------------------------------------------------- files ---

uint32_t f_fopen(Ctx& x, GuestPtr path, GuestPtr mode) {
    const std::string p = x.proc.hostPath(x.proc.readCString(path)), m = x.proc.readCString(mode);
    std::FILE* f = std::fopen(p.c_str(), m.c_str());
    if (!f) { x.proc.recordFileOpen(p, "fopen", errno, -1, 0, false); setErrno(x, errno); return 0; }
    int64_t sz = -1;
    struct stat st;
    if (::fstat(fileno(f), &st) == 0) sz = st.st_size;
    const uint64_t h = x.proc.recordFileOpen(p, "fopen", 0, sz, 0, true);
    const uint32_t fp = newFile(x, f);
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* sf = S(x).get(fp);
    if (sf) { sf->fileHandle = h; sf->bytesRead = 0; }
    return fp;
}
uint32_t f_fdopen(Ctx& x, int32_t fd, GuestPtr mode) {
    // Host stdio would bypass interruptible socket IO and transfer close
    // ownership out of the socket registry. Reject it until integrated.
    if (isNetworkSocket(x.proc, fd)) { setErrno(x, 45); return 0; }
    std::FILE* f = ::fdopen(fd, x.proc.readCString(mode).c_str());
    if (!f) { setErrno(x, errno); return 0; }
    return newFile(x, f);
}
uint32_t f_popen(Ctx& x, GuestPtr, GuestPtr) { setErrno(x, 78 /* ENOSYS */); return 0; }
int32_t f_pclose(Ctx& x, GuestPtr) { setErrno(x, 10 /* ECHILD */); return -1; }
uint32_t f_freopen(Ctx& x, GuestPtr path, GuestPtr mode, GuestPtr fp) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    if (!f) return 0;
    if (f->stream) return fp;   // redirecting stdout/stderr: keep logging
    std::FILE* nf = std::freopen(x.proc.hostPath(x.proc.readCString(path)).c_str(), x.proc.readCString(mode).c_str(), f->f);
    if (!nf) { setErrno(x, errno); return 0; }
    f->f = nf;
    return fp;
}
// A stream that the game's own functions read and write. The host's stdio buffers it, as it does a file.
struct OwnStream {
    Process& proc;
    uint32_t cookie, read, write, seek, close;
    bool wide;   // positions of 64 bits: iOS, and Android's funopen64
    uint64_t call(uint32_t fn, const std::vector<uint32_t>& args) {
        // Not through the C library's frames: what ends the game here comes again with the next call into it.
        try { return proc.callGuest(proc.currentThread().cpu, fn, args); }
        catch (const std::exception& e) { proc.logf(LogLevel::Warning, "funopen: the stream's own function stopped: %s", e.what()); }
        errno = EIO;
        return ~0ull;
    }
    static long readSome(void* self, char* to, size_t n) {
        auto& s = *static_cast<OwnStream*>(self);
        if (!s.read) { errno = EBADF; return -1; }
        n = std::min<size_t>(n, 1u << 20);
        const uint32_t at = s.proc.heap().alloc(uint32_t(n));
        const int32_t got = std::min(int32_t(s.call(s.read, {s.cookie, at, uint32_t(n)})), int32_t(n));
        if (got > 0) std::memcpy(to, s.proc.mem().host(at), size_t(got));
        s.proc.heap().free(at);
        return got;
    }
    static long writeSome(void* self, const char* from, size_t n) {
        auto& s = *static_cast<OwnStream*>(self);
        if (!s.write) { errno = EBADF; return -1; }
        n = std::min<size_t>(n, 1u << 20);
        const uint32_t at = s.proc.heap().alloc(uint32_t(n));
        std::memcpy(s.proc.mem().host(at), from, n);
        const int32_t done = std::min(int32_t(s.call(s.write, {s.cookie, at, uint32_t(n)})), int32_t(n));
        s.proc.heap().free(at);
        return done;
    }
    int64_t seekTo(int64_t to, int whence) {
        if (!seek) { errno = ESPIPE; return -1; }
        if (!wide) return int32_t(call(seek, {cookie, uint32_t(int32_t(to)), uint32_t(whence)}));
        // iOS puts 64 bits into the next two registers, Android into an even pair.
        const auto args = proc.isAndroid() ? std::vector<uint32_t>{cookie, 0, uint32_t(to), uint32_t(uint64_t(to) >> 32), uint32_t(whence)}
                                           : std::vector<uint32_t>{cookie, uint32_t(to), uint32_t(uint64_t(to) >> 32), uint32_t(whence)};
        return int64_t(call(seek, args));
    }
    static int closeIt(void* self) {
        const std::unique_ptr<OwnStream> s(static_cast<OwnStream*>(self));
        return s->close ? int32_t(s->call(s->close, {s->cookie})) : 0;
    }
};
uint32_t openOwn(Ctx& x, uint32_t cookie, uint32_t read, uint32_t write, uint32_t seek, uint32_t close, bool wide) {
    if (!read && !write) { setErrno(x, EINVAL); return 0; }
    auto own = std::make_unique<OwnStream>(OwnStream{x.proc, cookie, read, write, seek, close, wide});
#if defined(__APPLE__) || defined(__ANDROID__)
    std::FILE* f = ::funopen(own.get(), read ? +[](void* s, char* to, int n) { return int(OwnStream::readSome(s, to, size_t(n))); } : nullptr,
                             write ? +[](void* s, const char* from, int n) { return int(OwnStream::writeSome(s, from, size_t(n))); } : nullptr,
                             seek ? +[](void* s, fpos_t to, int whence) { return fpos_t(static_cast<OwnStream*>(s)->seekTo(int64_t(to), whence)); } : nullptr,
                             OwnStream::closeIt);
#else
    cookie_io_functions_t with{};
    with.read = [](void* s, char* to, size_t n) { return ssize_t(OwnStream::readSome(s, to, n)); };
    with.write = [](void* s, const char* from, size_t n) { return ssize_t(std::max(OwnStream::writeSome(s, from, n), 0l)); };
    if (seek) with.seek = [](void* s, off64_t* at, int whence) {
        const int64_t now = static_cast<OwnStream*>(s)->seekTo(*at, whence);
        return now < 0 ? -1 : (*at = now, 0);
    };
    with.close = OwnStream::closeIt;
    std::FILE* f = ::fopencookie(own.get(), read && write ? "r+" : read ? "r" : "w", with);
#endif
    if (!f) { setErrno(x, errno); return 0; }
    own.release();   // closeIt has it
    return newFile(x, f);
}
uint32_t f_funopen(Ctx& x, uint32_t cookie, uint32_t read, uint32_t write, uint32_t seek, uint32_t close) { return openOwn(x, cookie, read, write, seek, close, !x.proc.isAndroid()); }
uint32_t f_funopen64(Ctx& x, uint32_t cookie, uint32_t read, uint32_t write, uint32_t seek, uint32_t close) { return openOwn(x, cookie, read, write, seek, close, true); }
int32_t f_fclose(Ctx& x, GuestPtr fp) {
    std::unique_lock<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    if (!f) return -1;
    if (f->stream) { S(x).flush(*f); return 0; }
    if (f->f) x.proc.recordFileClose(f->fileHandle);
    const int r = f->f ? std::fclose(f->f) : 0;
    const uint32_t line = f->line;
    S(x).files.erase(fp);
    lk.unlock();
    if (line) { x.proc.heap().free(x.mem.read<uint32_t>(line)); x.proc.heap().free(line); }
    x.proc.heap().free(fp);
    return r;
}
uint32_t f_fread(Ctx& x, GuestPtr ptr, uint32_t size, uint32_t n, GuestPtr fp) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    if (!f || !f->f || !size || !n) return 0;
    char* dst = reinterpret_cast<char*>(x.mem.host(ptr));
    size_t total = size_t(size) * n, got = 0;
    // Darwin's ungetc takes any number of bytes back (PvZ's XML reader returns three after
    // looking for a byte-order mark); they are read again in reverse order of pushing.
    while (!f->unget.empty() && got < total) { dst[got++] = f->unget.back(); f->unget.pop_back(); }
    got += std::fread(dst + got, 1, total - got, f->f);
    if (got < total) f->eof = std::feof(f->f);
    f->bytesRead += got;
    x.proc.updateFileRead(f->fileHandle, f->bytesRead);
    return uint32_t(got / size);
}
int32_t f_fgetc(Ctx& x, GuestPtr fp) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    if (!f || !f->f) return -1;
    if (!f->unget.empty()) { const int c = uint8_t(f->unget.back()); f->unget.pop_back(); return c; }
    const int c = std::fgetc(f->f);
    if (c == EOF) f->eof = true;
    else if ((++f->bytesRead & 0xFFF) == 0) x.proc.updateFileRead(f->fileHandle, f->bytesRead);   // counted; published every 4 KB
    return c;
}
int32_t f_srget(Ctx& x, GuestPtr fp) { return f_fgetc(x, fp); }
int32_t f_getchar(Ctx&) { return -1; }
int32_t f_ungetc(Ctx& x, int32_t c, GuestPtr fp) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    if (!f || c == EOF) return -1;
    f->unget.push_back(char(c & 0xFF));
    f->eof = false;
    return c & 0xFF;
}
uint32_t f_fgets(Ctx& x, GuestPtr buf, int32_t n, GuestPtr fp) {
    if (n <= 0) return 0;
    int32_t i = 0;
    while (i < n - 1) {
        const int c = f_fgetc(x, fp);
        if (c == EOF) break;
        x.mem.write<uint8_t>(buf + uint32_t(i++), uint8_t(c));
        if (c == '\n') break;
    }
    if (i == 0) return 0;
    x.mem.write<uint8_t>(buf + uint32_t(i), 0);
    return buf;
}
int32_t f_fseek(Ctx& x, GuestPtr fp, int32_t off, int32_t whence) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    if (!f || !f->f) return -1;
    // The stream's position is behind the host file's by the bytes pushed back.
    const long adjusted = whence == SEEK_CUR ? long(off) - long(f->unget.size()) : long(off);
    const int r = std::fseek(f->f, adjusted, whence);
    if (r == 0) { f->unget.clear(); f->eof = false; }   // a failed seek leaves the stream as it was
    return r;
}
int32_t f_fseeko(Ctx& x, GuestPtr fp, int64_t off, int32_t whence) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    if (!f || !f->f) return -1;
    const off_t adjusted = whence == SEEK_CUR ? off_t(off) - off_t(f->unget.size()) : off_t(off);
    const int r = fseeko(f->f, adjusted, whence);
    if (r == 0) { f->unget.clear(); f->eof = false; }
    return r;
}
int32_t f_ftell(Ctx& x, GuestPtr fp) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    if (!f || !f->f) return -1;
    return int32_t(std::ftell(f->f) - long(f->unget.size()));
}
int64_t f_ftello(Ctx& x, GuestPtr fp) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    if (!f || !f->f) return -1;
    return int64_t(ftello(f->f)) - int64_t(f->unget.size());
}
void f_rewind(Ctx& x, GuestPtr fp) { f_fseek(x, fp, 0, SEEK_SET); }
int32_t f_feof(Ctx& x, GuestPtr fp) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    return f && f->unget.empty() && (f->eof || (f->f && std::feof(f->f))) ? 1 : 0;
}
int32_t f_ferror(Ctx& x, GuestPtr fp) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    return f && f->f ? std::ferror(f->f) : 0;
}
void f_clearerr(Ctx& x, GuestPtr fp) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    if (auto* f = S(x).get(fp)) { f->eof = false; if (f->f) std::clearerr(f->f); }
}
int32_t f_fflush(Ctx& x, GuestPtr fp) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    bool good = true;
    if (!fp) { for (auto& [k, f] : S(x).files) good &= S(x).flush(f); }
    else if (auto* f = S(x).get(fp)) good = S(x).flush(*f);
    return good ? 0 : -1;
}
int32_t f_fileno(Ctx& x, GuestPtr fp) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    if (!f) return -1;
    if (f->stream) return f->stream;
    return f->f ? ::fileno(f->f) : -1;
}
int32_t f_setvbuf(Ctx&, GuestPtr, GuestPtr, int32_t, uint32_t) { return 0; }
void f_setbuf(Ctx&, GuestPtr, GuestPtr) {}
int32_t f_remove(Ctx& x, GuestPtr path) { const int r = std::remove(x.proc.hostEntry(x.proc.readCString(path), true).c_str()); if (r) setErrno(x, errno); return r; }
int32_t f_rename(Ctx& x, GuestPtr a, GuestPtr b) {
    const std::string from = x.proc.hostEntry(x.proc.readCString(a), true), to = x.proc.hostEntry(x.proc.readCString(b), true);
    const int r = std::rename(from.c_str(), to.c_str());
    if (r) setErrno(x, errno);
    return r;
}
uint32_t f_tmpfile(Ctx& x) { std::FILE* f = std::tmpfile(); return f ? newFile(x, f) : 0; }

// ----------------------------------------------------------------- scanf ---

struct Source {
    virtual int get() = 0;
    virtual void unget(int c) = 0;
    virtual ~Source() = default;
    int count = 0;
};
struct StringSource : Source {
    std::string s; size_t p = 0;
    explicit StringSource(std::string v) : s(std::move(v)) {}
    int get() override { if (p >= s.size()) return EOF; ++count; return uint8_t(s[p++]); }
    void unget(int c) override { if (c != EOF && p) { --p; --count; } }
};
struct FileSource : Source {
    Ctx& x; uint32_t fp;
    FileSource(Ctx& c, uint32_t f) : x(c), fp(f) {}
    int get() override { const int c = f_fgetc(x, fp); if (c != EOF) ++count; return c; }
    void unget(int c) override { if (c != EOF) { f_ungetc(x, c, fp); --count; } }
};

int32_t scanGuest(Ctx& x, Source& in, const std::string& fmt, ArgReader& args) {
    int assigned = 0;
    bool anyInput = false;
    size_t i = 0;
    auto skipWs = [&] { int c; while ((c = in.get()) != EOF && std::isspace(c)) {} in.unget(c); return c; };
    while (i < fmt.size()) {
        const char f = fmt[i];
        if (std::isspace(uint8_t(f))) { skipWs(); ++i; continue; }
        if (f != '%') {
            const int c = in.get();
            if (c != uint8_t(f)) { in.unget(c); break; }
            ++i;
            continue;
        }
        ++i;
        if (i < fmt.size() && fmt[i] == '%') { skipWs(); if (in.get() != '%') break; ++i; continue; }
        bool suppress = false;
        if (i < fmt.size() && fmt[i] == '*') { suppress = true; ++i; }
        int width = 0;
        while (i < fmt.size() && std::isdigit(uint8_t(fmt[i]))) width = width * 10 + (fmt[i++] - '0');
        std::string len;
        while (i < fmt.size() && std::strchr("hlqjztL", fmt[i])) len += fmt[i++];
        if (i >= fmt.size()) break;
        const char conv = fmt[i++];
        if (conv == 'n') { if (!suppress) x.mem.write<uint32_t>(args.word(), uint32_t(in.count)); continue; }
        if (conv != 'c' && conv != '[') { if (skipWs() == EOF) return anyInput ? assigned : EOF; }
        const int maxw = width ? width : 0x7FFFFFFF;
        std::string tok;
        if (conv == 'c') {
            const int n = width ? width : 1;
            for (int k = 0; k < n; ++k) { const int c = in.get(); if (c == EOF) break; tok += char(c); }
            if (tok.empty()) return anyInput ? assigned : EOF;
            anyInput = true;
            if (!suppress) { x.mem.copyIn(args.word(), tok.data(), tok.size()); ++assigned; }
            continue;
        }
        if (conv == 's' || conv == '[') {
            std::string set;
            bool negate = false;
            if (conv == '[') {
                if (i < fmt.size() && fmt[i] == '^') { negate = true; ++i; }
                if (i < fmt.size() && fmt[i] == ']') set += fmt[i++];
                while (i < fmt.size() && fmt[i] != ']') {
                    if (fmt[i] == '-' && !set.empty() && i + 1 < fmt.size() && fmt[i + 1] != ']') {
                        for (char ch = char(set.back() + 1); ch <= fmt[i + 1]; ++ch) set += ch;
                        i += 2;
                    } else set += fmt[i++];
                }
                if (i < fmt.size()) ++i;
            }
            int c;
            while (int(tok.size()) < maxw && (c = in.get()) != EOF) {
                const bool ok = conv == 's' ? !std::isspace(c) : ((set.find(char(c)) != std::string::npos) != negate);
                if (!ok) { in.unget(c); break; }
                tok += char(c);
            }
            if (tok.empty()) break;
            anyInput = true;
            if (!suppress) { const uint32_t d = args.word(); x.mem.copyIn(d, tok.c_str(), tok.size() + 1); ++assigned; }
            continue;
        }
        // numbers
        const bool isFloat = std::strchr("eEfFgGaA", conv) != nullptr;
        int c;
        while (int(tok.size()) < maxw && (c = in.get()) != EOF) {
            const bool ok = isFloat ? (std::isdigit(c) || std::strchr("+-.eEinfatyINFATYxXpP", c))
                                    : (std::isxdigit(c) || c == '+' || c == '-' || c == 'x' || c == 'X');
            if (!ok) { in.unget(c); break; }
            tok += char(c);
        }
        if (tok.empty()) break;
        char* end = nullptr;
        if (isFloat) {
            const double d = std::strtod(tok.c_str(), &end);
            for (size_t k = tok.size(); k > size_t(end - tok.c_str()); --k) in.unget(uint8_t(tok[k - 1]));
            if (end == tok.c_str()) break;
            anyInput = true;
            if (!suppress) {
                const uint32_t dst = args.word();
                if (len == "l" || len == "L") { uint64_t b; std::memcpy(&b, &d, 8); x.mem.write<uint64_t>(dst, b); }
                else { const float fl = float(d); uint32_t b; std::memcpy(&b, &fl, 4); x.mem.write<uint32_t>(dst, b); }
                ++assigned;
            }
            continue;
        }
        const int base = conv == 'd' || conv == 'u' ? 10 : conv == 'o' ? 8 : (conv == 'x' || conv == 'X' || conv == 'p') ? 16 : 0;
        const long long v = std::strtoll(tok.c_str(), &end, base);
        for (size_t k = tok.size(); k > size_t(end - tok.c_str()); --k) in.unget(uint8_t(tok[k - 1]));
        if (end == tok.c_str()) break;
        anyInput = true;
        if (!suppress) {
            const uint32_t dst = args.word();
            if (len == "hh") x.mem.write<uint8_t>(dst, uint8_t(v));
            else if (len == "h") x.mem.write<uint16_t>(dst, uint16_t(v));
            else if (len == "ll" || len == "q" || len == "j") x.mem.write<uint64_t>(dst, uint64_t(v));
            else x.mem.write<uint32_t>(dst, uint32_t(v));
            ++assigned;
        }
    }
    return assigned;
}

int32_t f_sscanf(Ctx& x, GuestPtr s, GuestPtr fmt, VarArgs va) { StringSource src(x.proc.readCString(s)); return scanGuest(x, src, x.proc.readCString(fmt), va.args); }
int32_t f_vsscanf(Ctx& x, GuestPtr s, GuestPtr fmt, VaList ap) { StringSource src(x.proc.readCString(s)); ArgReader a(x.mem, ap.ptr); return scanGuest(x, src, x.proc.readCString(fmt), a); }
int32_t f_fscanf(Ctx& x, GuestPtr fp, GuestPtr fmt, VarArgs va) { FileSource src(x, fp); return scanGuest(x, src, x.proc.readCString(fmt), va.args); }
int32_t f_scanf(Ctx&, GuestPtr, VarArgs) { return -1; }

std::string readWString(Ctx& x, GuestPtr ws, size_t maxChars = 65536) {
    std::string out;
    if (!ws) return out;
    for (size_t i = 0; i < maxChars; ++i) {
        const uint32_t wc = x.mem.read<uint32_t>(ws + uint32_t(i) * 4);
        if (!wc) break;
        out.push_back(wc < 0x80 ? char(wc) : '?');
    }
    return out;
}
// C99 swprintf: `n` counts wchar_t values, including the terminating NUL.
// n == 0 writes nothing and returns -1. A result that does not fit in n is
// truncated to n - 1 characters plus NUL and returns -1. Each stored wchar_t
// is 4 bytes. ___swprintf_chk's object size is the compiler's byte count
// (__builtin_object_size); n * 4 past that size is rejected before any store.
// The bytes actually written are checked and copied under one lock, matching
// the narrow formatted path. A short destination throws; it is not clamped.
int32_t storeWideFormatted(Ctx& x, GuestPtr buf, uint32_t n, uint32_t objectSize,
                           bool checked, const std::string& s) {
    if (takeFormatEncodingError()) { setErrno(x, 92 /* Darwin EILSEQ */); return -1; }
    if (checked && uint64_t(n) * 4 > uint64_t(objectSize))
        throw std::runtime_error("__swprintf_chk object bound exceeded");
    if (!n) return -1;
    if (s.size() > size_t(INT32_MAX)) return -1;
    const size_t chars = std::min(s.size(), size_t(n) - 1);
    if (!buf) throw std::runtime_error("null formatted guest destination");
    const bool safe = x.proc.heap().owns(buf)
        ? x.proc.heap().copyWideWithinAllocation(buf, s.data(), chars)
        : x.mem.copyWideWritable(buf, s.data(), chars);
    if (!safe) throw std::runtime_error("formatted write exceeds guest allocation or writable mapping");
    return s.size() < size_t(n) ? int32_t(s.size()) : -1;
}
int32_t f_wprintf(Ctx& x, GuestPtr fmt, VarArgs va) { return outString(x, S(x).sF + kFileSize, formatGuest(x.proc, readWString(x, fmt), va.args)); }
int32_t f_fwprintf(Ctx& x, GuestPtr fp, GuestPtr fmt, VarArgs va) { return outString(x, fp, formatGuest(x.proc, readWString(x, fmt), va.args)); }
int32_t f_swprintf(Ctx& x, GuestPtr buf, uint32_t n, GuestPtr fmt, VarArgs va) {
    return storeWideFormatted(x, buf, n, 0, false, formatGuest(x.proc, readWString(x, fmt), va.args));
}
int32_t f_swprintf_chk(Ctx& x, GuestPtr buf, uint32_t n, int32_t, uint32_t os, GuestPtr fmt, VarArgs va) {
    return storeWideFormatted(x, buf, n, os, true, formatGuest(x.proc, readWString(x, fmt), va.args));
}
int32_t f_vswprintf(Ctx& x, GuestPtr buf, uint32_t n, GuestPtr fmt, VaList ap) {
    ArgReader a(x.mem, ap.ptr);
    return storeWideFormatted(x, buf, n, 0, false, formatGuest(x.proc, readWString(x, fmt), a));
}
int32_t f_vswprintf_chk(Ctx& x, GuestPtr buf, uint32_t n, int32_t, uint32_t os, GuestPtr fmt, VaList ap) {
    ArgReader a(x.mem, ap.ptr);
    return storeWideFormatted(x, buf, n, os, true, formatGuest(x.proc, readWString(x, fmt), a));
}
int32_t f_swscanf(Ctx& x, GuestPtr s, GuestPtr fmt, VarArgs va) { StringSource src(readWString(x, s)); return scanGuest(x, src, readWString(x, fmt), va.args); }
int32_t f_vswscanf(Ctx& x, GuestPtr s, GuestPtr fmt, VaList ap) { StringSource src(readWString(x, s)); ArgReader a(x.mem, ap.ptr); return scanGuest(x, src, readWString(x, fmt), a); }

// char *tmpnam(char *s) — a unique path inside the guest sandbox tmp directory.
// Darwin L_tmpnam is 1024. A null s returns one guest static buffer, overwritten
// on the next null call, matching the C library.
struct TmpnamState {
    explicit TmpnamState(Process&) {}
    std::mutex mu;
    uint32_t seq = 0;
    uint32_t staticBuf = 0;
};
uint32_t f_tmpnam(Ctx& x, GuestPtr s) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::path(x.proc.homePath()) / "tmp";
    std::error_code ec;
    x.proc.makeFolder(dir.string());
    auto& st = x.proc.service<TmpnamState>();
    std::lock_guard<std::mutex> lk(st.mu);
    // Darwin TMP_MAX (Apple Libc stdio.h, same value as FreeBSD) is 308915776.
    // Keep drawing names until one is absent, up to that many attempts.
    std::string chosenHost;
    std::string chosenGuest;
    constexpr uint32_t kTmpMax = 308915776u;
    for (uint32_t n = 0; n < kTmpMax && chosenHost.empty(); ++n) {
        const uint32_t seq = ++st.seq;
        char leaf[64];
        std::snprintf(leaf, sizeof leaf, "tmpnam.%u.%u", uint32_t(::getpid()), seq);
        const fs::path path = dir / leaf;
        if (!fs::exists(path, ec)) {
            chosenHost = path.string();
            chosenGuest = x.proc.guestPath(chosenHost);
        }
    }
    if (chosenGuest.empty()) {
        if (x.proc.currentThread().errnoAddr) x.mem.write<uint32_t>(x.proc.currentThread().errnoAddr, 17); // Darwin EEXIST
        return 0;
    }
    if (chosenGuest.size() >= 1024) chosenGuest.resize(1023);
    GuestPtr dest = s;
    if (!dest) {
        if (!st.staticBuf) st.staticBuf = x.proc.allocStatic(1024);
        dest = st.staticBuf;
    }
    x.mem.copyIn(dest, chosenGuest.c_str(), chosenGuest.size() + 1);
    return dest;
}

// ---- the less common half of <stdio.h>
// The _l forms take a locale after the fixed arguments; there is one locale.
int32_t f_printf_l(Ctx& x, GuestPtr, GuestPtr fmt, VarArgs va) { return f_printf(x, fmt, va); }
int32_t f_fprintf_l(Ctx& x, GuestPtr fp, GuestPtr, GuestPtr fmt, VarArgs va) { return f_fprintf(x, fp, fmt, va); }
int32_t f_sprintf_l(Ctx& x, GuestPtr buf, GuestPtr, GuestPtr fmt, VarArgs va) { return f_sprintf(x, buf, fmt, va); }
int32_t f_snprintf_l(Ctx& x, GuestPtr buf, uint32_t n, GuestPtr, GuestPtr fmt, VarArgs va) { return f_snprintf(x, buf, n, fmt, va); }
int32_t f_vsnprintf_l(Ctx& x, GuestPtr buf, uint32_t n, GuestPtr, GuestPtr fmt, VaList ap) { return f_vsnprintf(x, buf, n, fmt, ap); }
int32_t f_asprintf_l(Ctx& x, GuestPtr out, GuestPtr, GuestPtr fmt, VarArgs va) { return f_asprintf(x, out, fmt, va); }
int32_t f_vasprintf_l(Ctx& x, GuestPtr out, GuestPtr, GuestPtr fmt, VaList ap) { return f_vasprintf(x, out, fmt, ap); }
int32_t f_sscanf_l(Ctx& x, GuestPtr s, GuestPtr, GuestPtr fmt, VarArgs va) { return f_sscanf(x, s, fmt, va); }
int32_t f_vsscanf_l(Ctx& x, GuestPtr s, GuestPtr, GuestPtr fmt, VaList ap) { return f_vsscanf(x, s, fmt, ap); }
int32_t f_vfscanf(Ctx& x, GuestPtr fp, GuestPtr fmt, VaList ap) { FileSource src(x, fp); ArgReader a(x.mem, ap.ptr); return scanGuest(x, src, x.proc.readCString(fmt), a); }

// Formatted text straight to a file descriptor, through write() so that stdout and stderr reach the log.
int32_t writeText(Ctx& x, int32_t fd, const std::string& s) {
    const uint32_t buf = x.proc.allocCString(s);
    if (!buf) { setErrno(x, ENOMEM); return -1; }
    const int32_t n = int32_t(x.proc.callGuest(x.cpu, *x.proc.lookupSymbol("_write"), {uint32_t(fd), buf, uint32_t(s.size())}));
    x.proc.heap().free(buf);
    return n;
}
int32_t f_dprintf(Ctx& x, int32_t fd, GuestPtr fmt, VarArgs va) { return writeText(x, fd, formatGuest(x.proc, x.proc.readCString(fmt), va.args)); }
int32_t f_vdprintf(Ctx& x, int32_t fd, GuestPtr fmt, VaList ap) { ArgReader a(x.mem, ap.ptr); return writeText(x, fd, formatGuest(x.proc, x.proc.readCString(fmt), a)); }

// ssize_t getdelim(char** line, size_t* capacity, int delimiter, FILE*): the buffer grows as needed.
int32_t f_getdelim(Ctx& x, GuestPtr linep, GuestPtr capp, int32_t delim, GuestPtr fp) {
    if (!linep || !capp) { setErrno(x, EINVAL); return -1; }
    std::string text;
    for (int c; (c = f_fgetc(x, fp)) != EOF;) { text.push_back(char(c)); if (c == (delim & 0xFF)) break; }
    if (text.empty()) return -1;
    uint32_t line = x.mem.read<uint32_t>(linep);
    if (!line || x.mem.read<uint32_t>(capp) < text.size() + 1) {
        const uint32_t cap = std::max<uint32_t>(128, uint32_t(text.size()) + 1);
        const uint32_t grown = x.proc.heap().alloc(cap);
        if (!grown) { setErrno(x, ENOMEM); return -1; }
        if (line) x.proc.heap().free(line);
        x.mem.write<uint32_t>(linep, line = grown);
        x.mem.write<uint32_t>(capp, cap);
    }
    x.mem.copyIn(line, text.c_str(), text.size() + 1);
    return int32_t(text.size());
}
int32_t f_getline(Ctx& x, GuestPtr linep, GuestPtr capp, GuestPtr fp) { return f_getdelim(x, linep, capp, '\n', fp); }
// char* fgetln(FILE*, size_t* length): a line without a NUL, valid until the next call for the same file.
uint32_t f_fgetln(Ctx& x, GuestPtr fp, GuestPtr lenp) {
    uint32_t cell = 0;
    {
        std::lock_guard<std::recursive_mutex> lk(S(x).mu);
        auto* f = S(x).get(fp);
        if (f && !f->line) f->line = x.proc.heap().allocZeroed(8);
        if (f) cell = f->line;
    }
    if (!cell) { if (lenp) x.mem.write<uint32_t>(lenp, 0); return 0; }
    const int32_t n = f_getdelim(x, cell, cell + 4, '\n', fp);
    if (lenp) x.mem.write<uint32_t>(lenp, n < 0 ? 0 : uint32_t(n));
    return n < 0 ? 0 : x.mem.read<uint32_t>(cell);
}
// Darwin's fpos_t is a 64-bit offset (Android's is not; BionicExtra.cpp has its own).
int32_t f_fgetpos(Ctx& x, GuestPtr fp, GuestPtr pos) { const int64_t at = f_ftello(x, fp); if (at < 0) return -1; x.mem.write<int64_t>(pos, at); return 0; }
int32_t f_fsetpos(Ctx& x, GuestPtr fp, GuestPtr pos) { return f_fseeko(x, fp, x.mem.read<int64_t>(pos), SEEK_SET); }
int32_t f_getw(Ctx& x, GuestPtr fp) {
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) { const int c = f_fgetc(x, fp); if (c == EOF) return -1; v |= uint32_t(c) << (8 * i); }
    return int32_t(v);
}
int32_t f_putw(Ctx& x, int32_t v, GuestPtr fp) { return S(x).write(fp, &v, 4) == 4 ? 0 : -1; }
int32_t f_fpurge(Ctx& x, GuestPtr fp) {
    std::lock_guard<std::recursive_mutex> lk(S(x).mu);
    auto* f = S(x).get(fp);
    if (!f) return -1;
    f->unget.clear();
    f->pending.clear();
#if defined(__APPLE__)
    if (f->f) ::fpurge(f->f);
#else
    if (f->f) ::__fpurge(f->f);
#endif
    return 0;
}
// Wide output: one byte per character, as the wide printf family above.
// In the C locale, which is the one there is, a character is one byte; one past 0xFF can't be written.
int32_t f_fputwc(Ctx& x, uint32_t c, GuestPtr fp) {
    if (c > 0xFF) { setErrno(x, 92 /* Darwin EILSEQ */); return -1; }
    const char ch = char(c);
    return S(x).write(fp, &ch, 1) ? int32_t(c) : -1;
}
int32_t f_ungetwc(Ctx& x, int32_t c, GuestPtr fp) { return uint32_t(c) > 0xFF ? -1 : f_ungetc(x, c, fp); }
int32_t f_putwchar(Ctx& x, uint32_t c) { return f_fputwc(x, c, S(x).sF + kFileSize); }
int32_t f_fputws(Ctx& x, GuestPtr s, GuestPtr fp) {
    // Written at once, so that no other thread's text gets in between. As in Darwin's, a character that can't be
    // written is found before anything is.
    std::string text;
    for (uint32_t c; (c = x.mem.read<uint32_t>(s)); s += 4) {
        if (c > 0xFF) { setErrno(x, 92 /* Darwin EILSEQ */); return -1; }
        text += char(c);
    }
    return S(x).write(fp, text.data(), text.size()) == text.size() ? 0 : -1;
}
uint32_t f_fgetws(Ctx& x, GuestPtr buf, int32_t n, GuestPtr fp) {
    int32_t i = 0;
    while (i < n - 1) {
        const int c = f_fgetc(x, fp);
        if (c == EOF) break;
        x.mem.write<uint32_t>(buf + uint32_t(i++) * 4, uint32_t(c));
        if (c == '\n') break;
    }
    if (i <= 0) return 0;
    x.mem.write<uint32_t>(buf + uint32_t(i) * 4, 0);
    return buf;
}
int32_t f_fwide(Ctx&, GuestPtr, int32_t mode) { return mode; }
int32_t f_vwprintf(Ctx& x, GuestPtr fmt, VaList ap) { ArgReader a(x.mem, ap.ptr); return outString(x, S(x).sF + kFileSize, formatGuest(x.proc, readWString(x, fmt), a)); }
int32_t f_vfwprintf(Ctx& x, GuestPtr fp, GuestPtr fmt, VaList ap) { ArgReader a(x.mem, ap.ptr); return outString(x, fp, formatGuest(x.proc, readWString(x, fmt), a)); }
// Each call here locks the stream table by itself; a longer lock held by the guest is not kept.
void f_flockfile(Ctx&, GuestPtr) {}
int32_t f_ftrylockfile(Ctx&, GuestPtr) { return 0; }

} // namespace

void registerLibcRegex(Process& p);

void flushGuestStdio(Process& p) {
    auto& s = p.service<Stdio>();
    std::lock_guard<std::recursive_mutex> lk(s.mu);
    for (auto& [k, f] : s.files) s.flush(f);
}

void registerStdioStreams(Process& p, uint32_t base, uint32_t stride) {
    auto& st = p.service<Stdio>();
    std::lock_guard<std::recursive_mutex> lk(st.mu);
    for (int i = 0; i < 3; ++i) st.files[base + uint32_t(i) * stride].stream = i;
}

void registerLibcStdio(Process& p) {
    auto& st = p.service<Stdio>();
    st.sF = p.defineDataBlock("___sF", kFileSize * 3);
    for (int i = 0; i < 3; ++i) st.files[st.sF + uint32_t(i) * kFileSize].stream = i;   // 0 = stdin (no stream)
    st.files[st.sF].stream = 0;
    const char* ptrNames[] = {"___stdinp", "___stdoutp", "___stderrp"};
    for (uint32_t i = 0; i < 3; ++i) {
        const uint32_t cell = p.defineDataBlock(ptrNames[i], 4);
        p.mem().write<uint32_t>(cell, st.sF + i * kFileSize);
    }
    p.def<&f_printf>("_printf");
    p.def<&f_vprintf>("_vprintf");
    p.def<&f_fprintf>("_fprintf");
    p.def<&f_vfprintf>("_vfprintf");
    p.def<&f_sprintf>("_sprintf");
    p.def<&f_sprintf_chk>("___sprintf_chk");
    p.def<&f_snprintf>("_snprintf");
    p.def<&f_snprintf_chk>("___snprintf_chk");
    p.def<&f_vsprintf>("_vsprintf");
    p.def<&f_vsprintf_chk>("___vsprintf_chk");
    p.def<&f_vsnprintf>("_vsnprintf");
    p.def<&f_vsnprintf_chk>("___vsnprintf_chk");
    p.def<&f_asprintf>("_asprintf");
    p.def<&f_vasprintf>("_vasprintf");
    p.def<&f_puts>("_puts");
    p.def<&f_putchar>("_putchar");
    p.def<&f_fputs>("_fputs");
    p.def<&f_fputc>("_fputc");
    p.def<&f_fputc>("_putc");
    p.def<&f_swbuf>("___swbuf");
    p.def<&f_fwrite>("_fwrite");
    p.def<&f_perror>("_perror");
    p.def<&f_fopen>("_fopen");
    p.def<&f_fdopen>("_fdopen");
    p.def<&f_funopen>("_funopen");
    if (p.isAndroid()) p.def<&f_funopen64>("_funopen64");
    p.def<&f_popen>("_popen");
    p.def<&f_pclose>("_pclose");
    p.def<&f_freopen>("_freopen");
    p.def<&f_fclose>("_fclose");
    p.def<&f_fread>("_fread");
    p.def<&f_fgetc>("_fgetc");
    p.def<&f_fgetc>("_getc");
    p.def<&f_srget>("___srget");
    p.def<&f_getchar>("_getchar");
    p.def<&f_ungetc>("_ungetc");
    p.def<&f_fgets>("_fgets");
    p.def<&f_fseek>("_fseek");
    p.def<&f_fseeko>("_fseeko");
    p.def<&f_ftell>("_ftell");
    p.def<&f_ftello>("_ftello");
    p.def<&f_rewind>("_rewind");
    p.def<&f_feof>("_feof");
    p.def<&f_ferror>("_ferror");
    p.def<&f_clearerr>("_clearerr");
    p.def<&f_fflush>("_fflush");
    p.def<&f_fileno>("_fileno");
    p.def<&f_setvbuf>("_setvbuf");
    p.def<&f_setbuf>("_setbuf");
    p.def<&f_remove>("_remove");
    p.def<&f_rename>("_rename");
    p.def<&f_tmpfile>("_tmpfile");
    p.def<&f_sscanf>("_sscanf");
    p.def<&f_vsscanf>("_vsscanf");
    p.def<&f_fscanf>("_fscanf");
    p.def<&f_scanf>("_scanf");
    p.def<&f_wprintf>("_wprintf");
    p.def<&f_fwprintf>("_fwprintf");
    p.def<&f_swprintf>("_swprintf");
    p.def<&f_swprintf_chk>("___swprintf_chk");
    p.def<&f_vswprintf>("_vswprintf");
    p.def<&f_vswprintf_chk>("___vswprintf_chk");
    p.def<&f_swscanf>("_swscanf");
    p.def<&f_vswscanf>("_vswscanf");
    p.def<&f_tmpnam>("_tmpnam");
    p.def<&f_printf_l>("_printf_l");
    p.def<&f_fprintf_l>("_fprintf_l");
    p.def<&f_sprintf_l>("_sprintf_l");
    p.def<&f_snprintf_l>("_snprintf_l");
    p.def<&f_vsnprintf_l>("_vsnprintf_l");
    p.def<&f_asprintf_l>("_asprintf_l");
    p.def<&f_vasprintf_l>("_vasprintf_l");
    p.def<&f_sscanf_l>("_sscanf_l");
    p.def<&f_vsscanf_l>("_vsscanf_l");
    p.def<&f_vfscanf>("_vfscanf");
    p.def<&f_dprintf>("_dprintf");
    p.def<&f_vdprintf>("_vdprintf");
    p.def<&f_getdelim>("_getdelim");
    p.def<&f_getline>("_getline");
    p.def<&f_fgetln>("_fgetln");
    p.def<&f_fgetpos>("_fgetpos");
    p.def<&f_fsetpos>("_fsetpos");
    p.def<&f_getw>("_getw");
    p.def<&f_putw>("_putw");
    p.def<&f_fpurge>("_fpurge");
    p.def<&f_fgetc>("_getc_unlocked");
    p.def<&f_getchar>("_getchar_unlocked");
    p.def<&f_fputc>("_putc_unlocked");
    p.def<&f_putchar>("_putchar_unlocked");
    p.def<&f_fgetc>("_fgetwc");
    p.def<&f_fgetc>("_getwc");
    p.def<&f_ungetwc>("_ungetwc");
    p.def<&f_fputwc>("_fputwc");
    p.def<&f_fputwc>("_putwc");
    p.def<&f_putwchar>("_putwchar");
    p.def<&f_fputws>("_fputws");
    p.def<&f_fgetws>("_fgetws");
    p.def<&f_vwprintf>("_vwprintf");
    p.def<&f_vfwprintf>("_vfwprintf");
    supportDef<&f_setbuf>(p, "_setlinebuf", SupportStatus::Approx, "buffering is the host's; what is written is the same");
    supportDef<&f_setvbuf>(p, "_setbuffer", SupportStatus::Approx, "buffering is the host's; what is written is the same");
    supportDef<&f_fwide>(p, "_fwide", SupportStatus::Approx, "answers the asked orientation; streams have none");
    for (const char* n : {"_flockfile", "_funlockfile"})
        supportDef<&f_flockfile>(p, n, SupportStatus::Approx, "no lock across calls; each call locks by itself");
    supportDef<&f_ftrylockfile>(p, "_ftrylockfile", SupportStatus::Approx, "no lock across calls; each call locks by itself");
    registerLibcRegex(p);
}

} // namespace Hydrogen::Runtime
