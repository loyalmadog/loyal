#pragma once
#include <string>
#include <vector>

namespace Parsers {
    struct DPSEntry {
        std::string Executable;
        std::string Timestamp;
        std::string SourceKind;
        std::string RawSnippet;
    };

    class DPSAnalyzer {
    public:
        static std::vector<DPSEntry> Parse(unsigned long& outPid, std::string& outStatus);
    };
}
