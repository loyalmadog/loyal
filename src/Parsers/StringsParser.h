#pragma once
#include <string>
#include <vector>

namespace Parsers {
    struct ProcessItem {
        unsigned long Pid = 0;
        std::string   Name;
    };

    struct StringMatchEntry {
        std::string RuleOrType;
        std::string OffsetOrRegion;
        std::string MatchedText;
    };

    class StringsParser {
    public:
        static std::vector<ProcessItem> ListProcesses();
        static std::vector<StringMatchEntry> ScanProcess(unsigned long pid, const std::string& customQuery, std::string& outStatus);
        static std::vector<StringMatchEntry> ScanFile(const std::string& filePath, const std::string& customQuery, std::string& outStatus);
    };
}
