// See Database.hpp. What each method answers and throws is what Android 4.0.4's own half does
// (android_database_SQLiteDatabase.cpp, _SQLiteProgram.cpp, _SQLiteQuery.cpp, _SQLiteStatement.cpp, _CursorWindow.cpp).
#include "runtime/android/dex/Database.hpp"
#include "runtime/android/dex/JavaText.hpp"
#include "runtime/foundation/UnicodeNormalize.hpp"

#include <bit>
#include <chrono>
#include <map>
#include <mutex>
#include <sqlite3.h>
#include <thread>

namespace Hydrogen::Runtime::Android::Dex {
namespace {
using JavaText::fromUtf8;
constexpr const char16_t *kDatabase = u"Landroid/database/sqlite/SQLiteDatabase;", *kProgram = u"Landroid/database/sqlite/SQLiteProgram;",
                         *kCompiled = u"Landroid/database/sqlite/SQLiteCompiledSql;", *kBuffer = u"Landroid/database/CharArrayBuffer;",
                         *kState = u"Ljava/lang/IllegalStateException;";

[[noreturn]] void raise(std::u16string type, const std::string& why = {}) { throw JavaException{std::move(type), 0, fromUtf8(why)}; }
[[noreturn]] void sqlError(int code, const std::string& said, const std::string& more = {}) {
    static const std::map<int, const char16_t*> names = {
        {SQLITE_IOERR, u"SQLiteDiskIOException"}, {SQLITE_CORRUPT, u"SQLiteDatabaseCorruptException"}, {SQLITE_NOTADB, u"SQLiteDatabaseCorruptException"},
        {SQLITE_CONSTRAINT, u"SQLiteConstraintException"}, {SQLITE_ABORT, u"SQLiteAbortException"}, {SQLITE_DONE, u"SQLiteDoneException"},
        {SQLITE_FULL, u"SQLiteFullException"}, {SQLITE_MISUSE, u"SQLiteMisuseException"}, {SQLITE_PERM, u"SQLiteAccessPermException"},
        {SQLITE_BUSY, u"SQLiteDatabaseLockedException"}, {SQLITE_LOCKED, u"SQLiteTableLockedException"}, {SQLITE_READONLY, u"SQLiteReadOnlyDatabaseException"},
        {SQLITE_CANTOPEN, u"SQLiteCantOpenDatabaseException"}, {SQLITE_TOOBIG, u"SQLiteBlobTooBigException"},
        {SQLITE_RANGE, u"SQLiteBindOrColumnIndexOutOfRangeException"}, {SQLITE_NOMEM, u"SQLiteOutOfMemoryException"}, {SQLITE_MISMATCH, u"SQLiteDatatypeMismatchException"}};
    const auto at = names.find(code & 255);
    raise(u"Landroid/database/sqlite/" + std::u16string(at == names.end() ? u"SQLiteException" : at->second) + u";",
          said + " (code " + std::to_string(code) + ")" + more);
}

// Android's own orders of texts: LOCALIZED and UNICODE. Accents and capitals count only when all else is the same.
std::u16string plainly(const std::u16string& text) {
    std::u16string out;
    for (const char16_t c : Foundation::unicodeNormalize(text, Foundation::NormalizationForm::D))
        if (c < 0x300 || c > 0x36F) out.push_back(c < 0x80 ? char16_t(c >= 'A' && c <= 'Z' ? c + 32 : c) : char16_t(JavaText::lower(c)));
    return out;
}
int inOrder(void*, int aBytes, const void* a, int bBytes, const void* b) {
    const std::u16string one(static_cast<const char16_t*>(a), size_t(aBytes) / 2), two(static_cast<const char16_t*>(b), size_t(bBytes) / 2);
    const int plain = plainly(one).compare(plainly(two));
    return plain ? plain : one == two ? 0 : Foundation::unicodeNormalize(one, Foundation::NormalizationForm::D).compare(Foundation::unicodeNormalize(two, Foundation::NormalizationForm::D));
}

struct Cell {
    int type = 0;   // Cursor.FIELD_TYPE_*: 0 nothing, 1 whole number, 2 number, 3 text, 4 bytes
    int64_t whole = 0;
    double number = 0;
    std::string bytes;
};
struct Window {   // an android.database.CursorWindow: the rows that a cursor has at hand
    std::string name;
    size_t most, used = 0;
    int columns = 0;
    std::vector<std::vector<Cell>> rows;
    bool fits(size_t more) const { return used + more <= most; }
    bool addRow() {
        const size_t size = 8 + size_t(columns) * 16;
        if (!fits(size)) return false;
        used += size;
        rows.emplace_back(size_t(columns));
        return true;
    }
    void dropRow() {
        for (const auto& cell : rows.back()) used -= cell.bytes.size();
        used -= 8 + size_t(columns) * 16;
        rows.pop_back();
    }
    bool put(int row, int column, Cell cell) {
        if (row < 0 || size_t(row) >= rows.size() || column < 0 || column >= columns) return false;
        auto& to = rows[size_t(row)][size_t(column)];
        if (!fits(cell.bytes.size() - to.bytes.size()) && cell.bytes.size() > to.bytes.size()) return false;
        used += cell.bytes.size() - to.bytes.size();
        to = std::move(cell);
        return true;
    }
};
} // namespace

struct Databases::State {
    std::function<std::string()> files;
    std::mutex mutex;
    std::map<int32_t, sqlite3*> open;
    std::map<int32_t, sqlite3_stmt*> statements;
    std::map<int32_t, std::shared_ptr<Window>> windows;
    int32_t next = 1;

