// HydrogenVM — what Android games' own Java code asks for beyond the engine drivers: the main thread's message queue
// (Handler, Looper, Message), thread pools with futures, private files, readers, writers and text helpers. Registered
// last (Java.cpp), so what stands here is what a game gets.
#include "runtime/android/Jni.hpp"
#include "runtime/android/JavaExtras.hpp"
#include "runtime/android/dex/GuestScheduler.hpp"
#include "runtime/android/dex/JniBridge.hpp"
#include "runtime/android/dex/Machine.hpp"
#include "runtime/GuestClock.hpp"
#include "runtime/Rest.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace Hydrogen::Runtime::Android {
namespace fs = std::filesystem;
namespace {

constexpr auto kSlice = std::chrono::milliseconds(20);   // a waiting thread looks this often whether the game is being closed

std::string str(Jni& j, JValue v) { return j.string(jobject(v)); }
[[noreturn]] void raise(const char16_t* type) { throw Dex::JavaException{type}; }

uint64_t field(Jni& j, jobject h, const std::string& name) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(h);
    if (!o) return 0;
    const auto it = o->fields.find(name);
    return it == o->fields.end() ? 0 : it->second;
}
void setField(Jni& j, jobject h, const std::string& name, uint64_t v) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (JObject* o = j.get(h)) o->fields[name] = v;
}
void keep(Jni& j, jobject h) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    if (JObject* o = j.get(h)) o->permanent = true;
}
JValue call(Jni& j, Ctx& x, jobject self, const char* cls, const char* name, const char* sig, const std::vector<JValue>& args = {}) {
    return j.invoke(x, j.methodId(cls, name, sig, false), self, args);
}
void run(Jni& j, Ctx& x, jobject runnable) { call(j, x, runnable, "java/lang/Runnable", "run", "()V"); }

// State of ours that belongs to one Java object.
template <class T> std::shared_ptr<T> stateOf(Jni& j, jobject self) {
    std::lock_guard<std::recursive_mutex> lk(j.mu);
    JObject* o = j.get(self);
    if (!o) raise(u"Ljava/lang/NullPointerException;");
    if (auto* have = std::any_cast<std::shared_ptr<T>>(&o->host)) return *have;
    auto made = std::make_shared<T>();
    o->host = made;
    return made;
}

// ------------------------------------------------------------------ the main thread's queue ---

struct MainQueue {
    struct Item { int64_t due; uint64_t order; jobject handler, runnable, message; int32_t what; jobject object; };
    std::mutex mu;
    bool on = false;                 // a game whose own Java code runs; engine drivers run what they post at once
    std::thread::id main;
    std::vector<Item> items;
    uint64_t next = 0;
    explicit MainQueue(Process&) {}
};
int64_t nowMs() { return int64_t(GuestClock::monotonicNs() / 1000000); }

bool enqueue(Jni& j, Ctx& x, MainQueue::Item item, int64_t delay) {
    auto& q = x.proc.service<MainQueue>();
    std::lock_guard<std::mutex> lk(q.mu);
    if (!q.on) return false;
    for (const jobject h : {item.handler, item.runnable, item.message, item.object}) if (h) keep(j, h);
    item.due = nowMs() + std::max<int64_t>(delay, 0);
    item.order = q.next++;
    q.items.push_back(item);
    return true;
}
void dispatch(Jni& j, Ctx& x, const MainQueue::Item& item) {
    if (item.runnable) { run(j, x, item.runnable); return; }
    if (const jobject callback = jobject(field(j, item.handler, "hvm.callback")))
        if (call(j, x, callback, "android/os/Handler$Callback", "handleMessage", "(Landroid/os/Message;)Z", {item.message}) & 1) return;
    call(j, x, item.handler, "android/os/Handler", "handleMessage", "(Landroid/os/Message;)V", {item.message});
}
JValue post(Jni& j, Ctx& x, jobject handler, jobject runnable, int64_t delay) {
    if (!runnable) return 0;
    if (enqueue(j, x, {0, 0, handler, runnable, 0, 0, 0}, delay)) return 1;
    static thread_local int depth = 0;
    if (delay > 0 || depth >= 8) return 1;
    struct Deeper { Deeper() { ++depth; } ~Deeper() { --depth; } } deeper;
    run(j, x, runnable);
    return 1;
}
JValue send(Jni& j, Ctx& x, jobject handler, jobject message, int64_t delay) {
    if (!message) return 0;
    setField(j, message, "target", handler);
    enqueue(j, x, {0, 0, handler, 0, message, int32_t(field(j, message, "what")), jobject(field(j, message, "obj"))}, delay);
    return 1;
}
template <class Which> bool forget(Ctx& x, jobject handler, bool remove, Which which) {
    auto& q = x.proc.service<MainQueue>();
    std::lock_guard<std::mutex> lk(q.mu);
    const auto fits = [&](const MainQueue::Item& i) { return i.handler == handler && which(i); };
    const bool any = std::any_of(q.items.begin(), q.items.end(), fits);
    if (remove) std::erase_if(q.items, fits);
    return any;
}

