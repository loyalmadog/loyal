#include "StringsParser.h"
#include "ForensicHelpers.h"
#include <windows.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cctype>
#include <cstdio>

namespace Parsers {

static std::string ToLowerStr(const std::string& s) {
    std::string r = s;
    for (auto& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

static void ExtractMatchesFromBuffer(const uint8_t* data, size_t size, const std::string& regionLabel,
    const std::string& customQuery, std::vector<StringMatchEntry>& out)
{
    if (!data || size == 0) return;

    auto yaraHits = Helpers::MatchYaraSignatures(data, size);
    for (const auto& rule : yaraHits) {
        if (out.size() >= 1500) return;
        out.push_back(StringMatchEntry{ rule, regionLabel, "Matched signature rule" });
    }

    if (!customQuery.empty()) {
        std::string qLow = ToLowerStr(customQuery);
        std::string bufLow(size, '\0');
        for (size_t i = 0; i < size; ++i) {
            uint8_t c = data[i];
            bufLow[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : static_cast<char>(c);
        }

        size_t pos = 0;
        while ((pos = bufLow.find(qLow, pos)) != std::string::npos && out.size() < 1500) {
            size_t s = pos;
            while (s > 0 && (pos - s) < 80 && data[s - 1] >= 0x20 && data[s - 1] <= 0x7E) --s;
            size_t e = pos + qLow.size();
            while (e < size && (e - s) < 180 && data[e] >= 0x20 && data[e] <= 0x7E) ++e;
            std::string snippet(reinterpret_cast<const char*>(data + s), e - s);
            char offBuf[64];
            snprintf(offBuf, sizeof(offBuf), "%s +0x%zX", regionLabel.c_str(), pos);
            out.push_back(StringMatchEntry{ "Custom Match", offBuf, snippet });
            pos += qLow.size();
        }
    }
}

std::vector<ProcessItem> StringsParser::ListProcesses() {
    std::vector<ProcessItem> procs;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return procs;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == 0 || pe.th32ProcessID == 4) continue;
            procs.push_back(ProcessItem{ pe.th32ProcessID, Helpers::WideToUtf8(pe.szExeFile) });
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    std::sort(procs.begin(), procs.end(), [](const ProcessItem& a, const ProcessItem& b) {
        return _stricmp(a.Name.c_str(), b.Name.c_str()) < 0;
    });
    return procs;
}

std::vector<StringMatchEntry> StringsParser::ScanProcess(unsigned long pid, const std::string& customQuery, std::string& outStatus) {
    std::vector<StringMatchEntry> results;
    Helpers::EnablePrivilege(L"SeDebugPrivilege");

    HANDLE hProc = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hProc) {
        outStatus = "Cannot open PID " + std::to_string(pid);
        return results;
    }

    MEMORY_BASIC_INFORMATION mbi{};
    uintptr_t addr = 0;
    size_t totalScanned = 0;
    const size_t maxBytes = 128 * 1024 * 1024;

    while (totalScanned < maxBytes && results.size() < 1500 &&
           VirtualQueryEx(hProc, reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == sizeof(mbi)) {
        bool readable = (mbi.State == MEM_COMMIT) &&
                        ((mbi.Protect & PAGE_READWRITE) || (mbi.Protect & PAGE_READONLY) ||
                         (mbi.Protect & PAGE_EXECUTE_READ) || (mbi.Protect & PAGE_EXECUTE_READWRITE)) &&
                        !(mbi.Protect & PAGE_GUARD) &&
                        mbi.RegionSize > 0 && mbi.RegionSize <= 16 * 1024 * 1024;
        if (readable) {
            std::vector<uint8_t> buf(mbi.RegionSize);
            SIZE_T rd = 0;
            if (ReadProcessMemory(hProc, mbi.BaseAddress, buf.data(), buf.size(), &rd) && rd > 0) {
                totalScanned += rd;
                char rBuf[32];
                snprintf(rBuf, sizeof(rBuf), "0x%llX", static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(mbi.BaseAddress)));
                ExtractMatchesFromBuffer(buf.data(), rd, rBuf, customQuery, results);
            }
        }
        uintptr_t next = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (next <= addr) break;
        addr = next;
    }

    CloseHandle(hProc);
    outStatus = "Scanned " + Helpers::FormatByteSize(totalScanned) + " in PID " + std::to_string(pid) +
                " (" + std::to_string(results.size()) + " matches)";
    return results;
}

std::vector<StringMatchEntry> StringsParser::ScanFile(const std::string& filePath, const std::string& customQuery, std::string& outStatus) {
    std::vector<StringMatchEntry> results;
    if (!Helpers::FileExistsUtf8(filePath)) {
        outStatus = "File not found: " + filePath;
        return results;
    }

    bool signedOk = Helpers::VerifyAuthenticode(filePath);
    std::string sha256 = Helpers::ComputeSha256(filePath);
    auto data = Helpers::ReadFileBytes(Helpers::Utf8ToWide(filePath), 32 * 1024 * 1024);

    results.push_back(StringMatchEntry{ "Signature", "Authenticode", signedOk ? "Valid / Signed" : "Unsigned / Invalid" });
    if (!sha256.empty()) {
        results.push_back(StringMatchEntry{ "Hash", "SHA-256", sha256 });
    }

    ExtractMatchesFromBuffer(data.data(), data.size(), "File", customQuery, results);
    outStatus = "Scanned file (" + Helpers::FormatByteSize(data.size()) + ", " + std::to_string(results.size()) + " entries)";
    return results;
}

}