    struct Call {
        State& s;
        Machine& m;
        uint32_t self;
        std::span<const Value> a;
        int32_t i(size_t n) const { return int32_t(uint32_t(a[n].bits)); }
        int64_t j(size_t n) const { return int64_t(a[n].bits); }
        double d(size_t n) const { return std::bit_cast<double>(a[n].bits); }
        uint32_t ref(size_t n) const { return uint32_t(a[n].bits); }
        std::u16string text(size_t n) const { if (!ref(n)) raise(u"Ljava/lang/NullPointerException;"); return m.heap().string(ref(n)); }
        uint64_t read(const char16_t* type, const char16_t* name) const {
            const auto at = m.fieldNumber(type, name);
            const auto v = at ? m.valueAt(self, *at) : std::nullopt;
            return v ? v->bits : 0;
        }
        void write(const char16_t* type, const char16_t* name, uint32_t object, Value v) const { if (const auto at = m.fieldNumber(type, name)) m.setValueAt(object, *at, v); }
        template <typename T> static T found(const std::map<int32_t, T>& in, int32_t number, const char* what) {
            const auto at = in.find(number);
            if (at == in.end()) raise(kState, what);
            return at->second;
        }
        sqlite3* database(int32_t number) const { std::lock_guard lock(s.mutex); return found(s.open, number, "database not open"); }
        sqlite3* database() const { return database(int32_t(uint32_t(read(kDatabase, u"mNativeHandle")))); }
        sqlite3_stmt* statement(int32_t number) const { std::lock_guard lock(s.mutex); return found(s.statements, number, "the statement is finalized"); }
        sqlite3_stmt* statement() const { return statement(int32_t(uint32_t(read(kProgram, u"nStatement")))); }
        std::shared_ptr<Window> window(size_t n = 0) const { std::lock_guard lock(s.mutex); return found(s.windows, i(n), "the CursorWindow is closed"); }
        const Cell& cell() const {
            const auto w = window();
            if (i(1) < 0 || size_t(i(1)) >= w->rows.size() || i(2) < 0 || i(2) >= w->columns)
                raise(kState, "Couldn't read row " + std::to_string(i(1)) + ", col " + std::to_string(i(2)) +
                                  " from CursorWindow.  Make sure the Cursor is initialized correctly before accessing data from it.");
            return w->rows[size_t(i(1))][size_t(i(2))];
        }
        Value bytes(const std::string& of) const {
            const uint32_t made = m.heap().array(u"[B", int32_t(of.size()));
            for (size_t n = 0; n < of.size(); ++n) m.heap().setElement(made, int32_t(n), {ValueKind::Word, uint32_t(int32_t(int8_t(of[n])))});
            return object(made);
        }
        std::string bytesOf(uint32_t array) const {
            std::string out(size_t(m.heap().length(array)), 0);
            for (size_t n = 0; n < out.size(); ++n) out[n] = char(m.heap().element(array, int32_t(n)).bits);
            return out;
        }
    };
    using Work = std::function<Value(Call&)>;
    std::map<std::u16string, std::map<std::u16string, Work, std::less<>>, std::less<>> natives;

