#include "PFTraceParser.h"
#include "ForensicHelpers.h"
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstring>

namespace Parsers {

static std::string ToLowerStr(const std::string& s) {
    std::string r = s;
    for (auto& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

static bool IsTargetLoaderPF(const std::string& upperName) {
    static const char* targets[] = {
        "RUNDLL32.EXE", "REGSVR32.EXE", "MSHTA.EXE", "WMIC.EXE",
        "POWERSHELL.EXE", "CMD.EXE", "CSCRIPT.EXE", "WSCRIPT.EXE", "DLLHOST.EXE"
    };
    for (const char* t : targets) {
        if (upperName.rfind(t, 0) == 0) return true;
    }
    return false;
}

static bool IsRelevantRefFile(const std::string& pathLower) {
    static const char* exts[] = { ".dll", ".exe", ".ocx", ".cpl", ".ps1", ".bat", ".vbs", ".js", ".jar", ".tmp" };
    for (const char* ext : exts) {
        size_t el = strlen(ext);
        if (pathLower.size() >= el && pathLower.compare(pathLower.size() - el, el, ext) == 0)
            return true;
    }
    return false;
}

static bool IsSuspiciousPath(const std::string& pathLower) {
    if (pathLower.find("\\users\\") != std::string::npos ||
        pathLower.find("\\appdata\\") != std::string::npos ||
        pathLower.find("\\temp\\") != std::string::npos ||
        pathLower.find("\\programdata\\") != std::string::npos ||
        pathLower.find("\\downloads\\") != std::string::npos) {
        return true;
    }
    return false;
}

std::vector<PFTraceEntry> PFTraceParser::Parse(std::string& outStatus) {
    std::vector<PFTraceEntry> entries;
    WIN32_FIND_DATAA fd{};
    HANDLE hFind = FindFirstFileA("C:\\Windows\\Prefetch\\*.pf", &fd);
    if (hFind == INVALID_HANDLE_VALUE) {
        outStatus = "Cannot access C:\\Windows\\Prefetch";
        return entries;
    }

    int pfScanned = 0;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        std::string fname = fd.cFileName;
        std::string upper = fname;
        for (auto& c : upper) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        if (!IsTargetLoaderPF(upper)) continue;

        ++pfScanned;
        std::string fullPf = "C:\\Windows\\Prefetch\\" + fname;
        auto raw = Helpers::ReadFileBytes(Helpers::Utf8ToWide(fullPf), 16 * 1024 * 1024);
        auto buf = Helpers::DecompressPrefetchBuffer(raw);
        if (buf.size() < 0x90) continue;

        uint32_t ver = *reinterpret_cast<const uint32_t*>(buf.data());
        uint64_t ts = 0;
        if (ver == 17 && buf.size() >= 0x80) std::memcpy(&ts, buf.data() + 0x78, 8);
        else if (buf.size() >= 0x88) std::memcpy(&ts, buf.data() + 0x80, 8);
        std::string tsStr = Helpers::FiletimeToStr(ts);

        auto refs = Helpers::ExtractPrefetchStrings(buf);
        for (const auto& ref : refs) {
            std::string low = ToLowerStr(ref);
            if (!IsRelevantRefFile(low)) continue;
            if (low.find("\\windows\\system32\\") != std::string::npos && !IsSuspiciousPath(low)) {
                if (low.find("rundll32") == std::string::npos && low.find("regsvr32") == std::string::npos)
                    continue;
            }

            PFTraceEntry e;
            e.SourcePF = fname;
            e.Timestamp = ts;
            e.LastRunTime = tsStr;
            e.ReferencedPath = ref;
            e.ExistsOnDisk = Helpers::FileExistsUtf8(ref);
            if (e.ExistsOnDisk) e.IsSigned = Helpers::VerifyAuthenticode(ref);
            e.IsSuspicious = IsSuspiciousPath(low) || (!e.ExistsOnDisk) || (e.ExistsOnDisk && !e.IsSigned);
            entries.push_back(std::move(e));
        }
    } while (FindNextFileA(hFind, &fd));

    FindClose(hFind);

    std::sort(entries.begin(), entries.end(), [](const PFTraceEntry& a, const PFTraceEntry& b) {
        if (a.IsSuspicious != b.IsSuspicious) return a.IsSuspicious;
        return a.Timestamp > b.Timestamp;
    });

    outStatus = "Analyzed " + std::to_string(pfScanned) + " loader prefetch files (" + std::to_string(entries.size()) + " refs)";
    return entries;
}

}
