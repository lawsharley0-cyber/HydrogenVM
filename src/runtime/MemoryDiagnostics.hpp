// Read-only memory diagnostics. No guest calls, cache eviction or GPU queries.
#pragma once
#include <cstdint>
#include <optional>
#include <string>

namespace Hydrogen::Runtime {
class Process;
struct HostMemoryStats {
    std::optional<uint64_t> residentBytes, physicalFootprintBytes, availableBytes, lifetimePeakResidentBytes;
};
HostMemoryStats hostMemoryStats();
std::string memoryNote();   // "812 MB in use, 2100 MB left", for a line in the log
std::string memorySnapshotJson(Process& process, const char* event);
} // namespace Hydrogen::Runtime