    static constexpr Value nothing{ValueKind::Void};
    static Value word(int64_t v) { return {ValueKind::Word, uint32_t(int32_t(v))}; }
    static Value wide(int64_t v) { return {ValueKind::Wide, uint64_t(v)}; }
    static Value object(uint32_t v) { return {ValueKind::Reference, v}; }

    [[noreturn]] static void failed(sqlite3* db, int code, const std::string& more = {}) { const std::string said = sqlite3_errmsg(db); sqlError(code, said, more); }
    static void check(sqlite3* db, int code, const std::string& more = {}) { if (code != SQLITE_OK) failed(db, code, more); }

    int32_t compile(Call& c, int32_t database) {
        sqlite3* db = c.database(database);
        const auto sql = c.text(0);
        sqlite3_stmt* made = nullptr;
        check(db, sqlite3_prepare16_v2(db, sql.data(), int(sql.size() * 2), &made, nullptr), ": , while compiling: " + JavaText::toUtf8(sql));
        std::lock_guard lock(mutex);
        statements[next] = made;   // none for an empty text, as in Android
        return next++;
    }
    void finish(int32_t number) {
        std::lock_guard lock(mutex);
        const auto at = statements.find(number);
        if (at == statements.end()) return;
        sqlite3_finalize(at->second);
        statements.erase(at);
    }
    // One step; what stays at the statement is its first row, until `done` is over.
    static int step(sqlite3_stmt* statement) { return statement ? sqlite3_step(statement) : SQLITE_DONE; }
    struct Reset { sqlite3_stmt* statement; ~Reset() { sqlite3_reset(statement); } };
    static int run(Call& c) {   // a change; how many rows it was for
        sqlite3_stmt* statement = c.statement();
        sqlite3* db = c.database(int32_t(uint32_t(c.read(kProgram, u"nHandle"))));
        const Reset done{statement};
        const int code = step(statement);
        if (code == SQLITE_ROW) raise(u"Landroid/database/sqlite/SQLiteException;", "Queries can be performed using SQLiteDatabase query or rawQuery methods only.");
        if (code != SQLITE_DONE) failed(db, code);
        return sqlite3_changes(db);
    }
    template <typename F> static Value first(Call& c, F&& of) {   // the first column of the first row
        sqlite3_stmt* statement = c.statement();
        sqlite3* db = c.database(int32_t(uint32_t(c.read(kProgram, u"nHandle"))));
        const Reset done{statement};
        const int code = step(statement);
        if (code == SQLITE_DONE) sqlError(SQLITE_DONE, sqlite3_errmsg(db));
        if (code != SQLITE_ROW) failed(db, code);
        return of(statement);
    }

