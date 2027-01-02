// The native half of android.database: SQLite under SQLiteDatabase, its statements and CursorWindow.
#pragma once
#include "runtime/android/dex/Machine.hpp"

namespace Hydrogen::Runtime::Android::Dex {

class Databases {
public:
    // `files`: the name of SQLite's way to files that stays inside the game's own folders.
    explicit Databases(std::function<std::string()> files);
    ~Databases();
    std::optional<Value> invoke(Machine& machine, std::u16string_view owner, std::u16string_view name, std::u16string_view signature,
                                bool isStatic, std::span<const Value> args);
    struct State;
private:
    std::unique_ptr<State> state_;
};

} // namespace Hydrogen::Runtime::Android::Dex
