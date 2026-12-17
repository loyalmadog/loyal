#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace Parsers {
    struct UserAssistEntry {
        std::string Name;
        std::string RawName;
        std::string LastExecuted;
        uint64_t    Timestamp  = 0;
        uint32_t    RunCount   = 0;
        uint32_t    FocusCount = 0;
        uint32_t    FocusTimeSec = 0;
        bool        ExistsOnDisk = false;
        bool        IsSigned     = false;
    };

    class UserAssistParser {
    public:
        static std::vector<UserAssistEntry> Parse();
    };
}