void registerQueue(Jni& j) {
    const std::string h = "android/os/Handler", m = "android/os/Message";
    j.superclasses[h] = j.superclasses[m] = "java/lang/Object";
    for (const auto& [sig, at] : std::initializer_list<std::pair<const char*, int>>{
             {"(Landroid/os/Handler$Callback;)V", 0}, {"(Landroid/os/Looper;Landroid/os/Handler$Callback;)V", 1}})
        j.method(h, "<init>", sig, [at = at](Jni& j, Ctx&, jobject self, const auto& a) {
            setField(j, self, "hvm.callback", a[size_t(at)]);
            return JValue(0);
        });
    j.method(h, "handleMessage", "(Landroid/os/Message;)V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(h, "dispatchMessage", "(Landroid/os/Message;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        dispatch(j, x, {0, 0, self, 0, jobject(a[0]), 0, 0});
        return JValue(0);
    });
    j.method(h, "post", "(Ljava/lang/Runnable;)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) { return post(j, x, self, jobject(a[0]), 0); });
    j.method(h, "postAtFrontOfQueue", "(Ljava/lang/Runnable;)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) { return post(j, x, self, jobject(a[0]), 0); });
    j.method(h, "postDelayed", "(Ljava/lang/Runnable;J)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) { return post(j, x, self, jobject(a[0]), int64_t(a[1])); });
    j.method(h, "postAtTime", "(Ljava/lang/Runnable;J)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) { return post(j, x, self, jobject(a[0]), int64_t(a[1]) - nowMs()); });
    // The views have a queue of their own on Android; it is the same thread's.
    j.method("android/view/View", "post", "(Ljava/lang/Runnable;)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) { return post(j, x, self, jobject(a[0]), 0); });
    j.method("android/view/View", "postDelayed", "(Ljava/lang/Runnable;J)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) { return post(j, x, self, jobject(a[0]), int64_t(a[1])); });
    for (const char* ctx : {"android/content/Context", "android/app/Activity"})
        j.method(ctx, "runOnUiThread", "(Ljava/lang/Runnable;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject r = jobject(a[0]);
            auto& q = x.proc.service<MainQueue>();
            if (std::unique_lock<std::mutex> lk(q.mu); !r || !q.on || q.main == std::this_thread::get_id()) {
                lk.unlock();
                if (r) run(j, x, r);
                return JValue(0);
            }
            post(j, x, self, r, 0);
            return JValue(0);
        });
    for (const char* cls : {"android/os/Handler", "android/view/View"})
        j.method(cls, "removeCallbacks", std::string(cls) == h ? "(Ljava/lang/Runnable;)V" : "(Ljava/lang/Runnable;)Z", [](Jni&, Ctx& x, jobject self, const auto& a) {
            forget(x, self, true, [r = jobject(a[0])](const auto& i) { return i.runnable == r; });
            return JValue(1);
        });
    j.method(h, "removeCallbacks", "(Ljava/lang/Runnable;Ljava/lang/Object;)V", [](Jni&, Ctx& x, jobject self, const auto& a) {
        forget(x, self, true, [r = jobject(a[0])](const auto& i) { return i.runnable == r; });
        return JValue(0);
    });
    j.method(h, "removeCallbacksAndMessages", "(Ljava/lang/Object;)V", [](Jni&, Ctx& x, jobject self, const auto& a) {
        forget(x, self, true, [o = jobject(a[0])](const auto& i) { return !o || i.object == o; });
        return JValue(0);
    });
    j.method(h, "removeMessages", "(I)V", [](Jni&, Ctx& x, jobject self, const auto& a) {
        forget(x, self, true, [w = int32_t(a[0])](const auto& i) { return i.message && i.what == w; });
        return JValue(0);
    });
    j.method(h, "removeMessages", "(ILjava/lang/Object;)V", [](Jni&, Ctx& x, jobject self, const auto& a) {
        forget(x, self, true, [w = int32_t(a[0]), o = jobject(a[1])](const auto& i) { return i.message && i.what == w && (!o || i.object == o); });
        return JValue(0);
    });
    j.method(h, "hasMessages", "(I)Z", [](Jni&, Ctx& x, jobject self, const auto& a) {
        return JValue(forget(x, self, false, [w = int32_t(a[0])](const auto& i) { return i.message && i.what == w; }));
    });

    // Messages: what, arg1, arg2, obj and the handler they are for. `order` is that of the arguments.
    const auto make = [&j, h, m](const std::string& cls, const char* name, const std::string& args, std::vector<std::string> order, bool isStatic) {
        j.method(cls, name, "(" + args + ")Landroid/os/Message;", [order, isStatic](Jni& j, Ctx&, jobject self, const auto& a) {
            const jobject msg = j.newObject("android/os/Message");
            for (const char* f : {"what", "arg1", "arg2", "obj", "target"}) setField(j, msg, f, 0);
            if (!isStatic) setField(j, msg, "target", self);
            for (size_t i = 0; i < order.size(); ++i) setField(j, msg, order[i], a[i]);
            return JValue(msg);
        });
    };
    using Names = std::vector<std::string>;
    for (const auto& [args, names] : std::initializer_list<std::pair<const char*, Names>>{
             {"", {}}, {"I", {"what"}}, {"ILjava/lang/Object;", {"what", "obj"}}, {"III", {"what", "arg1", "arg2"}},
             {"IIILjava/lang/Object;", {"what", "arg1", "arg2", "obj"}}}) {
        make(h, "obtainMessage", args, names, false);
        Names to{"target"};
        to.insert(to.end(), names.begin(), names.end());
        make(m, "obtain", "Landroid/os/Handler;" + std::string(args), to, true);
    }
    make(m, "obtain", "", {}, true);
    j.method(m, "<init>", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(m, "sendToTarget", "()V", [](Jni& j, Ctx& x, jobject self, const auto&) {
        const jobject to = jobject(field(j, self, "target"));
        if (!to) raise(u"Ljava/lang/NullPointerException;");
        send(j, x, to, self, 0);
        return JValue(0);
    });
    j.method(m, "getTarget", "()Landroid/os/Handler;", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(field(j, self, "target")); });
    j.method(m, "recycle", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    j.method(m, "getData", "()Landroid/os/Bundle;", [](Jni& j, Ctx&, jobject self, const auto&) {
        if (const auto have = field(j, self, "hvm.data")) return JValue(have);
        const jobject made = j.newObject("android/os/Bundle");
        setField(j, self, "hvm.data", made);
        return JValue(made);
    });
    j.method(m, "peekData", "()Landroid/os/Bundle;", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(field(j, self, "hvm.data")); });
    j.method(m, "setData", "(Landroid/os/Bundle;)V", [](Jni& j, Ctx&, jobject self, const auto& a) { setField(j, self, "hvm.data", a[0]); return JValue(0); });
    const auto empty = [](Jni& j, Ctx& x, jobject self, JValue what, int64_t delay) {
        const jobject msg = j.newObject("android/os/Message");
        for (const char* f : {"arg1", "arg2", "obj"}) setField(j, msg, f, 0);
        setField(j, msg, "what", what);
        return send(j, x, self, msg, delay);
    };
    j.method(h, "sendEmptyMessage", "(I)Z", [empty](Jni& j, Ctx& x, jobject self, const auto& a) { return empty(j, x, self, a[0], 0); });
    j.method(h, "sendEmptyMessageDelayed", "(IJ)Z", [empty](Jni& j, Ctx& x, jobject self, const auto& a) { return empty(j, x, self, a[0], int64_t(a[1])); });
    j.method(h, "sendMessage", "(Landroid/os/Message;)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) { return send(j, x, self, jobject(a[0]), 0); });
    j.method(h, "sendMessageAtFrontOfQueue", "(Landroid/os/Message;)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) { return send(j, x, self, jobject(a[0]), 0); });
    j.method(h, "sendMessageDelayed", "(Landroid/os/Message;J)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) { return send(j, x, self, jobject(a[0]), int64_t(a[1])); });
    j.method(h, "sendMessageAtTime", "(Landroid/os/Message;J)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) { return send(j, x, self, jobject(a[0]), int64_t(a[1]) - nowMs()); });
}

// --------------------------------------------------------- Intents: the game's next screen ---

// The class an Intent names stands in `str`; what a game puts into it, in fields "extra.<name>".
void registerIntents(Jni& j) {
    const std::string i = "android/content/Intent";
    const auto name = [](Jni& j, jobject self, std::string cls) {
        std::replace(cls.begin(), cls.end(), '.', '/');
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(self)) o->str = cls;
    };
    const auto className = [](Jni& j, JValue cls) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(jobject(cls));
        return o ? o->cls : std::string();
    };
    j.method(i, "<init>", "(Landroid/content/Context;Ljava/lang/Class;)V", [name, className](Jni& j, Ctx&, jobject self, const auto& a) { name(j, self, className(j, a[1])); return JValue(0); });
    j.method(i, "<init>", "(Ljava/lang/String;Landroid/net/Uri;Landroid/content/Context;Ljava/lang/Class;)V", [name, className](Jni& j, Ctx&, jobject self, const auto& a) { name(j, self, className(j, a[3])); return JValue(0); });
    j.method(i, "setClass", "(Landroid/content/Context;Ljava/lang/Class;)Landroid/content/Intent;", [name, className](Jni& j, Ctx&, jobject self, const auto& a) { name(j, self, className(j, a[1])); return JValue(self); });
    for (const char* sig : {"(Landroid/content/Context;Ljava/lang/String;)Landroid/content/Intent;", "(Ljava/lang/String;Ljava/lang/String;)Landroid/content/Intent;"})
        j.method(i, "setClassName", sig, [name](Jni& j, Ctx&, jobject self, const auto& a) { name(j, self, str(j, a[1])); return JValue(self); });
    for (const char* sig : {"<init>(Ljava/lang/String;)V", "<init>(Ljava/lang/String;Landroid/net/Uri;)V"})
        j.method(i, "<init>", sig + 6, [](Jni& j, Ctx&, jobject self, const auto& a) { keep(j, jobject(a[0])); setField(j, self, "hvm.action", a[0]); return JValue(0); });
    const auto action = j.impls.find(i + ".getAction()Ljava/lang/String;");
    j.method(i, "getAction", "()Ljava/lang/String;", [old = action == j.impls.end() ? JMethod() : action->second](Jni& j, Ctx& x, jobject self, const auto& a) {
        if (const auto mine = field(j, self, "hvm.action")) return JValue(mine);
        return old ? old(j, x, self, a) : JValue(0);
    });
    // As Android writes it for people to read: Intent { act=android.intent.action.VIEW cmp=game.pkg/.Screen (has extras) }
    j.method(i, "toString", "()Ljava/lang/String;", [](Jni& j, Ctx& x, jobject self, const auto&) {
        std::string out = "Intent { ", cls;
        if (const jobject action = jobject(j.invoke(x, j.methodId("android/content/Intent", "getAction", "()Ljava/lang/String;", false), self, {})))
            out += "act=" + str(j, action) + " ";
        bool extras = false;
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(self)) {
                cls = o->str;
                for (const auto& [field, _] : o->fields) extras |= field.starts_with("extra.");
            }
        }
        if (!cls.empty()) {
            std::replace(cls.begin(), cls.end(), '/', '.');
            const auto* info = x.proc.infoPlist();
            const std::string package = info ? info->getString("CFBundleIdentifier", "app") : "app";
            out += "cmp=" + package + "/" + (cls.starts_with(package + ".") ? cls.substr(package.size()) : cls) + " ";
        }
        return JValue(j.newString(out + (extras ? "(has extras) }" : "}")));
    });
    for (const char* type : {"Ljava/lang/String;", "I", "Z", "J", "F", "D", "B", "S", "C", "Ljava/lang/CharSequence;", "Ljava/io/Serializable;", "Landroid/os/Parcelable;",
                             "Landroid/os/Bundle;", "[Ljava/lang/String;", "[I", "[B", "[F"})
        j.method(i, "putExtra", "(Ljava/lang/String;" + std::string(type) + ")Landroid/content/Intent;", [object = std::strchr("L[", type[0]) != nullptr](Jni& j, Ctx&, jobject self, const auto& a) {
            if (object && a[1]) keep(j, jobject(a[1]));
            setField(j, self, "extra." + str(j, a[0]), a[1]);
            return JValue(self);
        });
    const auto has = [](Jni& j, jobject self, const std::string& n) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return o && o->fields.contains("extra." + n);
    };
    j.method(i, "hasExtra", "(Ljava/lang/String;)Z", [has](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(has(j, self, str(j, a[0]))); });
    for (const auto& [get, type] : std::initializer_list<std::pair<const char*, const char*>>{
             {"getStringExtra", "Ljava/lang/String;"}, {"getStringArrayExtra", "[Ljava/lang/String;"}, {"getSerializableExtra", "Ljava/io/Serializable;"},
             {"getParcelableExtra", "Landroid/os/Parcelable;"}, {"getBundleExtra", "Landroid/os/Bundle;"}, {"getByteArrayExtra", "[B"}, {"getIntArrayExtra", "[I"}})
        j.method(i, get, "(Ljava/lang/String;)" + std::string(type), [](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(field(j, self, "extra." + str(j, a[0]))); });
    for (const auto& [get, t] : std::initializer_list<std::pair<const char*, const char*>>{
             {"getIntExtra", "I"}, {"getBooleanExtra", "Z"}, {"getLongExtra", "J"}, {"getFloatExtra", "F"}, {"getDoubleExtra", "D"}, {"getByteExtra", "B"}, {"getShortExtra", "S"}, {"getCharExtra", "C"}})
        j.method(i, get, "(Ljava/lang/String;" + std::string(t) + ")" + t, [has](Jni& j, Ctx&, jobject self, const auto& a) {
            const std::string n = str(j, a[0]);
            return has(j, self, n) ? JValue(field(j, self, "extra." + n)) : JValue(a[1]);
        });

    for (const char* ctx : {"android/content/Context", "android/app/Activity"}) {
        const std::string c = ctx;
        const auto start = [](Jni& j, Ctx& x, jobject, const auto& a) {
            std::string next, super;
            uint32_t flags = 0;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(jobject(a[0]))) next = o->str;
            }
            if (!next.empty() && Dex::classInfoFromJni(x.proc, next, super, flags)) {
                keep(j, jobject(a[0]));
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                j.staticFields["hvm.nextIntent"] = a[0];
            } else x.proc.log(LogLevel::Info, "Android: the game wanted to open another app or a web page; it stays in the game");
            return JValue(0);
        };
        j.method(c, "startActivity", "(Landroid/content/Intent;)V", start);
        j.method(c, "startActivity", "(Landroid/content/Intent;Landroid/os/Bundle;)V", start);
        const auto intent = j.impls.find(c + ".getIntent()Landroid/content/Intent;");
        j.method(c, "getIntent", "()Landroid/content/Intent;", [old = intent == j.impls.end() ? JMethod() : intent->second](Jni& j, Ctx& x, jobject self, const auto& a) {
            if (const auto mine = field(j, self, "hvm.intent")) return JValue(mine);
            return old ? old(j, x, self, a) : JValue(0);
        });
        j.method(c, "setIntent", "(Landroid/content/Intent;)V", [](Jni& j, Ctx&, jobject self, const auto& a) { setField(j, self, "hvm.intent", a[0]); return JValue(0); });
    }
}

// ----------------------------------------------------------------- thread pools and futures ---

struct Future {
    std::mutex mu;
    std::condition_variable cv;
    bool done = false, cancelled = false, started = false;
    JValue result = 0;
    jobject failure = 0;             // the exception the task ended with
    jobject callable = 0, runnable = 0;
};
struct Pool {
    struct Task { jobject runnable, future; };
    std::mutex mu;
    std::condition_variable cv;
    std::deque<Task> waiting;
    int32_t limit = 1 << 20, busy = 0;
    bool shut = false;
};

void finish(Jni& j, Future& f, JValue result, jobject failure) {
    for (const jobject h : {jobject(result), failure}) if (h) keep(j, h);
    std::lock_guard<std::mutex> lk(f.mu);
    if (!f.done) { f.result = result; f.failure = failure; f.done = true; }
    f.cv.notify_all();
}
void runFuture(Jni& j, Ctx& x, jobject self) {
    const auto f = stateOf<Future>(j, self);
    {
        std::lock_guard<std::mutex> lk(f->mu);
        if (f->started || f->done) return;
        f->started = true;
    }
    JValue result = 0;
    jobject failure = 0;
    try {
        if (f->callable) result = call(j, x, f->callable, "java/util/concurrent/Callable", "call", "()Ljava/lang/Object;");
        else if (f->runnable) { run(j, x, f->runnable); result = f->result; }
    } catch (const Dex::JavaException& e) {
        std::string cls;
        for (const char16_t c : e.type.substr(1, e.type.size() - 2)) cls += char(c);
        failure = j.newObject(cls);
    }
    if (const auto thrown = std::exchange(Dex::pendingException(x.proc), 0u)) failure = thrown;
    finish(j, *f, result, failure);
}
void work(Jni& j, Ctx& x, const std::shared_ptr<Pool>& pool) {
    for (;;) {
        Pool::Task task;
        {
            std::lock_guard<std::mutex> lk(pool->mu);
            if (pool->waiting.empty() || x.proc.stopping()) {
                --pool->busy;
                pool->cv.notify_all();
                return;
            }
            task = pool->waiting.front();
            pool->waiting.pop_front();
        }
        try {
            if (task.future) runFuture(j, x, task.future);
            else run(j, x, task.runnable);
        } catch (const Dex::JavaException&) {}          // ends the task, as on Android's worker threads
        if (std::exchange(Dex::pendingException(x.proc), 0u))
            x.proc.log(LogLevel::Warning, "Android: a background task of the game ended with an exception");
    }
}
void submit(Jni& j, Ctx& x, jobject self, Pool::Task task) {
    if (!task.runnable && !task.future) raise(u"Ljava/lang/NullPointerException;");
    for (const jobject h : {task.runnable, task.future}) if (h) keep(j, h);
    const auto pool = stateOf<Pool>(j, self);
    {
        std::lock_guard<std::mutex> lk(pool->mu);
        if (pool->shut) raise(u"Ljava/util/concurrent/RejectedExecutionException;");
        pool->waiting.push_back(task);
        if (pool->busy >= pool->limit) return;
        ++pool->busy;
    }
    Process* proc = &x.proc;
    const bool started = Dex::guestScheduler(*proc)([proc, pool] {
        Ctx wx{*proc, proc->currentThread().cpu, proc->mem()};
        work(jni(*proc), wx, pool);
    });
    if (!started) work(j, x, pool);
}
jobject futureFor(Jni& j, jobject callable, jobject runnable, JValue result) {
    if (!callable && !runnable) raise(u"Ljava/lang/NullPointerException;");
    const jobject made = j.newObject("java/util/concurrent/FutureTask");
    const auto f = stateOf<Future>(j, made);
    f->callable = callable;
    f->runnable = runnable;
    f->result = result;
    for (const jobject h : {callable, runnable, jobject(result)}) if (h) keep(j, h);
    return made;
}
JValue await(Jni& j, Ctx& x, jobject self, int64_t limitMs) {
    const auto f = stateOf<Future>(j, self);
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max<int64_t>(limitMs, 0));
    std::unique_lock<std::mutex> lk(f->mu);
    while (!f->done) {
        if (x.proc.stopping()) return 0;
        if (limitMs >= 0 && std::chrono::steady_clock::now() >= until) raise(u"Ljava/util/concurrent/TimeoutException;");
        restFor(f->cv, lk, kSlice);
    }
    if (f->cancelled) raise(u"Ljava/util/concurrent/CancellationException;");
    if (f->failure) {
        const jobject cause = f->failure;
        lk.unlock();
        const jobject e = j.newObject("java/util/concurrent/ExecutionException");
        setField(j, e, "cause", cause);
        Dex::pendingException(x.proc) = e;
        return 0;
    }
    return f->result;
}
// A time and its TimeUnit in milliseconds, rounded up.
int64_t milliseconds(Jni& j, Ctx& x, JValue amount, JValue unit) {
    const int64_t n = std::clamp<int64_t>(int64_t(amount), 0, int64_t(1) << 40);
    const int64_t ns = int64_t(call(j, x, jobject(unit), "java/util/concurrent/TimeUnit", "toNanos", "(J)J", {JValue(1)}));
    if (ns >= 1000000) return n * std::min<int64_t>(ns / 1000000, 86400000);
    return ns > 0 ? (n + 1000000 / ns - 1) / (1000000 / ns) : n;
}

void registerPools(Jni& j) {
    const std::string c = "java/util/concurrent/", pool = c + "ThreadPoolExecutor", scheduled = c + "ScheduledThreadPoolExecutor";
    for (const auto& [name, super] : std::initializer_list<std::pair<const char*, const char*>>{
             {"Executor", "java/lang/Object"}, {"ExecutorService", "java/util/concurrent/Executor"},
             {"AbstractExecutorService", "java/util/concurrent/ExecutorService"}, {"ThreadPoolExecutor", "java/util/concurrent/AbstractExecutorService"},
             {"ForkJoinPool", "java/util/concurrent/AbstractExecutorService"},
             {"Future", "java/lang/Object"}, {"FutureTask", "java/util/concurrent/Future"}})
        j.superclasses[c + name] = super;
    const auto made = [&](const char* name, const std::string& args, int32_t limit, int at) {
        j.method(c + "Executors", name, "(" + args + ")Ljava/util/concurrent/ExecutorService;", [pool, limit, at](Jni& j, Ctx&, jobject, const auto& a) {
            const jobject h = j.newObject(pool);
            stateOf<Pool>(j, h)->limit = at < 0 ? limit : std::max<int32_t>(1, int32_t(a[size_t(at)]));
            return JValue(h);
        });
    };
    const std::string factory = "Ljava/util/concurrent/ThreadFactory;";
    for (const std::string& f : {std::string(), factory}) {
        made("newSingleThreadExecutor", f, 1, -1);
        made("newFixedThreadPool", "I" + f, 0, 0);
        made("newCachedThreadPool", f, 1 << 20, -1);
    }
    made("newWorkStealingPool", "", 4, -1);
    made("newWorkStealingPool", "I", 0, 0);
    const std::string sizes = "IIJLjava/util/concurrent/TimeUnit;Ljava/util/concurrent/BlockingQueue;", refuse = "Ljava/util/concurrent/RejectedExecutionHandler;";
    for (const std::string& rest : {std::string(), factory, refuse, factory + refuse})
        j.method(pool, "<init>", "(" + sizes + rest + ")V", [](Jni& j, Ctx&, jobject self, const auto& a) {
            // More threads than the core ones start only when the queue is full; a queue that holds nothing (Synchronous) always is.
            std::string queue;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(jobject(a[4]))) queue = o->cls;
            }
            const int32_t core = int32_t(a[0]), most = int32_t(a[1]);
            stateOf<Pool>(j, self)->limit = std::max(1, queue == "java/util/concurrent/SynchronousQueue" ? most : core);
            return JValue(0);
        });
    for (const std::string& cls : {c + "Executor", c + "ExecutorService", c + "AbstractExecutorService", pool}) {
        j.method(cls, "execute", "(Ljava/lang/Runnable;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
            submit(j, x, self, {jobject(a[0]), 0});
            return JValue(0);
        });
        const auto submitted = [&](const char* args, int callable, int result) {
            j.method(cls, "submit", args, [callable, result](Jni& j, Ctx& x, jobject self, const auto& a) {
                const jobject f = futureFor(j, callable ? jobject(a[0]) : 0, callable ? 0 : jobject(a[0]), result ? a[1] : 0);
                submit(j, x, self, {0, f});
                return JValue(f);
            });
        };
        submitted("(Ljava/lang/Runnable;)Ljava/util/concurrent/Future;", 0, 0);
        submitted("(Ljava/lang/Runnable;Ljava/lang/Object;)Ljava/util/concurrent/Future;", 0, 1);
        submitted("(Ljava/util/concurrent/Callable;)Ljava/util/concurrent/Future;", 1, 0);
        j.method(cls, "shutdown", "()V", [](Jni& j, Ctx&, jobject self, const auto&) {
            const auto p = stateOf<Pool>(j, self);
            std::lock_guard<std::mutex> lk(p->mu);
            p->shut = true;
            return JValue(0);
        });
        j.method(cls, "shutdownNow", "()Ljava/util/List;", [](Jni& j, Ctx& x, jobject self, const auto&) {
            const auto p = stateOf<Pool>(j, self);
            std::vector<jobject> left;
            {
                std::lock_guard<std::mutex> lk(p->mu);
                p->shut = true;
                for (const auto& t : p->waiting) left.push_back(t.future ? t.future : t.runnable);
                p->waiting.clear();
            }
            return JValue(Dex::makeCollectionFromJni(x.proc, j, false, left));
        });
        j.method(cls, "isShutdown", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
            const auto p = stateOf<Pool>(j, self);
            std::lock_guard<std::mutex> lk(p->mu);
            return JValue(p->shut);
        });
        j.method(cls, "isTerminated", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
            const auto p = stateOf<Pool>(j, self);
            std::lock_guard<std::mutex> lk(p->mu);
            return JValue(p->shut && !p->busy && p->waiting.empty());
        });
        j.method(cls, "awaitTermination", "(JLjava/util/concurrent/TimeUnit;)Z", [](Jni& j, Ctx& x, jobject self, const auto& a) {
            const auto p = stateOf<Pool>(j, self);
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds(j, x, a[0], a[1]));
            std::unique_lock<std::mutex> lk(p->mu);
            while (p->busy || !p->waiting.empty() || !p->shut) {
                if (x.proc.stopping() || std::chrono::steady_clock::now() >= until) return JValue(0);
                restFor(p->cv, lk, kSlice);
            }
            return JValue(1);
        });
        j.method(cls, "getActiveCount", "()I", [](Jni& j, Ctx&, jobject self, const auto&) {
            const auto p = stateOf<Pool>(j, self);
            std::lock_guard<std::mutex> lk(p->mu);
            return JValue(uint32_t(p->busy));
        });
    }
    const std::string task = c + "FutureTask";
    j.method(task, "<init>", "(Ljava/util/concurrent/Callable;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        if (!a[0]) raise(u"Ljava/lang/NullPointerException;");
        keep(j, jobject(a[0]));
        stateOf<Future>(j, self)->callable = jobject(a[0]);
        return JValue(0);
    });
    j.method(task, "<init>", "(Ljava/lang/Runnable;Ljava/lang/Object;)V", [](Jni& j, Ctx&, jobject self, const auto& a) {
        if (!a[0]) raise(u"Ljava/lang/NullPointerException;");
        const auto f = stateOf<Future>(j, self);
        for (const JValue v : a) if (v) keep(j, jobject(v));
        f->runnable = jobject(a[0]);
        f->result = a[1];
        return JValue(0);
    });
    j.method(task, "run", "()V", [](Jni& j, Ctx& x, jobject self, const auto&) { runFuture(j, x, self); return JValue(0); });
    for (const std::string& cls : {c + "Future", task}) {
        j.method(cls, "get", "()Ljava/lang/Object;", [](Jni& j, Ctx& x, jobject self, const auto&) { return await(j, x, self, -1); });
        j.method(cls, "get", "(JLjava/util/concurrent/TimeUnit;)Ljava/lang/Object;", [](Jni& j, Ctx& x, jobject self, const auto& a) {
            return await(j, x, self, milliseconds(j, x, a[0], a[1]));
        });
        j.method(cls, "isDone", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
            const auto f = stateOf<Future>(j, self);
            std::lock_guard<std::mutex> lk(f->mu);
            return JValue(f->done);
        });
        j.method(cls, "isCancelled", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) {
            const auto f = stateOf<Future>(j, self);
            std::lock_guard<std::mutex> lk(f->mu);
            return JValue(f->cancelled);
        });
        j.method(cls, "cancel", "(Z)Z", [](Jni& j, Ctx&, jobject self, const auto&) {
            const auto f = stateOf<Future>(j, self);
            std::lock_guard<std::mutex> lk(f->mu);
            if (f->done) return JValue(0);
            f->done = f->cancelled = true;
            f->cv.notify_all();
            return JValue(1);
        });
    }
}

