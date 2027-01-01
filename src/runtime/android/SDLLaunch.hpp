#pragma once
#include <map>
#include <string>

namespace Hydrogen::Runtime {
class Process;
namespace Android {
std::map<std::string, std::string> prepareSDLLaunch(Process& p, const std::string& library, const std::string& entry, const std::string& libDir);
}
}
