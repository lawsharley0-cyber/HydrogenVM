#include "runtime/android/dex/Machine.hpp"
#include "runtime/Rest.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <map>
#include <set>
#include <thread>

namespace Hydrogen::Runtime::Android::Dex {
namespace {

using Symbol = std::pair<std::u16string, std::u16string>;

struct LinkedClass;
// As Android names a class that isn't there: java/util/List for Ljava/util/List;.
std::u16string plainName(std::u16string_view type) {
    return std::u16string(type.size() > 2 && type.front() == u'L' ? type.substr(1, type.size() - 2) : type);
}
struct BoundMethod {
    LinkedClass* owner;
    EncodedMethod method;
};
struct BoundField {
    BoundField(LinkedClass* cls, bool stat, char16_t letter, uint32_t at, uint64_t initial)
        : owner(cls), isStatic(stat), type(letter), place(at), bits(initial) {}
    LinkedClass* owner;
    bool isStatic;
    char16_t type;              // its first letter
    uint32_t flags = 0;         // public, static, final ...
    uint32_t index = 0;         // in its file
    uint32_t place;             // in the object, among its fields and those of the classes above
    std::atomic<uint64_t> bits; // of a static one
    Value value() const { return {kindOf(type), bits.load()}; }
};

// A file's fields and calls as this machine links them.
struct CallSite {
    const std::u16string* owner;
    Symbol key;
    LinkedClass* declared;
    bool nothing;   // Object's own constructor
    std::atomic<const BoundMethod*> fixed{nullptr};   // the static one, when it was found
    // Where a call went from an object of this type. `caller` counts for calls to super only.
    struct Hit {
        const Arena::Type* type;
        InvokeKind kind;
        const LinkedClass* caller;
        const BoundMethod* method;
    };
    std::array<std::atomic<const Hit*>, 8> hits{};
    ~CallSite() { for (auto& hit : hits) delete hit.load(); }
    const BoundMethod* find(const Arena::Type& type, InvokeKind kind, const LinkedClass* caller) const {
        for (const auto& slot : hits) {
            const Hit* hit = slot.load(std::memory_order_acquire);
            if (!hit) return nullptr;
            if (hit->type == &type && hit->kind == kind && hit->caller == caller) return hit->method;
        }
        return nullptr;
    }
    void remember(const Arena::Type& type, InvokeKind kind, const LinkedClass* caller, const BoundMethod* method) {
        auto made = std::make_unique<const Hit>(Hit{&type, kind, caller, method});
        for (auto& slot : hits) {
            const Hit* none = nullptr;
            if (slot.compare_exchange_strong(none, made.get(), std::memory_order_acq_rel)) { made.release(); return; }
        }
    }
};
struct LinkedUnit final : Unit {
    LinkedUnit(Arena& heap, std::shared_ptr<const File> dex) : Unit(heap, *dex), keep(std::move(dex)), fields(file.fieldCount()) {
        calls.allocate(file.methodCount());
    }
    std::shared_ptr<const File> keep;
    std::vector<std::atomic<BoundField*>> fields;
    Lazy<CallSite> calls;
};

struct LinkedClass {
    std::u16string name, superName;
    std::shared_ptr<const File> file;
    LinkedUnit* unit = nullptr;
    uint32_t slots = 0;   // fields in an object of this class, with those of the classes above
    uint32_t flags = 0;
    std::u16string genericSignature;
    uint32_t annotations = 0;   // where the file tells of them
    LinkedClass* super = nullptr;
    std::vector<LinkedClass*> interfaces;
    std::vector<std::u16string> externalInterfaces;
    bool platform = false;
    std::map<Symbol, BoundMethod> local;
    std::map<Symbol, BoundMethod> vtable;
    std::map<Symbol, BoundField> fields;
    enum Status { Uninitialized, Initializing, Initialized, Failed };
    std::atomic<Status> status{Uninitialized};
    std::mutex initMutex;
    std::condition_variable initChanged;
    std::thread::id initializer;
};

Value narrowed(char16_t type, Value value) {
    if (value.kind != kindOf(type)) throw FormatError("field value kind disagrees with type");
    if (type == u'Z') value.bits &= 1;
    if (type == u'B') value.bits = uint32_t(int8_t(uint8_t(value.bits)));
    if (type == u'S') value.bits = uint32_t(int16_t(uint16_t(value.bits)));
    if (type == u'C') value.bits &= 65535;
    return value;
}

const BoundMethod* localMethod(LinkedClass* cls, const Symbol& key) {
    for (; cls; cls = cls->super) {
        const auto it = cls->local.find(key);
        if (it != cls->local.end()) return &it->second;
    }
    return nullptr;
}

BoundField* resolveField(LinkedClass* cls, const Symbol& key) {
    const auto it = cls->fields.find(key);
    if (it != cls->fields.end()) return &it->second;
    for (auto* interface : cls->interfaces)
        if (auto* field = resolveField(interface, key)) return field;
    return cls->super ? resolveField(cls->super, key) : nullptr;
}

} // namespace

struct Machine::State final : Linkage, std::enable_shared_from_this<Machine::State> {
    State(std::shared_ptr<ClassPath> path, Scheduler schedule, Host host)
        : path(std::move(path)), schedule(std::move(schedule)), host(std::move(host)),
          arena(512 * 1024 * 1024, [this](auto from, auto to) { return assignable(from, to); },
                this->host.checkMonitorStop, this->host.waitPump) {
        if (!this->path) throw FormatError("missing DEX class path");
    }

    std::shared_ptr<ClassPath> path;
    Scheduler schedule;
    Host host;
    Arena arena;
    std::recursive_mutex linkMutex;
    std::map<std::u16string, std::unique_ptr<LinkedClass>, std::less<>> classes;
    std::set<std::u16string, std::less<>> loading;
    std::set<std::u16string, std::less<>> absent;
    std::mutex dataMutex;
    std::map<std::u16string, uint32_t> mirrors;
    std::map<uint32_t, std::u16string> mirrorTypes;
    std::vector<const BoundField*> numbered;   // for Unsafe: a field's number is where it is here
    std::map<const File*, std::unique_ptr<LinkedUnit>> units;