// ----------------------------------------------------------------------------- threads ---

void registerThreads(Jni& j) {
    const std::string t = "java/lang/Thread", e = "java/lang/StackTraceElement";
    const auto sleep = [](Jni&, Ctx& x, jobject, const auto& a) {
        // The game's own clock: slow motion and fast forward count here too.
        const uint64_t until = GuestClock::monotonicNs() + uint64_t(std::clamp<int64_t>(int64_t(a[0]), 0, int64_t(1) << 40)) * 1000000;
        for (;;) {
            if (x.proc.stopping()) throw ProcessExit(0, "stopping");
            const uint64_t now = GuestClock::monotonicNs();
            if (now >= until) return JValue(0);
            restFor(std::chrono::nanoseconds(std::min<uint64_t>(until - now, 20000000)));
        }
    };
    j.method(t, "sleep", "(J)V", sleep);
    j.method(t, "sleep", "(JI)V", sleep);
    j.method(t, "join", "(J)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        if (!a[0]) return call(j, x, self, "java/lang/Thread", "join", "()V");
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::clamp<int64_t>(int64_t(a[0]), 0, 1 << 30));
        while (!x.proc.stopping() && std::chrono::steady_clock::now() < until && (call(j, x, self, "java/lang/Thread", "isAlive", "()Z") & 1))
            restFor(std::chrono::milliseconds(2));
        return JValue(0);
    });
    // Games' loggers look a few places up for who called them. An element's class is its text, its method's name `host`.
    j.superclasses[e] = "java/lang/Object";
    for (const bool throwable : {false, true})
        j.method(throwable ? "java/lang/Throwable" : "java/lang/Thread", "getStackTrace", "()[Ljava/lang/StackTraceElement;", [throwable](Jni& j, Ctx& x, jobject self, const auto&) {
            auto places = Dex::stackTrace(x.proc, j, throwable ? self : 0);
            // As on a phone, where these two are at the top of a thread's own list.
            if (!throwable) places.insert(places.begin(), {{"dalvik.system.VMStack", "getThreadStackTrace"}, {"java.lang.Thread", "getStackTrace"}});
            const jobject arr = j.newArray('L', uint32_t(places.size()));
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            j.get(arr)->cls = "[Ljava/lang/StackTraceElement;";
            for (size_t i = 0; i < places.size(); ++i) {
                const jobject place = j.newObject("java/lang/StackTraceElement");
                JObject* o = j.get(place);
                o->str = places[i].first;
                o->host = places[i].second;
                j.get(arr)->refs[i] = place;
            }
            return JValue(arr);
        });
    const auto place = [](Jni& j, jobject self) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        const auto* name = o ? std::any_cast<std::string>(&o->host) : nullptr;
        return std::pair(o ? o->str : std::string(), name ? *name : std::string());
    };
    j.method(e, "getClassName", "()Ljava/lang/String;", [place](Jni& j, Ctx&, jobject self, const auto&) { return JValue(j.newString(place(j, self).first)); });
    j.method(e, "getMethodName", "()Ljava/lang/String;", [place](Jni& j, Ctx&, jobject self, const auto&) { return JValue(j.newString(place(j, self).second)); });
    j.method(e, "getFileName", "()Ljava/lang/String;", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });   // null: not known, as in a game without debug information
    j.method(e, "toString", "()Ljava/lang/String;", [place](Jni& j, Ctx&, jobject self, const auto&) {
        const auto [owner, name] = place(j, self);
        return JValue(j.newString(owner + "." + name + "(Unknown Source)"));
    });
    for (const char* sig : {"()V", "(Ljava/io/PrintWriter;)V", "(Ljava/io/PrintStream;)V"})
        j.method("java/lang/Throwable", "printStackTrace", sig, [](Jni& j, Ctx& x, jobject self, const auto&) {
            static std::atomic<int> printed{0};   // some games do this in every frame
            if (printed++ >= 50) return JValue(0);
            x.proc.logf(LogLevel::Warning, "AndroidLog/w [System.err]: %s", Dex::describeException(j, x.proc, self).c_str());
            return JValue(0);
        });
    j.method(e, "getLineNumber", "()I", [](Jni&, Ctx&, jobject, const auto&) { return JValue(uint32_t(-1)); });
    j.method(e, "isNativeMethod", "()Z", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });

    const std::string b = "java/util/concurrent/atomic/AtomicBoolean";
    j.superclasses[b] = "java/lang/Object";
    const auto swap = [](Jni& j, jobject self, JValue v) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return o ? std::exchange(o->fields["value"], v & 1) : 0;
    };
    j.method(b, "<init>", "()V", [swap](Jni& j, Ctx&, jobject self, const auto&) { swap(j, self, 0); return JValue(0); });
    j.method(b, "<init>", "(Z)V", [swap](Jni& j, Ctx&, jobject self, const auto& a) { swap(j, self, a[0]); return JValue(0); });
    for (const char* n : {"set", "lazySet"}) j.method(b, n, "(Z)V", [swap](Jni& j, Ctx&, jobject self, const auto& a) { swap(j, self, a[0]); return JValue(0); });
    j.method(b, "getAndSet", "(Z)Z", [swap](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(swap(j, self, a[0])); });
    j.method(b, "get", "()Z", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(field(j, self, "value")); });
    j.method(b, "toString", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) { return JValue(j.newString(field(j, self, "value") ? "true" : "false")); });
    for (const char* n : {"compareAndSet", "weakCompareAndSet"})
        j.method(b, n, "(ZZ)Z", [](Jni& j, Ctx&, jobject self, const auto& a) {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            JObject* o = j.get(self);
            if (!o || o->fields["value"] != (a[0] & 1)) return JValue(0);
            o->fields["value"] = a[1] & 1;
            return JValue(1);
        });
}

