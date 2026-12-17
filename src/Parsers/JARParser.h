#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace Parsers {
    struct JAREntry {
        std::string Source;
        std::string PathOrString;
        std::string Timestamp;
        std::string YaraHits;
        uint64_t    TimeRaw = 0;
        bool        IsSuspicious = false;
    };

    class JARParser {
    public:
        static std::vector<JAREntry> Parse(std::string& outStatus);
    };
}