    struct Worker {
        std::mutex mutex;
        std::condition_variable done;
        bool finished = false;
        std::exception_ptr fault;
    };
    std::map<uint32_t, std::shared_ptr<Worker>> workers;

    // The class of a type that the heap knows; it is asked for only once.
    LinkedClass* linked(const Arena::Type& type) {
        static char none;
        if (void* known = type.linked.load(std::memory_order_acquire)) return known == &none ? nullptr : static_cast<LinkedClass*>(known);
        LinkedClass* cls = link(type.name);
        type.linked.store(cls ? static_cast<void*>(cls) : &none, std::memory_order_release);
        return cls;
    }

    LinkedClass* link(std::u16string_view type, unsigned depth = 0) {
        if (depth >= 256) throw FormatError("DEX class hierarchy is too deep");
        std::lock_guard lock(linkMutex);
        if (auto it = classes.find(type); it != classes.end()) return it->second.get();
        if (absent.contains(type)) return nullptr;
        const auto [key, fresh] = loading.emplace(type);
        if (!fresh) throw FormatError("cyclic DEX class hierarchy");
        struct Remove {
            decltype(loading)& set;
            decltype(loading)::iterator key;
            ~Remove() { set.erase(key); }
        } remove{loading, key};
        const auto location = path->find(type);
        if (!location) {
            absent.emplace(type);
            return nullptr;
        }
        const auto& file = *location->file;
        const auto cls = file.classDef(location->index);
        auto made = std::make_unique<LinkedClass>();
        made->name = type;
        made->file = location->file;
        auto& unit = units[location->file.get()];
        if (!unit) unit = std::make_unique<LinkedUnit>(arena, location->file);
        made->unit = unit.get();
        made->flags = cls.flags;
        made->platform = location->platform;
        made->genericSignature = cls.genericSignature;
        made->annotations = cls.annotations;
        if (cls.super != noIndex) {
            made->superName = file.type(cls.super);
            made->super = link(made->superName, depth + 1);
            if (made->super) made->slots = made->super->slots;
        }
        for (const auto id : cls.interfaces) {
            auto name = file.type(id);
            if (auto* iface = link(name, depth + 1)) made->interfaces.push_back(iface);
            else made->externalInterfaces.push_back(std::move(name));
        }

        // Java 8 default interface methods: inherit concrete methods from implemented interfaces,
        // letting superclass implementations take precedence over interface defaults.
        for (const auto* iface : made->interfaces) {
            for (const auto& [sym, bm] : iface->vtable) {
                if ((bm.method.flags & 0x0400u) == 0 && bm.method.codeOffset != 0)
                    made->vtable.try_emplace(sym, bm);
            }
        }
        if (made->super) {
            for (const auto& [sym, bm] : made->super->vtable)
                made->vtable.insert_or_assign(sym, bm);
        }
        auto addMethods = [&](const auto& methods, bool virt) {
            for (const auto& method : methods) {
                const auto id = file.method(method.index);
                Symbol symbol{file.string(id.name), file.signature(id.proto)};
                const BoundMethod bound{made.get(), method};
                if (!made->local.emplace(symbol, bound).second) throw FormatError("duplicate linked method");
                if (virt) made->vtable.insert_or_assign(std::move(symbol), bound);
            }
        };
        addMethods(cls.directMethods, false);
        addMethods(cls.virtualMethods, true);

        auto addFields = [&](const auto& members, bool stat) {
            for (size_t i = 0; i < members.size(); ++i) {
                const auto id = file.field(members[i].index);
                Symbol symbol{file.string(id.name), file.type(id.type)};
                Value initial{kindOf(symbol.second.at(0))};
                if (stat && i < cls.staticValues.size()) {
                    const auto& val = cls.staticValues[i];
                    if (initial.kind == ValueKind::Reference) {
                        if (val.type == 0x17 && symbol.second == u"Ljava/lang/String;")
                            initial.bits = arena.intern(file.string(uint32_t(val.bits)));
                        else if (val.type != 0x1e) throw FormatError("unsupported reference static initializer");
                    } else {
                        if (val.type >= 0x15 && val.type != 0x1f) throw FormatError("nonprimitive static initializer");
                        initial.bits = val.bits;
                    }
                    initial = narrowed(symbol.second[0], initial);
                }
                const auto [at, fresh] = made->fields.try_emplace(std::move(symbol), made.get(), stat, char16_t(0), stat ? 0 : made->slots++, initial.bits);
                if (!fresh) throw FormatError("duplicate linked field");
                at->second.type = at->first.second[0];
                at->second.flags = members[i].flags;
                at->second.index = members[i].index;
            }
        };
        addFields(cls.staticFields, true);
        addFields(cls.instanceFields, false);
        return classes.emplace(std::u16string(type), std::move(made)).first->second.get();
    }

    void newRound() override { if (host.checkMonitorStop) host.checkMonitorStop(); }

    LinkedClass& requireClass(std::u16string_view type) {
        if (auto* cls = link(type)) return *cls;
        throw JavaException{u"Ljava/lang/NoClassDefFoundError;", 0, plainName(type)};
    }

    bool assignable(std::u16string_view from, std::u16string_view to) {
        std::set<LinkedClass*> visited;
        std::vector<LinkedClass*> pending{link(from)};
        while (!pending.empty()) {
            auto* cls = pending.back();
            pending.pop_back();
            if (!cls || !visited.insert(cls).second) continue;
            if (cls->name == to || cls->superName == to) return true;
            if (!cls->super && !cls->superName.empty() && arena.assignable(cls->superName, to)) return true;
            for (const auto& iface : cls->externalInterfaces)
                if (arena.assignable(iface, to)) return true;
            pending.push_back(cls->super);
            pending.insert(pending.end(), cls->interfaces.begin(), cls->interfaces.end());
        }
        return false;
    }