// ------------------------------------------------------------------------------- files ---

void registerFiles(Jni& j) {
    Process& p = j.proc;
    const std::string f = "java/io/File";
    const auto path = [](Jni& j, jobject self) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        return o ? o->str : std::string();
    };
    const auto fileOf = [](Jni& j, const std::string& where) {
        const jobject h = j.newObject("java/io/File");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(h)) o->str = where;
        return h;
    };
    j.method(f, "isFile", "()Z", [&p, path](Jni& j, Ctx&, jobject self, const auto&) {
        std::error_code ec;
        return JValue(fs::is_regular_file(p.hostPath(path(j, self)), ec));
    });
    j.method(f, "isHidden", "()Z", [path](Jni& j, Ctx&, jobject self, const auto&) { return JValue(fs::path(path(j, self)).filename().string().starts_with(".")); });
    j.method(f, "isAbsolute", "()Z", [path](Jni& j, Ctx&, jobject self, const auto&) { return JValue(path(j, self).starts_with("/")); });
    j.method(f, "createNewFile", "()Z", [&p, path](Jni& j, Ctx&, jobject self, const auto&) {
        const std::string host = p.hostPath(path(j, self));
        std::error_code ec;
        if (fs::exists(host, ec)) return JValue(0);
        if (!std::ofstream(host, std::ios::binary)) raise(u"Ljava/io/IOException;");
        return JValue(1);
    });
    for (const char* n : {"getCanonicalFile", "getAbsoluteFile"})
        j.method(f, n, "()Ljava/io/File;", [fileOf](Jni& j, Ctx& x, jobject self, const auto&) {
            return JValue(fileOf(j, str(j, call(j, x, self, "java/io/File", "getAbsolutePath", "()Ljava/lang/String;"))));
        });
    j.method(f, "equals", "(Ljava/lang/Object;)Z", [path](Jni& j, Ctx&, jobject self, const auto& a) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(jobject(a[0]));
        return JValue(o && o->cls == "java/io/File" && o->str == path(j, self));
    });
    j.method(f, "hashCode", "()I", [path](Jni& j, Ctx&, jobject self, const auto&) {
        uint32_t h = 0;
        for (const unsigned char c : path(j, self)) h = h * 31 + c;
        return JValue(h ^ 1234321u);
    });
    j.method(f, "compareTo", "(Ljava/io/File;)I", [path](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(uint32_t(path(j, self).compare(path(j, jobject(a[0]))))); });
    for (const auto& [name, sig] : std::initializer_list<std::pair<const char*, const char*>>{
             {"setReadable", "(Z)Z"}, {"setReadable", "(ZZ)Z"}, {"setWritable", "(Z)Z"}, {"setWritable", "(ZZ)Z"}, {"setReadOnly", "()Z"}})
        j.method(f, name, sig, [](Jni&, Ctx&, jobject, const auto&) { return JValue(1); });
    j.method(f, "setLastModified", "(J)Z", [&p, path](Jni& j, Ctx&, jobject self, const auto& a) {
        std::error_code ec;
        const auto age = std::chrono::system_clock::now() - std::chrono::system_clock::time_point(std::chrono::milliseconds(int64_t(a[0])));
        fs::last_write_time(p.hostPath(path(j, self)), fs::file_time_type::clock::now() - std::chrono::duration_cast<fs::file_time_type::duration>(age), ec);
        return JValue(!ec);
    });
    for (const char* n : {"getFreeSpace", "getUsableSpace", "getTotalSpace"})
        j.method(f, n, "()J", [](Jni&, Ctx&, jobject, const auto&) { return JValue(uint64_t(4) << 30); });
    j.method(f, "deleteOnExit", "()V", [](Jni&, Ctx&, jobject, const auto&) { return JValue(0); });
    const auto temporary = [&p, path, fileOf](Jni& j, const std::string& start, std::string end, jobject dir) {
        if (end.empty()) end = ".tmp";
        const std::string folder = dir ? path(j, dir) : p.guestPath(p.homePath() + "/Library/Caches/app");
        std::error_code ec;
        fs::create_directories(p.hostPath(folder), ec);
        for (uint64_t n = GuestClock::monotonicNs();; ++n) {
            const std::string where = folder + "/" + start + std::to_string(n) + end, host = p.hostPath(where);
            if (fs::exists(host, ec)) continue;
            if (!std::ofstream(host, std::ios::binary)) raise(u"Ljava/io/IOException;");
            return JValue(fileOf(j, where));
        }
    };
    j.method(f, "createTempFile", "(Ljava/lang/String;Ljava/lang/String;)Ljava/io/File;", [temporary](Jni& j, Ctx&, jobject, const auto& a) { return temporary(j, str(j, a[0]), str(j, a[1]), 0); });
    j.method(f, "createTempFile", "(Ljava/lang/String;Ljava/lang/String;Ljava/io/File;)Ljava/io/File;", [temporary](Jni& j, Ctx&, jobject, const auto& a) { return temporary(j, str(j, a[0]), str(j, a[1]), jobject(a[2])); });

    // Opening a file that isn't there is an exception to Java code, which then makes its first one. (Engine drivers look at the stream.)
    for (const char* sig : {"(Ljava/io/File;)V", "(Ljava/lang/String;)V"})
        if (const auto found = j.impls.find("java/io/FileInputStream.<init>" + std::string(sig)); found != j.impls.end()) {
            const JMethod open = found->second;
            const bool byName = sig[7] == 'l';
            j.method("java/io/FileInputStream", "<init>", sig, [&p, path, open, byName](Jni& j, Ctx& x, jobject self, const auto& a) {
                std::error_code ec;
                if (j.interpretsDex.load(std::memory_order_relaxed) &&
                    !fs::is_regular_file(p.hostPath(byName ? str(j, a[0]) : path(j, jobject(a[0]))), ec)) raise(u"Ljava/io/FileNotFoundException;");
                return open(j, x, self, a);
            });
        }
    for (const auto& [sig, more] : std::initializer_list<std::pair<const char*, bool>>{{"(Ljava/lang/String;)V", false}, {"(Ljava/lang/String;Z)V", true}})
        j.method("java/io/FileOutputStream", "<init>", sig, [fileOf, more = more](Jni& j, Ctx& x, jobject self, const auto& a) {
            return call(j, x, self, "java/io/FileOutputStream", "<init>", "(Ljava/io/File;Z)V", {fileOf(j, str(j, a[0])), more ? a[1] : 0});
        });
    j.method("java/io/FileOutputStream", "write", "(I)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        const jobject one = j.newArray('B', 1);
        {
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(one)) o->data[0] = uint8_t(a[0]);
        }
        call(j, x, self, "java/io/FileOutputStream", "write", "([BII)V", {one, 0, 1});
        j.remove(one);
        return JValue(0);
    });

    // The private files of the app, by name.
    const auto priv = [&p](Jni& j, JValue name) {
        const std::string n = str(j, name);
        if (n.empty() || n.find('/') != std::string::npos) raise(u"Ljava/lang/IllegalArgumentException;");
        return p.guestPath(p.homePath() + "/Library/files") + "/" + n;
    };
    for (const char* ctx : {"android/content/Context", "android/app/Activity"}) {
        const std::string c = ctx;
        j.method(c, "openFileOutput", "(Ljava/lang/String;I)Ljava/io/FileOutputStream;", [priv, fileOf](Jni& j, Ctx& x, jobject, const auto& a) {
            const jobject out = j.newObject("java/io/FileOutputStream");
            call(j, x, out, "java/io/FileOutputStream", "<init>", "(Ljava/io/File;Z)V", {fileOf(j, priv(j, a[0])), JValue((a[1] & 0x8000) != 0)});
            return JValue(out);
        });
        j.method(c, "openFileInput", "(Ljava/lang/String;)Ljava/io/FileInputStream;", [&p, priv, fileOf](Jni& j, Ctx& x, jobject, const auto& a) {
            const std::string where = priv(j, a[0]);
            std::error_code ec;
            if (!fs::is_regular_file(p.hostPath(where), ec)) raise(u"Ljava/io/FileNotFoundException;");
            const jobject in = j.newObject("java/io/FileInputStream");
            call(j, x, in, "java/io/FileInputStream", "<init>", "(Ljava/io/File;)V", {fileOf(j, where)});
            return JValue(in);
        });
        j.method(c, "deleteFile", "(Ljava/lang/String;)Z", [&p, priv](Jni& j, Ctx&, jobject, const auto& a) {
            std::error_code ec;
            return JValue(fs::remove(p.hostPath(priv(j, a[0])), ec));
        });
        j.method(c, "getFileStreamPath", "(Ljava/lang/String;)Ljava/io/File;", [priv, fileOf](Jni& j, Ctx&, jobject, const auto& a) { return JValue(fileOf(j, priv(j, a[0]))); });
        j.method(c, "fileList", "()[Ljava/lang/String;", [&p](Jni& j, Ctx&, jobject, const auto&) {
            std::vector<jobject> names;
            std::error_code ec;
            for (const auto& e : fs::directory_iterator(p.homePath() + "/Library/files", ec)) names.push_back(j.newString(e.path().filename().string()));
            const jobject arr = j.newArray('L', uint32_t(names.size()));
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(arr)) { o->cls = "[Ljava/lang/String;"; o->refs = names; }
            return JValue(arr);
        });
        j.method(c, "getExternalFilesDirs", "(Ljava/lang/String;)[Ljava/io/File;", [](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject dir = jobject(call(j, x, self, "android/content/Context", "getExternalFilesDir", "(Ljava/lang/String;)Ljava/io/File;", {a[0]}));
            const jobject arr = j.newArray('L', 1);
            std::lock_guard<std::recursive_mutex> lk(j.mu);
            if (JObject* o = j.get(arr)) { o->cls = "[Ljava/io/File;"; o->refs = {dir}; }
            return JValue(arr);
        });
    }
}

