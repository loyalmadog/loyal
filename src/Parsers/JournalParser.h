#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace Parsers {
    struct JournalEntry {
        std::string FileName;
        std::string Reason;
        std::string Timestamp;
        uint64_t    TimeRaw = 0;
        uint64_t    Usn     = 0;
        bool        IsDeletion = false;
        bool        IsRename   = false;
    };

    class JournalParser {
    public:
        static std::vector<JournalEntry> Parse(std::string& outStatus);
    };
}