    void databases() {
        auto& on = natives[kDatabase];
        on[u"dbopen"] = [this](Call& c) {
            const std::string path = JavaText::toUtf8(c.text(0));
            const int flags = c.i(1) & 0x10000000 ? SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE : c.i(1) & 1 ? SQLITE_OPEN_READONLY : SQLITE_OPEN_READWRITE;
            sqlite3* db = nullptr;
            const int code = sqlite3_open_v2(path.c_str(), &db, flags | SQLITE_OPEN_FULLMUTEX, files().c_str());
            if (code != SQLITE_OK) {
                const std::string said = db ? sqlite3_errmsg(db) : "out of memory";
                sqlite3_close(db);
                sqlError(code, said, ": Could not open database");
            }
            sqlite3_busy_timeout(db, 1000);
            sqlite3_create_collation(db, "UNICODE", SQLITE_UTF16, nullptr, inOrder);
            std::lock_guard lock(mutex);
            c.write(kDatabase, u"mNativeHandle", c.self, word(next));
            open[next++] = db;
            return nothing;
        };
        on[u"dbclose"] = [this](Call& c) {
            const auto number = int32_t(uint32_t(c.read(kDatabase, u"mNativeHandle")));
            if (!number) return nothing;
            sqlite3* db = c.database(number);
            check(db, sqlite3_close(db));
            std::lock_guard lock(mutex);
            open.erase(number);
            c.write(kDatabase, u"mNativeHandle", c.self, word(0));
            return nothing;
        };
        on[u"native_setLocale"] = [](Call& c) {
            sqlite3* db = c.database();
            const std::string locale = JavaText::toUtf8(c.text(0));
            const int flags = c.i(1);
            check(db, sqlite3_create_collation(db, "LOCALIZED", SQLITE_UTF16, nullptr, inOrder));
            if (flags & 16) return nothing;   // no localized collators
            const auto does = [&](const char* sql) { check(db, sqlite3_exec(db, sql, nullptr, nullptr, nullptr)); };
            std::string was;
            sqlite3_stmt* ask = nullptr;
            if (!(flags & 1)) does("CREATE TABLE IF NOT EXISTS android_metadata (locale TEXT)");
            if (sqlite3_prepare_v2(db, "SELECT locale FROM android_metadata LIMIT 1", -1, &ask, nullptr) == SQLITE_OK && sqlite3_step(ask) == SQLITE_ROW)
                if (const auto* text = sqlite3_column_text(ask, 0)) was = reinterpret_cast<const char*>(text);
            sqlite3_finalize(ask);
            if (was == locale || flags & 1) return nothing;
            does("BEGIN");
            sqlite3_stmt* put = nullptr;
            int code = sqlite3_exec(db, "DELETE FROM android_metadata", nullptr, nullptr, nullptr);
            if (code == SQLITE_OK) code = sqlite3_prepare_v2(db, "INSERT INTO android_metadata (locale) VALUES(?)", -1, &put, nullptr);
            if (code == SQLITE_OK) code = sqlite3_bind_text(put, 1, locale.c_str(), -1, SQLITE_TRANSIENT);
            if (code == SQLITE_OK && (code = sqlite3_step(put)) == SQLITE_DONE) code = SQLITE_OK;
            sqlite3_finalize(put);
            if (code == SQLITE_OK) code = sqlite3_exec(db, "REINDEX LOCALIZED", nullptr, nullptr, nullptr);
            if (code == SQLITE_OK) code = sqlite3_exec(db, "COMMIT", nullptr, nullptr, nullptr);
            if (code != SQLITE_OK) {
                const std::string said = sqlite3_errmsg(db);
                sqlite3_exec(db, "ROLLBACK", nullptr, nullptr, nullptr);
                sqlError(code, said);
            }
            return nothing;
        };
        on[u"native_finalize"] = [this](Call& c) { finish(c.i(0)); return nothing; };
        on[u"native_getDbLookaside"] = [](Call& c) {
            int now = 0, most = 0;
            sqlite3_db_status(c.database(), SQLITE_DBSTATUS_LOOKASIDE_USED, &now, &most, 0);
            return word(now);
        };
        on[u"native_setSqliteSoftHeapLimit"] = [](Call& c) { sqlite3_soft_heap_limit64(c.i(0)); return nothing; };
        on[u"releaseMemory"] = [](Call&) { return word(sqlite3_release_memory(8 * 1024 * 1024)); };
        natives[kCompiled][u"native_compile"] = [this](Call& c) {
            c.write(kCompiled, u"nStatement", c.self, word(compile(c, int32_t(uint32_t(c.read(kCompiled, u"nHandle"))))));
            return nothing;
        };
    }