// ----------------------------------------------------------------------- streams and text ---

void registerText(Jni& j) {
    const std::string out = "java/io/DataOutputStream";
    const auto writes = [&](const char* name, const char* sig, auto bytes) {
        j.method(out, name, sig, [bytes](Jni& j, Ctx& x, jobject self, const auto& a) {
            const std::string b = bytes(j, a);
            const jobject arr = j.newArray('B', uint32_t(b.size()));
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(arr)) o->data.assign(b.begin(), b.end());
            }
            call(j, x, self, "java/io/OutputStream", "write", "([BII)V", {arr, 0, b.size()});
            j.remove(arr);
            return JValue(0);
        });
    };
    const auto big = [](uint64_t v, int bytes) {
        std::string s;
        while (bytes--) s += char(v >> (bytes * 8));
        return s;
    };
    writes("writeFloat", "(F)V", [big](Jni&, const auto& a) { return big(a[0], 4); });
    writes("writeDouble", "(D)V", [big](Jni&, const auto& a) { return big(a[0], 8); });
    writes("writeChar", "(I)V", [big](Jni&, const auto& a) { return big(a[0], 2); });
    writes("writeBytes", "(Ljava/lang/String;)V", [](Jni& j, const auto& a) { return str(j, a[0]); });
    writes("writeUTF", "(Ljava/lang/String;)V", [big](Jni& j, const auto& a) {
        const std::string s = str(j, a[0]);
        if (s.size() > 65535) raise(u"Ljava/io/UTFDataFormatException;");
        return big(s.size(), 2) + s;
    });
    const std::string bytes = "java/io/ByteArrayOutputStream";
    j.method(bytes, "writeTo", "(Ljava/io/OutputStream;)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        const auto all = call(j, x, self, "java/io/ByteArrayOutputStream", "toByteArray", "()[B");
        return call(j, x, jobject(a[0]), "java/io/OutputStream", "write", "([B)V", {all});
    });
    for (const char* sig : {"()Ljava/lang/String;", "(Ljava/lang/String;)Ljava/lang/String;"})
        j.method(bytes, "toString", sig, [](Jni& j, Ctx& x, jobject self, const auto&) {
            const jobject all = jobject(call(j, x, self, "java/io/ByteArrayOutputStream", "toByteArray", "()[B"));
            std::string s;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                if (JObject* o = j.get(all)) s.assign(o->data.begin(), o->data.end());
            }
            return JValue(j.newString(s));
        });

    // Readers and writers with a named character set: UTF-8, as all text of ours.
    const std::string writer = "java/io/OutputStreamWriter", reader = "java/io/InputStreamReader";
    for (const char* sig : {"(Ljava/io/OutputStream;Ljava/lang/String;)V", "(Ljava/io/OutputStream;Ljava/nio/charset/Charset;)V"})
        j.method(writer, "<init>", sig, [](Jni& j, Ctx& x, jobject self, const auto& a) {
            return call(j, x, self, "java/io/OutputStreamWriter", "<init>", "(Ljava/io/OutputStream;)V", {a[0]});
        });
    for (const char* sig : {"(Ljava/io/InputStream;Ljava/lang/String;)V", "(Ljava/io/InputStream;Ljava/nio/charset/Charset;)V"})
        j.method(reader, "<init>", sig, [](Jni& j, Ctx& x, jobject self, const auto& a) {
            return call(j, x, self, "java/io/InputStreamReader", "<init>", "(Ljava/io/InputStream;)V", {a[0]});
        });
    const auto onFile = [&](const std::string& cls, const std::string& base, const std::string& stream, const std::string& type) {
        j.superclasses[cls] = base;
        for (const std::string& args : {std::string("Ljava/io/File;"), std::string("Ljava/lang/String;"), std::string("Ljava/io/File;Z"), std::string("Ljava/lang/String;Z")}) {
            if (args.ends_with("Z") && type != "OutputStream") continue;
            j.method(cls, "<init>", "(" + args + ")V", [base, stream, type, args](Jni& j, Ctx& x, jobject self, const auto& a) {
                const jobject s = j.newObject(stream);
                call(j, x, s, stream.c_str(), "<init>", ("(" + args + ")V").c_str(), a);
                return call(j, x, self, base.c_str(), "<init>", ("(Ljava/io/" + type + ";)V").c_str(), {s});
            });
        }
    };
    onFile("java/io/FileWriter", writer, "java/io/FileOutputStream", "OutputStream");
    onFile("java/io/FileReader", reader, "java/io/FileInputStream", "InputStream");
    j.method("java/io/BufferedWriter", "<init>", "(Ljava/io/Writer;I)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        return call(j, x, self, "java/io/BufferedWriter", "<init>", "(Ljava/io/Writer;)V", {a[0]});
    });
    j.method("java/io/PrintWriter", "<init>", "(Ljava/io/Writer;Z)V", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        return call(j, x, self, "java/io/PrintWriter", "<init>", "(Ljava/io/Writer;)V", {a[0]});
    });
    for (const char* sig : {"(Ljava/io/OutputStream;)V", "(Ljava/io/OutputStream;Z)V"})
        j.method("java/io/PrintWriter", "<init>", sig, [](Jni& j, Ctx& x, jobject self, const auto& a) {
            const jobject w = j.newObject("java/io/OutputStreamWriter");
            call(j, x, w, "java/io/OutputStreamWriter", "<init>", "(Ljava/io/OutputStream;)V", {a[0]});
            return call(j, x, self, "java/io/PrintWriter", "<init>", "(Ljava/io/Writer;)V", {w});
        });
    const auto put = [](Jni& j, Ctx& x, jobject self, const std::string& s) {
        call(j, x, self, "java/io/Writer", "write", "(Ljava/lang/String;)V", {j.newString(s)});
        return JValue(self);
    };
    const auto text = [](Jni& j, Ctx& x, JValue v) { return v ? str(j, call(j, x, jobject(v), "java/lang/Object", "toString", "()Ljava/lang/String;")) : std::string("null"); };
    const auto letter = [](JValue v) {
        const uint32_t c = uint16_t(v);
        std::string s;
        if (c < 0x80) s += char(c);
        else if (c < 0x800) { s += char(0xC0 | c >> 6); s += char(0x80 | (c & 63)); }
        else { s += char(0xE0 | c >> 12); s += char(0x80 | ((c >> 6) & 63)); s += char(0x80 | (c & 63)); }
        return s;
    };
    j.method("java/io/Writer", "write", "(I)V", [put, letter](Jni& j, Ctx& x, jobject self, const auto& a) { put(j, x, self, letter(a[0])); return JValue(0); });
    j.method("java/io/Writer", "append", "(C)Ljava/io/Writer;", [put, letter](Jni& j, Ctx& x, jobject self, const auto& a) { return put(j, x, self, letter(a[0])); });
    j.method("java/io/Writer", "append", "(Ljava/lang/CharSequence;)Ljava/io/Writer;", [put, text](Jni& j, Ctx& x, jobject self, const auto& a) { return put(j, x, self, text(j, x, a[0])); });
    for (const auto& [sig, part] : std::initializer_list<std::pair<const char*, bool>>{{"([C)V", false}, {"([CII)V", true}})
        j.method("java/io/Writer", "write", sig, [put, letter, part = part](Jni& j, Ctx& x, jobject self, const auto& a) {
            std::string s;
            {
                std::lock_guard<std::recursive_mutex> lk(j.mu);
                JObject* o = j.get(jobject(a[0]));
                if (!o) raise(u"Ljava/lang/NullPointerException;");
                const size_t n = o->data.size() / 2, from = part ? uint32_t(a[1]) : 0, count = part ? uint32_t(a[2]) : n;
                if (from > n || count > n - from) raise(u"Ljava/lang/IndexOutOfBoundsException;");
                for (size_t i = from; i < from + count; ++i) { uint16_t c; std::memcpy(&c, o->data.data() + i * 2, 2); s += letter(c); }
            }
            put(j, x, self, s);
            return JValue(0);
        });
    j.method("java/io/BufferedWriter", "newLine", "()V", [put](Jni& j, Ctx& x, jobject self, const auto&) { put(j, x, self, "\n"); return JValue(0); });
    const std::string print = "java/io/PrintWriter";
    j.method(print, "println", "()V", [put](Jni& j, Ctx& x, jobject self, const auto&) { put(j, x, self, "\n"); return JValue(0); });
    for (const char* type : {"Ljava/lang/String;", "Ljava/lang/Object;", "I", "J", "C", "Z", "F", "D"})
        for (const bool line : {false, true})
            j.method(print, line ? "println" : "print", "(" + std::string(type) + ")V", [put, text, letter, line, t = type[0]](Jni& j, Ctx& x, jobject self, const auto& a) {
                std::string s;
                if (t == 'L') s = text(j, x, a[0]);
                else if (t == 'I') s = std::to_string(int32_t(a[0]));
                else if (t == 'J') s = std::to_string(int64_t(a[0]));
                else if (t == 'C') s = letter(a[0]);
                else if (t == 'Z') s = a[0] & 1 ? "true" : "false";
                else if (t == 'F') s = str(j, j.invoke(x, j.methodId("java/lang/Float", "toString", "(F)Ljava/lang/String;", true), j.classFor("java/lang/Float"), {a[0]}));
                else s = str(j, j.invoke(x, j.methodId("java/lang/Double", "toString", "(D)Ljava/lang/String;", true), j.classFor("java/lang/Double"), {a[0]}));
                put(j, x, self, line ? s + "\n" : s);
                return JValue(0);
            });

    // Texts of the game by language: <name>_<language>.properties beside its classes. A game that has none is told so.
    const std::string bundle = "java/util/ResourceBundle";
    j.superclasses[bundle] = "java/lang/Object";
    j.superclasses["java/util/PropertyResourceBundle"] = bundle;
    const auto load = [](Jni& j, Ctx& x, std::string base) {
        std::replace(base.begin(), base.end(), '.', '/');
        const std::string language = str(j, call(j, x, jobject(j.invoke(x, j.methodId("java/util/Locale", "getDefault", "()Ljava/util/Locale;", true), j.classFor("java/util/Locale"), {})),
                                                 "java/util/Locale", "getLanguage", "()Ljava/lang/String;"));
        std::map<std::string, std::string> found;
        for (const std::string& end : {std::string(".properties"), "_" + language + ".properties"}) {
            std::ifstream in(x.proc.fenced(x.proc.bundlePath() + "/classpath/" + base + end));
            for (std::string line; std::getline(in, line);) {
                const size_t start = line.find_first_not_of(" \t\r");
                if (start == std::string::npos || line[start] == '#' || line[start] == '!') continue;
                const size_t cut = line.find_first_of("=:", start);
                if (cut == std::string::npos) continue;
                const auto trim = [](std::string s) {
                    while (!s.empty() && std::strchr(" \t\r", s.back())) s.pop_back();
                    return s.substr(std::min(s.find_first_not_of(" \t"), s.size()));
                };
                found[trim(line.substr(start, cut - start))] = trim(line.substr(cut + 1));
            }
        }
        if (found.empty()) raise(u"Ljava/util/MissingResourceException;");
        const jobject h = j.newObject("java/util/PropertyResourceBundle");
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(h)) o->host = std::move(found);
        return JValue(h);
    };
    for (const char* sig : {"(Ljava/lang/String;)Ljava/util/ResourceBundle;", "(Ljava/lang/String;Ljava/util/Locale;)Ljava/util/ResourceBundle;",
                            "(Ljava/lang/String;Ljava/util/Locale;Ljava/lang/ClassLoader;)Ljava/util/ResourceBundle;"})
        j.method(bundle, "getBundle", sig, [load](Jni& j, Ctx& x, jobject, const auto& a) { return load(j, x, str(j, a[0])); });
    const auto lookup = [](Jni& j, jobject self, const std::string& key) -> std::optional<std::string> {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        JObject* o = j.get(self);
        const auto* all = o ? std::any_cast<std::map<std::string, std::string>>(&o->host) : nullptr;
        if (!all) return std::nullopt;
        const auto it = all->find(key);
        return it == all->end() ? std::nullopt : std::optional(it->second);
    };
    j.method(bundle, "containsKey", "(Ljava/lang/String;)Z", [lookup](Jni& j, Ctx&, jobject self, const auto& a) { return JValue(lookup(j, self, str(j, a[0])).has_value()); });
    for (const char* sig : {"getString(Ljava/lang/String;)Ljava/lang/String;", "getObject(Ljava/lang/String;)Ljava/lang/Object;"})
        j.method(bundle, std::string(sig, 9), sig + 9, [lookup](Jni& j, Ctx&, jobject self, const auto& a) {
            const auto s = lookup(j, self, str(j, a[0]));
            if (!s) raise(u"Ljava/util/MissingResourceException;");
            return JValue(j.newString(*s));
        });

    // Characters beyond the first 65536 are two chars in Java (code points).
    const std::string ch = "java/lang/Character";
    const auto of = [&](const char* name, const char* sig, auto fn) { j.method(ch, name, sig, [fn](Jni&, Ctx&, jobject, const auto& a) { return JValue(uint32_t(fn(a))); }); };
    of("charCount", "(I)I", [](const auto& a) { return uint32_t(a[0]) >= 0x10000 ? 2 : 1; });
    of("isValidCodePoint", "(I)Z", [](const auto& a) { return uint32_t(a[0]) <= 0x10FFFF; });
    of("isSupplementaryCodePoint", "(I)Z", [](const auto& a) { return uint32_t(a[0]) - 0x10000 < 0x100000; });
    of("isHighSurrogate", "(C)Z", [](const auto& a) { return (a[0] & 0xFC00) == 0xD800; });
    of("isLowSurrogate", "(C)Z", [](const auto& a) { return (a[0] & 0xFC00) == 0xDC00; });
    of("isSurrogate", "(C)Z", [](const auto& a) { return (a[0] & 0xF800) == 0xD800; });
    of("isSurrogatePair", "(CC)Z", [](const auto& a) { return (a[0] & 0xFC00) == 0xD800 && (a[1] & 0xFC00) == 0xDC00; });
    of("toCodePoint", "(CC)I", [](const auto& a) { return ((uint32_t(a[0]) & 0x3FF) << 10) + (uint32_t(a[1]) & 0x3FF) + 0x10000; });
    for (const char* sig : {"(I)Z", "(C)Z"}) {
        const auto word = [](uint32_t c) { return (c | 32) - 'a' < 26 || c == '_' || c == '$' || c >= 0xAA; };
        of("isJavaIdentifierStart", sig, [word](const auto& a) { return word(uint32_t(a[0])); });
        of("isJavaIdentifierPart", sig, [word](const auto& a) { return word(uint32_t(a[0])) || uint32_t(a[0]) - '0' < 10; });
        of("isISOControl", sig, [](const auto& a) { const uint32_t c = uint32_t(a[0]); return c < 0x20 || c - 0x7F < 0x21; });
    }
    j.method(ch, "toChars", "(I)[C", [](Jni& j, Ctx&, jobject, const auto& a) {
        const uint32_t c = uint32_t(a[0]);
        if (c > 0x10FFFF) raise(u"Ljava/lang/IllegalArgumentException;");
        const uint16_t two[2] = {uint16_t(c < 0x10000 ? c : 0xD7C0 + (c >> 10)), uint16_t(0xDC00 | (c & 0x3FF))};
        const jobject arr = j.newArray('C', c < 0x10000 ? 1 : 2);
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        if (JObject* o = j.get(arr)) std::memcpy(o->data.data(), two, o->data.size());
        return JValue(arr);
    });
    const std::string s = "java/lang/String";
    const auto charAt = [](Jni& j, Ctx& x, jobject self, int32_t i) { return uint32_t(uint16_t(call(j, x, self, "java/lang/String", "charAt", "(I)C", {uint32_t(i)}))); };
    const auto length = [](Jni& j, Ctx& x, jobject self) { return int32_t(call(j, x, self, "java/lang/String", "length", "()I")); };
    j.method(s, "codePointAt", "(I)I", [charAt, length](Jni& j, Ctx& x, jobject self, const auto& a) {
        const int32_t i = int32_t(a[0]), n = length(j, x, self);
        if (i < 0 || i >= n) raise(u"Ljava/lang/StringIndexOutOfBoundsException;");
        const uint32_t hi = charAt(j, x, self, i), lo = i + 1 < n ? charAt(j, x, self, i + 1) : 0;
        return JValue((hi & 0xFC00) == 0xD800 && (lo & 0xFC00) == 0xDC00 ? ((hi & 0x3FF) << 10) + (lo & 0x3FF) + 0x10000 : hi);
    });
    j.method(s, "codePointCount", "(II)I", [charAt, length](Jni& j, Ctx& x, jobject self, const auto& a) {
        const int32_t from = int32_t(a[0]), to = int32_t(a[1]);
        if (from < 0 || from > to || to > length(j, x, self)) raise(u"Ljava/lang/IndexOutOfBoundsException;");
        uint32_t n = uint32_t(to - from);
        for (int32_t i = from; i + 1 < to; ++i)
            if ((charAt(j, x, self, i) & 0xFC00) == 0xD800 && (charAt(j, x, self, i + 1) & 0xFC00) == 0xDC00) { --n; ++i; }
        return JValue(n);
    });
    j.method(s, "contentEquals", "(Ljava/lang/CharSequence;)Z", [text](Jni& j, Ctx& x, jobject self, const auto& a) { return JValue(a[0] && text(j, x, a[0]) == str(j, self)); });
    j.method(s, "compareToIgnoreCase", "(Ljava/lang/String;)I", [](Jni& j, Ctx& x, jobject self, const auto& a) {
        const auto low = [&](jobject h) { return JValue(call(j, x, jobject(call(j, x, h, "java/lang/String", "toUpperCase", "()Ljava/lang/String;")), "java/lang/String", "toLowerCase", "()Ljava/lang/String;")); };
        return call(j, x, jobject(low(self)), "java/lang/String", "compareTo", "(Ljava/lang/String;)I", {low(jobject(a[0]))});
    });
    j.method(s, "intern", "()Ljava/lang/String;", [](Jni& j, Ctx&, jobject self, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        const auto [it, fresh] = j.staticFields.emplace("hvm.intern." + str(j, self), self);
        if (fresh) keep(j, self);
        return JValue(it->second);
    });
    j.method("java/lang/System", "exit", "(I)V", [](Jni& j, Ctx&, jobject, const auto&) {
        std::lock_guard<std::recursive_mutex> lk(j.mu);
        j.staticFields["hvm.activityFinished"] = 1;
        return JValue(0);
    });
}

} // namespace

