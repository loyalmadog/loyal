#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace Parsers {
    struct PFTraceEntry {
        std::string SourcePF;
        std::string LastRunTime;
        uint64_t    Timestamp = 0;
        std::string ReferencedPath;
        bool        IsSuspicious = false;
        bool        ExistsOnDisk = false;
        bool        IsSigned     = false;
    };

    class PFTraceParser {
    public:
        static std::vector<PFTraceEntry> Parse(std::string& outStatus);
    };
}