    Value callBoundary(std::u16string_view owner, const Symbol& symbol, bool isStatic, bool native,
                       std::span<const Value> args) {
        if (host.call)
            if (auto value = host.call(owner, symbol.first, symbol.second, isStatic, native, args))
                return *value;
        if (!native && host.missing)
            if (auto value = host.missing(owner, symbol.first, symbol.second, isStatic, args)) return *value;
        throw JavaException{native ? u"Ljava/lang/UnsatisfiedLinkError;" : u"Ljava/lang/NoSuchMethodError;", 0, std::u16string(owner) + u"." + symbol.first + symbol.second};
    }

    // The first class above `cls` that isn't the game's own: a game's Activity is an android/app/Activity.
    // Android's own verifier lets any object stand where an interface is declared; a call on it finds out.
    bool isInterface(std::u16string_view type) {
        const auto* cls = link(type);
        return cls && cls->flags & 0x200;
    }

    std::u16string platformAncestor(const LinkedClass& cls) const {
        const LinkedClass* c = &cls;
        for (int depth = 0; c->super && depth < 256; ++depth) c = c->super;
        return c->superName;
    }

    Value run(const BoundMethod& method, std::span<const Value> args, Budget& budget) {
        if (method.method.flags & 0x100) {
            const auto& file = *method.owner->file;
            const auto id = file.method(method.method.index);
            return callBoundary(method.owner->name, {file.string(id.name), file.signature(id.proto)},
                                method.method.flags & 8, true, args);
        }
        if (!method.method.codeOffset) {
            // An Iterator or the like that the code outside made.
            if (method.owner->platform && host.call) {
                const auto& file = *method.owner->file;
                const auto id = file.method(method.method.index);
                if (auto value = host.call(method.owner->name, file.string(id.name), file.signature(id.proto), false, false, args)) return *value;
            }
            throw JavaException{u"Ljava/lang/AbstractMethodError;"};
        }
        const auto result = executeLinked(arena, this, *method.owner->unit, method.method, args, budget);
        if (const auto* exception = std::get_if<JavaException>(&result)) {
            static const bool traceExc = std::getenv("HVM_DEX_TRACE_EXC") != nullptr;
            if (traceExc) {
                auto asc = [](std::u16string_view s) {
                    std::string o; o.reserve(s.size());
                    for (char16_t c : s) o.push_back(c < 128 ? char(c) : '?');
                    return o;
                };
                const auto& file = *method.owner->file;
                const auto id = file.method(method.method.index);
                std::fprintf(stderr, "[dex-exc] %s in %s.%s%s\n",
                             asc(exception->type).c_str(),
                             asc(method.owner->name).c_str(),
                             asc(file.string(id.name)).c_str(),
                             asc(file.signature(id.proto)).c_str());
            }
            throw *exception;
        }
        return std::get<Value>(result);
    }

    void initialize(LinkedClass& cls, Budget& budget) {
        if (cls.status.load(std::memory_order_acquire) == LinkedClass::Initialized) return;
        {
            std::unique_lock lock(cls.initMutex);
            const auto self = std::this_thread::get_id();
            while (cls.status == LinkedClass::Initializing && cls.initializer != self)
                restFor(cls.initChanged, lock, std::chrono::milliseconds(50));
            if (cls.status == LinkedClass::Initialized || cls.status == LinkedClass::Initializing) return;
            if (cls.status == LinkedClass::Failed) throw JavaException{u"Ljava/lang/NoClassDefFoundError;", 0, plainName(cls.name)};
            cls.status = LinkedClass::Initializing;
            cls.initializer = self;
        }
        auto finish = [&](LinkedClass::Status status) {
            std::lock_guard lock(cls.initMutex);
            cls.status = status;
            cls.initializer = {};
            cls.initChanged.notify_all();
        };
        try {
            if (cls.super && !(cls.flags & 0x200)) initialize(*cls.super, budget);
            if (const auto it = cls.local.find({u"<clinit>", u"()V"}); it != cls.local.end()) {
                try { run(it->second, {}, budget); }
                catch (const JavaException& err) {
                    if (arena.assignable(err.type, u"Ljava/lang/Error;")) throw;
                    throw JavaException{u"Ljava/lang/ExceptionInInitializerError;"};
                }
            }
        } catch (...) {
            finish(LinkedClass::Failed);
            throw;
        }
        finish(LinkedClass::Initialized);
    }

    void raised(uint32_t exception, const std::u16string& message) override { if (host.raised) host.raised(exception, message); }
    uint32_t newInstance(const Arena::Type& type, Budget& budget) override {
        if (auto* cls = linked(type)) {
            if (cls->flags & (0x200 | 0x400)) throw JavaException{u"Ljava/lang/InstantiationError;"};
            initialize(*cls, budget);
        } else if (!host.hasClass || !host.hasClass(type.name)) {
            throw JavaException{u"Ljava/lang/NoClassDefFoundError;", 0, plainName(type.name)};
        }
        return arena.object(type);
    }

    uint32_t classObject(const std::u16string& type) override {
        if (type.starts_with(u'L') && type != u"Ljava/lang/Object;" &&
            type != u"Ljava/lang/String;" && type != u"Ljava/lang/Class;" &&
            !link(type) && (!host.hasClass || !host.hasClass(type)))
            throw JavaException{u"Ljava/lang/NoClassDefFoundError;", 0, plainName(type)};
        std::lock_guard lock(dataMutex);
        auto& mirror = mirrors[type];
        if (!mirror) {
            mirror = arena.object(u"Ljava/lang/Class;");
            mirrorTypes[mirror] = type;
        }
        return mirror;
    }