    void programs() {
        auto& on = natives[kProgram];
        on[u"native_compile"] = [this](Call& c) { c.write(kProgram, u"nStatement", c.self, word(compile(c, int32_t(uint32_t(c.read(kProgram, u"nHandle")))))); return nothing; };
        on[u"native_finalize"] = [this](Call& c) { finish(int32_t(uint32_t(c.read(kProgram, u"nStatement")))); return nothing; };
        const auto bind = [](auto&& put) {
            return [put](Call& c) {
                sqlite3_stmt* statement = c.statement();
                check(c.database(int32_t(uint32_t(c.read(kProgram, u"nHandle")))), put(c, statement, c.i(0)), ": handle " + std::to_string(c.i(0)));
                return nothing;
            };
        };
        on[u"native_bind_null"] = bind([](Call&, sqlite3_stmt* s, int n) { return sqlite3_bind_null(s, n); });
        on[u"native_bind_long"] = bind([](Call& c, sqlite3_stmt* s, int n) { return sqlite3_bind_int64(s, n, c.j(1)); });
        on[u"native_bind_double"] = bind([](Call& c, sqlite3_stmt* s, int n) { return sqlite3_bind_double(s, n, c.d(1)); });
        on[u"native_bind_string"] = bind([](Call& c, sqlite3_stmt* s, int n) { const auto text = c.text(1); return sqlite3_bind_text16(s, n, text.data(), int(text.size() * 2), SQLITE_TRANSIENT); });
        on[u"native_bind_blob"] = bind([](Call& c, sqlite3_stmt* s, int n) { const auto all = c.bytesOf(c.ref(1)); return sqlite3_bind_blob(s, n, all.data(), int(all.size()), SQLITE_TRANSIENT); });
        on[u"native_clear_bindings"] = [](Call& c) { sqlite3_clear_bindings(c.statement()); return nothing; };

        auto& does = natives[u"Landroid/database/sqlite/SQLiteStatement;"];
        does[u"native_execute"] = [](Call& c) { return word(run(c)); };
        does[u"native_executeInsert"] = [](Call& c) {
            const bool changed = run(c) > 0;
            return wide(changed ? sqlite3_last_insert_rowid(c.database(int32_t(uint32_t(c.read(kProgram, u"nHandle"))))) : -1);
        };
        does[u"native_1x1_long"] = [](Call& c) { return first(c, [](sqlite3_stmt* s) { return wide(sqlite3_column_int64(s, 0)); }); };
        does[u"native_1x1_string"] = [](Call& c) {
            return first(c, [&](sqlite3_stmt* s) {
                const auto* text = static_cast<const char16_t*>(sqlite3_column_text16(s, 0));
                return object(text ? c.m.heap().newString(std::u16string(text, size_t(sqlite3_column_bytes16(s, 0)) / 2)) : 0);
            });
        };
        does[u"native_executeSql"] = [](Call& c) {
            sqlite3* db = c.database(int32_t(uint32_t(c.read(kProgram, u"nHandle"))));
            check(db, sqlite3_exec(db, JavaText::toUtf8(c.text(0)).c_str(), nullptr, nullptr, nullptr));
            return nothing;
        };

        auto& query = natives[u"Landroid/database/sqlite/SQLiteQuery;"];
        query[u"nativeColumnCount"] = [](Call& c) { return word(sqlite3_column_count(c.statement(c.i(0)))); };
        query[u"nativeColumnName"] = [](Call& c) {
            const auto* name = static_cast<const char16_t*>(sqlite3_column_name16(c.statement(c.i(0)), c.i(1)));
            return object(name ? c.m.heap().newString(name) : 0);
        };
        query[u"nativeFillWindow"] = [](Call& c) {
            sqlite3* db = c.database(c.i(0));
            sqlite3_stmt* statement = c.statement(c.i(1));
            const auto to = c.window(2);
            const int from = c.i(3);
            if (c.i(4) > 0) check(db, sqlite3_bind_int(statement, c.i(4), from));
            to->rows.clear(), to->used = 0;
            to->columns = sqlite3_column_count(statement);
            const Reset done{statement};
            int all = 0;
            bool full = false;
            for (int tries = 0;;) {   // to the last one: the answer is how many there are
                const int code = step(statement);
                if (code == SQLITE_DONE) break;
                if ((code == SQLITE_BUSY || code == SQLITE_LOCKED) && ++tries <= 50) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    continue;
                }
                if (code != SQLITE_ROW) failed(db, code);
                tries = 0;
                if (all++ < from || full) continue;
                if (!to->addRow()) { full = true; continue; }
                for (int n = 0; n < to->columns && !full; ++n) {
                    Cell cell;
                    switch (sqlite3_column_type(statement, n)) {
                    case SQLITE_INTEGER: cell.type = 1, cell.whole = sqlite3_column_int64(statement, n); break;
                    case SQLITE_FLOAT: cell.type = 2, cell.number = sqlite3_column_double(statement, n); break;
                    case SQLITE_TEXT: cell.type = 3; break;
                    case SQLITE_BLOB: cell.type = 4; break;
                    default: break;
                    }
                    if (cell.type > 2)
                        if (const auto* bytes = static_cast<const char*>(cell.type == 3 ? static_cast<const void*>(sqlite3_column_text(statement, n)) : sqlite3_column_blob(statement, n)))
                            cell.bytes.assign(bytes, size_t(sqlite3_column_bytes(statement, n)));
                    full = !to->put(int(to->rows.size()) - 1, n, std::move(cell));
                }
                if (full) to->dropRow();
            }
            return word(all);
        };
    }

