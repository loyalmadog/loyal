#pragma once
#include <string>
#include <vector>

namespace Parsers {
    struct InjGenEntry {
        unsigned long Pid = 0;
        std::string   ProcessName;
        std::string   DetectionType;
        std::string   Detail;
        std::string   Severity;
    };

    class InjGenParser {
    public:
        static std::vector<InjGenEntry> Scan(std::string& outStatus);
    };
}