    Value field(Unit& base, uint32_t index, std::optional<uint32_t> receiver,
                std::optional<Value> write, Budget& budget) override {
        auto& unit = static_cast<LinkedUnit&>(base);
        const auto id = unit.file.field(index);
        auto* member = unit.fields[index].load(std::memory_order_acquire);
        if (!member) {
            const auto& name = unit.file.type(id.owner);
            const Symbol key{unit.file.string(id.name), unit.file.type(id.type)};
            auto* cls = link(name);
            member = cls ? resolveField(cls, key) : nullptr;
            if (!member) {
                if (host.field) {
                    if (auto value = host.field(name, key.first, key.second, receiver, write)) return *value;
                }
                throw JavaException{u"Ljava/lang/NoSuchFieldError;"};
            }
            unit.fields[index].store(member, std::memory_order_release);
        }
        if (member->isStatic == receiver.has_value()) throw JavaException{u"Ljava/lang/IncompatibleClassChangeError;"};
        if (!receiver) initialize(*member->owner, budget);
        else if (!arena.instance(*receiver, member->owner->name))
            throw FormatError("instance field receiver has unrelated type");
        if (!write) return receiver ? Value{kindOf(member->type), arena.field(*receiver, member->place)} : member->value();
        *write = narrowed(member->type, *write);
        if (const auto& type = unit.file.type(id.type);
            write->kind == ValueKind::Reference && write->bits && !arena.instance(uint32_t(write->bits), type) && !isInterface(type)) {
            auto u8 = [](std::u16string_view s) { return std::string(s.begin(), s.end()); };
            throw FormatError("instance field value has unrelated type: " + u8(arena.typeOf(uint32_t(write->bits))) +
                              " -> " + u8(type) + " on " + u8(unit.file.type(id.owner)) + "." + u8(unit.file.string(id.name)));
        }
        if (receiver) arena.setField(*receiver, member->place, linked(arena.typeInfo(*receiver))->slots, write->bits);
        else member->bits.store(write->bits);
        return *write;
    }

    // For a machine without a host; with one, java.lang.Thread is the host's.
    Value threadMethod(const LinkedClass& receiver, const Symbol& key, uint32_t reference) {
        const Value self{ValueKind::Reference, reference};
        if (host.call)
            if (auto value = host.call(u"Ljava/lang/Thread;", key.first, key.second, false, false, {&self, 1})) return *value;
        if (key.second != u"()V") throw JavaException{u"Ljava/lang/NoSuchMethodError;"};
        if (key.first == u"<init>") return {ValueKind::Void};
        if (key.first == u"join") {
            std::shared_ptr<Worker> task;
            {
                std::lock_guard lock(dataMutex);
                if (const auto it = workers.find(reference); it != workers.end()) task = it->second;
            }
            if (task) {
                std::unique_lock lock(task->mutex);
                while (!task->finished) restFor(task->done, lock, std::chrono::milliseconds(50));
                if (task->fault) std::rethrow_exception(task->fault);
            }
            return {ValueKind::Void};
        }
        if (key.first != u"start") throw JavaException{u"Ljava/lang/NoSuchMethodError;"};
        if (!schedule) throw JavaException{u"Ljava/lang/UnsupportedOperationException;"};
        const auto entry = receiver.vtable.find({u"run", u"()V"});
        if (entry == receiver.vtable.end()) throw JavaException{u"Ljava/lang/NoSuchMethodError;"};
        auto task = std::make_shared<Worker>();
        {
            std::lock_guard lock(dataMutex);
            if (!workers.emplace(reference, task).second)
                throw JavaException{u"Ljava/lang/IllegalThreadStateException;"};
        }
        auto work = [self = shared_from_this(), task, method = entry->second, reference] {
            try {
                Budget budget{.endless = true};
                const Value argument{ValueKind::Reference, reference};
                self->run(method, {&argument, 1}, budget);
            } catch (const JavaException&) {
                // An uncaught guest exception ends this Java thread.
            } catch (...) {
                task->fault = std::current_exception();
            }
            std::lock_guard lock(task->mutex);
            task->finished = true;
            task->done.notify_all();
        };
        try {
            if (schedule(std::move(work))) return {ValueKind::Void};
        } catch (...) {
            std::lock_guard lock(dataMutex);
            workers.erase(reference);
            throw;
        }
        std::lock_guard lock(dataMutex);
        workers.erase(reference);
        throw JavaException{u"Ljava/lang/OutOfMemoryError;"};
    }

    std::optional<Value> invokeExternalAncestor(const LinkedClass& start, const LinkedClass& receiver,
                                                const Symbol& key, uint32_t reference,
                                                std::span<const Value> args, bool includeInterfaces) {
        std::set<const LinkedClass*> visited;
        std::vector<std::u16string_view> candidates;
        std::vector<const LinkedClass*> pending;
        for (const LinkedClass* c = &start; c && visited.insert(c).second; c = c->super) {
            if (!c->super && !c->superName.empty()) {
                if (c->superName == u"Ljava/lang/Thread;" && key.second == u"()V" &&
                    (key.first == u"<init>" || key.first == u"start" || key.first == u"join"))
                    return threadMethod(receiver, key, reference);
                candidates.push_back(c->superName);
            }
            if (includeInterfaces) {
                for (const auto& iface : c->externalInterfaces) candidates.push_back(iface);
                pending.insert(pending.end(), c->interfaces.begin(), c->interfaces.end());
            }
        }
        while (!pending.empty()) {
            const LinkedClass* iface = pending.back();
            pending.pop_back();
            if (!iface || !visited.insert(iface).second) continue;
            for (const auto& ext : iface->externalInterfaces) candidates.push_back(ext);
            pending.insert(pending.end(), iface->interfaces.begin(), iface->interfaces.end());
        }
        if (host.call) {
            for (const auto candidate : candidates) {
                if (auto value = host.call(candidate, key.first, key.second, false, false, args))
                    return *value;
            }
        }
        return std::nullopt;
    }

