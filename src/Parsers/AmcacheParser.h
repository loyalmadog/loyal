#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace Parsers {
    struct AmcacheEntry {
        std::string Path;
        std::string Name;
        std::string Publisher;
        std::string Sha1OrInfo;
        std::string Source;
        std::string LastModified;
        std::string YaraHits;
        uint64_t    Timestamp    = 0;
        bool        ExistsOnDisk = false;
        bool        IsSigned     = false;
    };

    class AmcacheParser {
    public:
        static std::vector<AmcacheEntry> Parse(std::string& outStatus);
    };
}