void startMainQueue(Process& p) {
    auto& q = p.service<MainQueue>();
    std::lock_guard<std::mutex> lk(q.mu);
    q.on = true;
    q.main = std::this_thread::get_id();
}

void drainMainQueue(Jni& j, Ctx& x) {
    auto& q = x.proc.service<MainQueue>();
    uint64_t until;
    {
        std::lock_guard<std::mutex> lk(q.mu);
        until = q.next;            // what these add waits for the next frame, so a loop of posts doesn't hold the picture
    }
    while (!x.proc.stopping() && !Dex::pendingException(x.proc)) {
        MainQueue::Item item;
        {
            std::lock_guard<std::mutex> lk(q.mu);
            const int64_t now = nowMs();
            auto first = q.items.end();
            for (auto i = q.items.begin(); i != q.items.end(); ++i)
                if (i->due <= now && i->order < until && (first == q.items.end() || std::pair(i->due, i->order) < std::pair(first->due, first->order))) first = i;
            if (first == q.items.end()) return;
            item = *first;
            q.items.erase(first);
        }
        dispatch(j, x, item);
    }
}

void registerJavaExtras(Jni& j) {
    registerQueue(j);
    registerIntents(j);
    registerPools(j);
    registerThreads(j);
    registerFiles(j);
    registerText(j);
    registerJavaExtrasMore(j);
    Dex::registerReflection(j);
}

} // namespace Hydrogen::Runtime::Android