    CallSite& callSite(LinkedUnit& unit, uint32_t index) {
        const auto id = unit.file.method(index);
        // Only the links in it change, and those are atomic.
        return const_cast<CallSite&>(unit.calls.get(index, [&]() -> CallSite {
            const auto& owner = unit.file.type(id.owner);
            Symbol key{unit.file.string(id.name), unit.file.signature(id.proto)};
            const bool nothing = owner == u"Ljava/lang/Object;" && key == Symbol{u"<init>", u"()V"};
            return {&owner, std::move(key), link(owner), nothing};
        }));
    }

    Value invoke(Unit& base, const EncodedMethod& caller, uint32_t methodIndex,
                 InvokeKind kind, std::span<const Value> args, Budget& budget) override {
        auto& unit = static_cast<LinkedUnit&>(base);
        auto& site = callSite(unit, methodIndex);
        const auto& owner = *site.owner;
        const Symbol& key = site.key;
        if (kind == InvokeKind::Static) {
            if (!site.declared) return callBoundary(owner, key, true, false, args);
            const auto* method = site.fixed.load(std::memory_order_acquire);
            if (!method && !localMethod(site.declared, key))   // Thread.sleep() through the game's own kind of Thread
                if (const auto ancestor = platformAncestor(*site.declared); ancestor != u"Ljava/lang/Object;")
                    return callBoundary(ancestor, key, true, false, args);
            if (!method) {
                method = &staticMethod(site.declared, key);
                site.fixed.store(method, std::memory_order_release);
            }
            initialize(*method->owner, budget);
            return run(*method, args, budget);
        }
        if (args.empty() || !args[0].bits) throw JavaException{u"Ljava/lang/NullPointerException;"};
        if (kind == InvokeKind::Direct && site.nothing) return {ValueKind::Void};
        const auto reference = uint32_t(args[0].bits);
        const auto& type = arena.typeInfo(reference);
        LinkedClass* callerClass = kind == InvokeKind::Super ? linked(unit.type(unit.file.method(caller.index).owner)) : nullptr;
        if (const auto* known = site.find(type, kind, callerClass)) return run(*known, args, budget);
        auto* actual = linked(type);
        if (!actual) return callBoundary(owner, key, false, false, args);
        auto& receiver = *actual;
        if (!site.declared) {
            if (arena.assignable(receiver.name, owner)) {
                if (kind == InvokeKind::Virtual || kind == InvokeKind::Interface) {
                    const auto method = receiver.vtable.find(key);
                    if (method != receiver.vtable.end()) {
                        site.remember(type, kind, nullptr, &method->second);
                        return run(method->second, args, budget);
                    }
                }
                if (owner == u"Ljava/lang/Thread;" && key.second == u"()V" &&
                    (key.first == u"<init>" || key.first == u"start" || key.first == u"join"))
                    return threadMethod(receiver, key, reference);
            }
            return callBoundary(owner, key, false, false, args);
        }
        auto& declared = *site.declared;
        if (!arena.assignable(receiver.name, declared.name)) throw JavaException{u"Ljava/lang/IncompatibleClassChangeError;", 0, receiver.name + u" isn't a " + declared.name};
        const BoundMethod* resolved = nullptr;
        switch (kind) {
            case InvokeKind::Direct: {
                const auto it = declared.local.find(key);
                if (it != declared.local.end()) resolved = &it->second;
                break;
            }
            case InvokeKind::Super: {
                if (!callerClass) throw JavaException{u"Ljava/lang/NoClassDefFoundError;"};
                auto* parent = callerClass->super;
                if (parent) {
                    const auto it = parent->vtable.find(key);
                    if (it != parent->vtable.end()) resolved = &it->second;
                }
                if (!resolved) {
                    if (auto value = invokeExternalAncestor(parent ? *parent : *callerClass, receiver, key, reference, args, false))
                        return *value;
                }
                break;
            }
            case InvokeKind::Virtual: case InvokeKind::Interface: {
                const auto it = receiver.vtable.find(key);
                if (it != receiver.vtable.end()) resolved = &it->second;
                else if (auto value = invokeExternalAncestor(receiver, receiver, key, reference, args, true))
                    return *value;
                break;
            }
            case InvokeKind::Static: break;
        }
        if (!resolved && declared.platform && host.call && kind != InvokeKind::Direct)
            if (auto value = host.call(declared.name, key.first, key.second, false, false, args)) return *value;
        if (!resolved && host.missing && kind != InvokeKind::Direct)
            if (auto value = host.missing(platformAncestor(receiver), key.first, key.second, false, args)) return *value;
        if (!resolved) noMethod(receiver.name, key);
        if (resolved->method.flags & 8) throw JavaException{u"Ljava/lang/IncompatibleClassChangeError;"};
        site.remember(type, kind, callerClass, resolved);
        return run(*resolved, args, budget);
    }

    [[noreturn]] void noMethod(std::u16string_view type, const Symbol& key) {
        if (host.unresolved) host.unresolved(type, key.first, key.second);
        throw JavaException{u"Ljava/lang/NoSuchMethodError;", 0, std::u16string(type) + u"." + key.first + key.second};
    }

    const BoundMethod& staticMethod(LinkedClass* cls, const Symbol& key) {
        const auto* method = localMethod(cls, key);
        if (!method) noMethod(cls->name, key);
        if (!(method->method.flags & 8)) throw JavaException{u"Ljava/lang/IncompatibleClassChangeError;"};
        return *method;
    }

    Value callStatic(std::u16string_view owner, const Symbol& key, std::span<const Value> args, Budget& budget) {
        auto* cls = link(owner);
        if (!cls) return callBoundary(owner, key, true, false, args);
        const auto& method = staticMethod(cls, key);
        initialize(*method.owner, budget);
        return run(method, args, budget);
    }