    void cursorWindows() {
        auto& on = natives[u"Landroid/database/CursorWindow;"];
        on[u"nativeCreate"] = [this](Call& c) {
            auto made = std::make_shared<Window>();
            if (c.ref(0)) made->name = JavaText::toUtf8(c.text(0));
            made->most = size_t(std::max(c.i(1), 0));
            std::lock_guard lock(mutex);
            windows[next] = std::move(made);
            return word(next++);
        };
        on[u"nativeDispose"] = [this](Call& c) { std::lock_guard lock(mutex); windows.erase(c.i(0)); return nothing; };
        on[u"nativeGetName"] = [](Call& c) { return object(c.m.heap().newString(fromUtf8(c.window()->name))); };
        on[u"nativeClear"] = [](Call& c) { const auto w = c.window(); w->rows.clear(), w->used = 0, w->columns = 0; return nothing; };
        on[u"nativeGetNumRows"] = [](Call& c) { return word(int64_t(c.window()->rows.size())); };
        on[u"nativeSetNumColumns"] = [](Call& c) {
            const auto w = c.window();
            if ((w->columns || !w->rows.empty()) && w->columns != c.i(1)) return word(0);
            w->columns = c.i(1);
            return word(1);
        };
        on[u"nativeAllocRow"] = [](Call& c) { return word(c.window()->addRow()); };
        on[u"nativeFreeLastRow"] = [](Call& c) { if (const auto w = c.window(); !w->rows.empty()) w->dropRow(); return nothing; };
        on[u"nativeGetType"] = [](Call& c) {
            const auto w = c.window();   // asked for what isn't there, it says: nothing
            const bool there = c.i(1) >= 0 && size_t(c.i(1)) < w->rows.size() && c.i(2) >= 0 && c.i(2) < w->columns;
            return word(there ? c.cell().type : 0);
        };
        const auto wrong = [](const std::string& why) { raise(u"Landroid/database/sqlite/SQLiteException;", why); };
        on[u"nativeGetBlob"] = [wrong](Call& c) {
            const Cell& cell = c.cell();
            if (cell.type == 1) wrong("INTEGER data in nativeGetBlob ");
            if (cell.type == 2) wrong("FLOAT data in nativeGetBlob ");
            return cell.type == 0 ? object(0) : c.bytes(cell.type == 3 ? cell.bytes + '\0' : cell.bytes);
        };
        const auto text = [wrong](const Cell& cell) -> std::string {
            if (cell.type == 4) wrong("Unable to convert BLOB to string");
            if (cell.type == 1) return std::to_string(cell.whole);
            if (cell.type != 2) return cell.bytes;
            char out[40];
            std::snprintf(out, sizeof out, "%g", cell.number);
            return out;
        };
        on[u"nativeGetString"] = [text](Call& c) { const Cell& cell = c.cell(); return object(cell.type ? c.m.heap().newString(fromUtf8(text(cell))) : 0); };
        on[u"nativeCopyStringToBuffer"] = [text](Call& c) {
            const std::u16string all = fromUtf8(text(c.cell()));
            const auto place = c.m.fieldNumber(kBuffer, u"data");
            const auto had = place ? c.m.valueAt(c.ref(3), *place) : std::nullopt;
            auto array = had ? uint32_t(had->bits) : 0;
            if (!array || size_t(c.m.heap().length(array)) < all.size()) c.write(kBuffer, u"data", c.ref(3), object(array = c.m.heap().array(u"[C", int32_t(all.size()))));
            for (size_t n = 0; n < all.size(); ++n) c.m.heap().setElement(array, int32_t(n), {ValueKind::Word, all[n]});
            c.write(kBuffer, u"sizeCopied", c.ref(3), word(int64_t(all.size())));
            return nothing;
        };
        on[u"nativeGetLong"] = [wrong](Call& c) {
            const Cell& cell = c.cell();
            if (cell.type == 4) wrong("Unable to convert BLOB to long");
            return wide(cell.type == 1 ? cell.whole : cell.type == 2 ? JavaText::toLong(cell.number) : std::strtoll(cell.bytes.c_str(), nullptr, 0));
        };
        on[u"nativeGetDouble"] = [wrong](Call& c) {
            const Cell& cell = c.cell();
            if (cell.type == 4) wrong("Unable to convert BLOB to double");
            return wide(std::bit_cast<int64_t>(cell.type == 1 ? double(cell.whole) : cell.type == 2 ? cell.number : std::strtod(cell.bytes.c_str(), nullptr)));
        };
        on[u"nativePutBlob"] = [](Call& c) { return word(c.window()->put(c.i(2), c.i(3), {4, 0, 0, c.bytesOf(c.ref(1))})); };
        on[u"nativePutString"] = [](Call& c) { return word(c.window()->put(c.i(2), c.i(3), {3, 0, 0, JavaText::toUtf8(c.text(1))})); };
        on[u"nativePutLong"] = [](Call& c) { return word(c.window()->put(c.i(2), c.i(3), {1, c.j(1), 0, {}})); };
        on[u"nativePutDouble"] = [](Call& c) { return word(c.window()->put(c.i(2), c.i(3), {2, 0, c.d(1), {}})); };
        on[u"nativePutNull"] = [](Call& c) { return word(c.window()->put(c.i(1), c.i(2), {})); };
    }

    explicit State(std::function<std::string()> f) : files(std::move(f)) { databases(), programs(), cursorWindows(); }
    ~State() {   // what a program leaves open would keep the file locked
        for (auto& [number, one] : statements) sqlite3_finalize(one);
        for (auto& [number, one] : open) sqlite3_close(one);
    }
};

Databases::Databases(std::function<std::string()> files) : state_(std::make_unique<State>(std::move(files))) {}
Databases::~Databases() = default;

std::optional<Value> Databases::invoke(Machine& machine, std::u16string_view owner, std::u16string_view name, std::u16string_view, bool isStatic, std::span<const Value> args) {
    if (!owner.starts_with(u"Landroid/database/")) return std::nullopt;
    const auto type = state_->natives.find(owner);
    if (type == state_->natives.end()) return std::nullopt;
    const auto work = type->second.find(name);
    if (work == type->second.end()) return std::nullopt;
    State::Call call{*state_, machine, isStatic || args.empty() ? 0 : uint32_t(args.front().bits), isStatic ? args : args.subspan(1)};
    return work->second(call);
}

} // namespace Hydrogen::Runtime::Android::Dex