    // The field with this number, if the object has it; and how many fields the object has.
    std::pair<const BoundField*, uint32_t> fieldAt(uint32_t object, int64_t at);
};

Machine::Machine(std::shared_ptr<ClassPath> classPath, Scheduler scheduler, Host host)
    : state_(std::make_shared<State>(std::move(classPath), std::move(scheduler), std::move(host))) {}
Machine::~Machine() = default;
Heap& Machine::heap() { return state_->arena; }

namespace {
constexpr int64_t kFirstField = 0x10000000, kFirstElement = 16;
}

std::optional<int64_t> Machine::fieldNumber(std::u16string_view type, std::u16string_view name) {
    auto* cls = state_->link(type);
    if (!cls) return std::nullopt;
    for (const auto& [symbol, field] : cls->fields) {
        if (symbol.first != name || field.isStatic) continue;
        std::lock_guard data(state_->dataMutex);
        auto& all = state_->numbered;
        const auto known = std::find(all.begin(), all.end(), &field);
        const auto place = known - all.begin();
        if (known == all.end()) all.push_back(&field);
        return kFirstField + 8 * place;
    }
    return std::nullopt;
}

int32_t Machine::elementSize(std::u16string_view arrayType) {
    if (arrayType.size() < 2 || arrayType[0] != u'[') return 0;
    switch (arrayType[1]) {
        case u'Z': case u'B': return 1;
        case u'C': case u'S': return 2;
        case u'J': case u'D': return 8;
        default: return 4;
    }
}

std::pair<const BoundField*, uint32_t> Machine::State::fieldAt(uint32_t object, int64_t at) {
    const BoundField* field = nullptr;
    {
        std::lock_guard data(dataMutex);
        const size_t place = size_t(at - kFirstField) / 8;
        if (at >= kFirstField && place < numbered.size()) field = numbered[place];
    }
    if (!field || !arena.instance(object, field->owner->name)) return {};
    return {field, linked(arena.typeInfo(object))->slots};
}

std::optional<Value> Machine::valueAt(uint32_t object, int64_t at) {
    State& s = *state_;
    if (const int32_t size = s.arena.typeInfo(object).width) return s.arena.element(object, int32_t((at - kFirstElement) / size));
    const auto [field, _] = s.fieldAt(object, at);
    if (!field) return std::nullopt;
    return Value{kindOf(field->type), s.arena.field(object, field->place)};
}

bool Machine::setValueAt(uint32_t object, int64_t at, Value value) {
    State& s = *state_;
    if (const int32_t size = s.arena.typeInfo(object).width) {
        s.arena.setElement(object, int32_t((at - kFirstElement) / size), value);
        return true;
    }
    const auto [field, count] = s.fieldAt(object, at);
    if (!field) return false;
    s.arena.setField(object, field->place, count, narrowed(field->type, value).bits);
    return true;
}

std::optional<bool> Machine::swapValueAt(uint32_t object, int64_t at, Value expected, Value next) {
    State& s = *state_;
    if (const int32_t size = s.arena.typeInfo(object).width)
        return s.arena.swapElement(object, int32_t((at - kFirstElement) / size), expected, next);
    const auto [field, count] = s.fieldAt(object, at);
    if (!field) return std::nullopt;
    return s.arena.swapField(object, field->place, count, expected.bits, narrowed(field->type, next).bits);
}

namespace {
bool isNumberType(const std::u16string& type) { return type.size() == 1 && std::u16string_view(u"BCSIJFD").find(type[0]) != std::u16string_view::npos; }
std::u16string digits(uint32_t v) {
    const std::string s = std::to_string(v);
    return {s.begin(), s.end()};
}
}

// A field is named like "Lgame/Player;.coins:I", what is in an array like "[12]". A class may have two of the same name that
// differ in their type: that is what the end is for.
void Machine::numbers(const NumberVisit& visit) {
    State& s = *state_;
    const auto seen = [&visit](uint32_t object, const std::u16string& name, const BoundField& field, uint64_t was) {
        Value value{kindOf(field.type), was};
        visit(object, name, field.type, value);
        return value.bits;
    };
    {
        std::lock_guard linking(s.linkMutex);
        struct Named { std::u16string name; const BoundField* field; };
        std::map<const LinkedClass*, std::vector<Named>> own;   // what objects of a class have from that class itself
        for (auto& [className, cls] : s.classes) for (auto& [symbol, field] : cls->fields) {
            if (cls->platform || !isNumberType(symbol.second)) continue;   // a lock's state is not the game's number
            auto name = className + u"." + symbol.first + u":" + symbol.second;
            if (!field.isStatic) { own[cls.get()].push_back({std::move(name), &field}); continue; }
            const uint64_t was = field.bits.load();
            if (const uint64_t now = seen(0, name, field, was); now != was) field.bits.store(now);
        }
        s.arena.eachWithFields([&](uint32_t object, const Arena::Type& type, uint32_t count) {
            for (const LinkedClass* cls = s.linked(type); cls; cls = cls->super) {
                const auto names = own.find(cls);
                if (names == own.end()) continue;
                for (const auto& [name, field] : names->second) {
                    const uint64_t was = s.arena.field(object, field->place);
                    if (const uint64_t now = seen(object, name, *field, was); now != was) s.arena.setField(object, field->place, count, now);
                }
            }
        });
    }
    s.arena.eachNumber([&](uint32_t array, char16_t type, uint32_t index, Value& value) {
        if (isNumberType({type})) visit(array, u"[" + digits(index) + u"]", type, value);
    });
}
void Machine::number(uint32_t object, const std::u16string& name, const NumberVisit& visit) {
    State& s = *state_;
    if (name.starts_with(u"[")) {
        uint32_t index = 0;
        for (const char16_t c : name) if (c >= u'0' && c <= u'9') index = index * 10 + (c - u'0');
        s.arena.number(object, index, [&](uint32_t, char16_t type, uint32_t, Value& value) { visit(object, name, type, value); });
        return;
    }
    const size_t dot = name.rfind(u'.');
    std::lock_guard linking(s.linkMutex);
    const auto cls = dot == name.npos ? s.classes.end() : s.classes.find(std::u16string_view(name).substr(0, dot));
    if (cls == s.classes.end()) return;
    for (auto& [symbol, field] : cls->second->fields) {
        if (symbol.first + u":" + symbol.second != std::u16string_view(name).substr(dot + 1) || !isNumberType(symbol.second) || field.isStatic != !object) continue;
        if (object && !s.arena.instance(object, cls->second->name)) return;
        const uint64_t was = field.isStatic ? field.bits.load() : s.arena.field(object, field.place);
        Value value{kindOf(field.type), was};
        visit(object, name, field.type, value);
        if (value.bits == was) return;
        if (field.isStatic) field.bits.store(value.bits);
        else s.arena.setField(object, field.place, s.linked(s.arena.typeInfo(object))->slots, value.bits);
        return;
    }
}

uint32_t Machine::clone(uint32_t object) {
    auto& arena = state_->arena;
    const auto& type = arena.typeInfo(object);
    if (type.item) {
        const auto length = int32_t(arena.length(object));
        const auto made = arena.array(type, length);
        for (int32_t i = 0; i < length; ++i) arena.setElement(made, i, arena.element(object, i));
        return made;
    }
    if (!arena.instance(object, arena.type(u"Ljava/lang/Cloneable;").name)) throw JavaException{u"Ljava/lang/CloneNotSupportedException;"};
    const auto made = arena.object(type);
    if (const auto* cls = state_->linked(type))
        for (uint32_t i = 0; i < cls->slots; ++i)
            if (const auto bits = arena.field(object, i)) arena.setField(made, i, cls->slots, bits);
    return made;
}

bool Machine::hasConstructor(std::u16string_view type) {
    const auto* cls = state_->link(type);
    return cls && cls->platform && !(cls->flags & (0x200 | 0x400)) && cls->local.contains({u"<init>", u"()V"});
}

bool Machine::hasMethod(std::u16string_view type, std::u16string_view name,
                        std::u16string_view signature, bool isStatic) {
    const auto* method = localMethod(state_->link(type), {std::u16string(name), std::u16string(signature)});
    return method && bool(method->method.flags & 8) == isStatic;
}

Execution Machine::callInstance(std::u16string_view type, std::u16string_view name,
                                std::u16string_view signature, std::span<const Value> args, bool nonvirtual) {
    Budget budget{.endless = true};
    try {
        if (args.empty() || !args[0].bits) throw JavaException{u"Ljava/lang/NullPointerException;"};
        auto& cls = state_->requireClass(nonvirtual ? type : state_->arena.typeOf(uint32_t(args[0].bits)));
        const Symbol key{std::u16string(name), std::u16string(signature)};
        const BoundMethod* method = nullptr;
        if (nonvirtual) method = localMethod(&cls, key);
        else if (const auto it = cls.vtable.find(key); it != cls.vtable.end()) method = &it->second;
        else method = localMethod(&cls, key);
        if (!method || (method->method.flags & 8)) throw JavaException{u"Ljava/lang/NoSuchMethodError;", 0, cls.name + u"." + key.first + key.second};
        if (name == u"<init>") state_->initialize(*method->owner, budget);
        return state_->run(*method, args, budget);
    } catch (const JavaException& exception) { return exception; }
}

Execution Machine::callStatic(std::u16string_view type, std::u16string_view name,
                              std::u16string_view signature, std::span<const Value> args,
                              uint64_t instructionLimit) {
    Budget budget{.remaining = instructionLimit ? instructionLimit : Budget::kRound, .endless = instructionLimit == 0};
    try { return state_->callStatic(type, {std::u16string(name), std::u16string(signature)}, args, budget); }
    catch (const JavaException& exception) { return exception; }
}

uint32_t Machine::classMirror(std::u16string_view type) {
    std::lock_guard lock(state_->dataMutex);
    const std::u16string key(type);
    auto& mirror = state_->mirrors[key];
    if (!mirror) {
        mirror = state_->arena.object(u"Ljava/lang/Class;");
        state_->mirrorTypes[mirror] = key;
    }
    return mirror;
}

std::optional<std::u16string> Machine::classMirrorType(uint32_t reference) const {
    std::lock_guard lock(state_->dataMutex);
    if (const auto it = state_->mirrorTypes.find(reference); it != state_->mirrorTypes.end()) return it->second;
    return std::nullopt;
}

Machine::ClassInfo Machine::classInfo(std::u16string_view type) {
    if (auto* cls = state_->link(type)) {
        std::vector<std::u16string> ifaces;
        for (const auto* i : cls->interfaces) ifaces.push_back(i->name);
        for (const auto& i : cls->externalInterfaces) ifaces.push_back(i);
        return {cls->name, cls->superName, cls->flags, true, cls->genericSignature, std::move(ifaces)};
    }
    return {std::u16string(type), type == u"Ljava/lang/Object;" ? std::u16string{} : std::u16string(u"Ljava/lang/Object;"), 0x1, false, {}, {}};
}

bool Machine::annotated(std::u16string_view type, std::u16string_view with) {
    const auto* kind = state_->link(with);
    const bool inherited = kind && kind->file->annotated(kind->file->classAnnotations(kind->annotations), u"Ljava/lang/annotation/Inherited;");
    for (const auto* cls = state_->link(type); cls; cls = cls->superName.empty() ? nullptr : state_->link(cls->superName)) {
        if (cls->file->annotated(cls->file->classAnnotations(cls->annotations), with)) return true;
        if (!inherited) break;
    }
    return false;
}

bool Machine::annotated(std::u16string_view type, std::u16string_view name, std::u16string_view signature, std::u16string_view with) {
    const auto* cls = state_->link(type);
    if (!cls) return false;
    const Symbol key{std::u16string(name), std::u16string(signature)};
    uint32_t set = 0;
    if (signature.starts_with(u'(')) {
        if (const auto it = cls->local.find(key); it != cls->local.end()) set = cls->file->memberAnnotations(cls->annotations, true, it->second.method.index);
    } else if (const auto it = cls->fields.find(key); it != cls->fields.end()) {
        set = cls->file->memberAnnotations(cls->annotations, false, it->second.index);
    }
    return cls->file->annotated(set, with);
}

std::u16string Machine::genericSignature(std::u16string_view type, std::u16string_view name, std::u16string_view signature) {
    auto* cls = state_->link(type);
    if (!cls) return {};
    const Symbol key{std::u16string(name), std::u16string(signature)};
    const bool method = signature.starts_with(u'(');
    if (method) {
        const auto it = cls->local.find(key);
        return it == cls->local.end() ? std::u16string() : cls->file->memberSignature(cls->annotations, true, it->second.method.index);
    }
    const auto it = cls->fields.find(key);
    return it == cls->fields.end() ? std::u16string() : cls->file->memberSignature(cls->annotations, false, it->second.index);
}

std::vector<Machine::FieldInfo> Machine::declaredFields(std::u16string_view type) {
    std::vector<FieldInfo> out;
    if (auto* cls = state_->link(type)) {
        for (const auto& [sym, bf] : cls->fields) {
            out.push_back({sym.first, sym.second, bf.flags});
        }
    }
    return out;
}

std::vector<Machine::FieldInfo> Machine::declaredMethods(std::u16string_view type) {
    std::vector<FieldInfo> out;
    if (auto* cls = state_->link(type))
        for (const auto& [symbol, method] : cls->local) out.push_back({symbol.first, symbol.second, method.method.flags});
    return out;
}

bool Machine::isAssignable(std::u16string_view from, std::u16string_view to) {
    return state_->arena.assignable(from, to);
}

Execution Machine::send(std::u16string_view owner, std::u16string_view name, std::u16string_view signature, std::span<const Value> args) {
    const auto type = state_->arena.typeOf(uint32_t(args.front().bits));
    if (hasMethod(type, name, signature, false)) return callInstance(type, name, signature, args, false);
    try {
        return state_->callBoundary(owner, {std::u16string(name), std::u16string(signature)}, false, false, args);
    } catch (const JavaException& exception) { return exception; }
}

Execution Machine::make(std::u16string_view type, std::u16string_view from) {
    Budget budget{.endless = true};
    try {
        const Value made{ValueKind::Reference, state_->newInstance(state_->arena.type(type), budget)};
        if (hasMethod(from, u"<init>", u"()V", false))
            if (const auto ran = callInstance(from, u"<init>", u"()V", {&made, 1}, true); std::holds_alternative<JavaException>(ran)) return ran;
        return made;
    } catch (const JavaException& exception) { return exception; }
}

Execution Machine::instantiate(std::u16string_view type, std::u16string_view ctorSig,
                               std::span<const Value> ctorArgs) {
    Budget budget{.endless = true};
    try {
        const uint32_t obj = state_->newInstance(state_->arena.type(type), budget);
        auto* cls = state_->link(type);
        if (!cls) throw JavaException{u"Ljava/lang/NoClassDefFoundError;", 0, plainName(type)};
        const Symbol key{u"<init>", std::u16string(ctorSig)};
        const auto it = cls->local.find(key);
        if (it == cls->local.end()) throw JavaException{u"Ljava/lang/NoSuchMethodError;", 0, cls->name + u".<init>" + key.second};
        std::vector<Value> args;
        args.reserve(1 + ctorArgs.size());
        args.push_back({ValueKind::Reference, obj});
        args.insert(args.end(), ctorArgs.begin(), ctorArgs.end());
        state_->run(it->second, args, budget);
        return Value{ValueKind::Reference, obj};
    } catch (const JavaException& exception) { return exception; }
}

Execution Machine::readField(std::u16string_view type, std::u16string_view name, uint32_t receiver) {
    Budget budget{.endless = true};
    try {
        auto* cls = state_->link(type);
        if (!cls) throw JavaException{u"Ljava/lang/NoClassDefFoundError;", 0, plainName(type)};
        for (auto* cur = cls; cur; cur = cur->super) {
            for (const auto& [sym, bf] : cur->fields) {
                if (sym.first != name) continue;
                if (bf.isStatic) {
                    state_->initialize(*cur, budget);
                    return bf.value();
                }
                if (!receiver) throw JavaException{u"Ljava/lang/NullPointerException;"};
                if (!state_->arena.instance(receiver, cur->name)) throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
                return Value{kindOf(bf.type), state_->arena.field(receiver, bf.place)};
            }
        }
        throw JavaException{u"Ljava/lang/NoSuchFieldError;"};
    } catch (const JavaException& exception) { return exception; }
}

Execution Machine::writeField(std::u16string_view type, std::u16string_view name, uint32_t receiver, Value value) {
    Budget budget{.endless = true};
    try {
        auto* cls = state_->link(type);
        if (!cls) throw JavaException{u"Ljava/lang/NoClassDefFoundError;", 0, plainName(type)};
        for (auto* cur = cls; cur; cur = cur->super) {
            for (auto& [sym, bf] : cur->fields) {
                if (sym.first != name) continue;
                value.kind = kindOf(bf.type);
                value = narrowed(bf.type, value);
                if (bf.isStatic) {
                    state_->initialize(*cur, budget);
                    bf.bits.store(value.bits);
                    return Value{ValueKind::Void};
                }
                if (!receiver) throw JavaException{u"Ljava/lang/NullPointerException;"};
                auto& arena = state_->arena;
                if (!arena.instance(receiver, cur->name)) throw JavaException{u"Ljava/lang/IllegalArgumentException;"};
                arena.setField(receiver, bf.place, state_->linked(arena.typeInfo(receiver))->slots, value.bits);
                return Value{ValueKind::Void};
            }
        }
        throw JavaException{u"Ljava/lang/NoSuchFieldError;"};
    } catch (const JavaException& exception) { return exception; }
}

} // namespace Hydrogen::Runtime::Android::Dex
