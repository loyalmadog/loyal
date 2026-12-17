#include "DPSAnalyzer.h"
#include "ForensicHelpers.h"
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <unordered_set>

namespace Parsers {

static DWORD GetDpsServicePid() {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return 0;
    SC_HANDLE svc = OpenServiceW(scm, L"DPS", SERVICE_QUERY_STATUS);
    if (!svc) {
        CloseServiceHandle(scm);
        return 0;
    }
    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0;
    DWORD pid = 0;
    if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed)) {
        pid = ssp.dwProcessId;
    }
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return pid;
}

static bool IsPrintableAscii(uint8_t c) {
    return c >= 0x20 && c <= 0x7E;
}

std::vector<DPSEntry> DPSAnalyzer::Parse(unsigned long& outPid, std::string& outStatus) {
    std::vector<DPSEntry> entries;
    Helpers::EnablePrivilege(L"SeDebugPrivilege");

    DWORD pid = GetDpsServicePid();
    outPid = pid;
    if (pid == 0) {
        outStatus = "DPS service not running or inaccessible";
        return entries;
    }

    HANDLE hProc = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hProc) {
        outStatus = "Failed to open DPS process (run as Administrator)";
        return entries;
    }

    std::unordered_set<std::string> seen;
    MEMORY_BASIC_INFORMATION mbi{};
    uintptr_t addr = 0;

    while (VirtualQueryEx(hProc, reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == sizeof(mbi)) {
        bool readable = (mbi.State == MEM_COMMIT) &&
                        (mbi.Type == MEM_PRIVATE) &&
                        ((mbi.Protect & PAGE_READWRITE) || (mbi.Protect & PAGE_READONLY)) &&
                        !(mbi.Protect & PAGE_GUARD) &&
                        mbi.RegionSize > 0 &&
                        mbi.RegionSize <= 32 * 1024 * 1024;

        if (readable) {
            std::vector<uint8_t> buf(mbi.RegionSize);
            SIZE_T bytesRead = 0;
            if (ReadProcessMemory(hProc, mbi.BaseAddress, buf.data(), buf.size(), &bytesRead) && bytesRead > 8) {
                for (size_t i = 0; i + 8 < bytesRead; ++i) {
                    if (buf[i] == '!' && buf[i + 1] == '!') {
                        size_t j = i + 2;
                        while (j < bytesRead && (j - i) < 220 && IsPrintableAscii(buf[j])) ++j;
                        std::string token(reinterpret_cast<const char*>(buf.data() + i), j - i);
                        size_t sep = token.find('!', 2);
                        if (sep != std::string::npos && sep > 2) {
                            std::string exe = token.substr(2, sep - 2);
                            std::string lowerExe = exe;
                            for (auto& ch : lowerExe) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                            if (lowerExe.find(".exe") != std::string::npos || lowerExe.find(".dll") != std::string::npos || lowerExe.find(".jar") != std::string::npos) {
                                size_t sep2 = token.find('!', sep + 1);
                                std::string ts = (sep2 != std::string::npos && sep2 > sep + 1)
                                    ? token.substr(sep + 1, sep2 - sep - 1)
                                    : token.substr(sep + 1);
                                std::string key = exe + "|" + ts;
                                if (seen.insert(key).second) {
                                    entries.push_back(DPSEntry{ exe, ts, "DPS !! Record", token });
                                }
                            }
                        }
                        i = j;
                    } else if (buf[i] == '!' && i + 3 < bytesRead && buf[i + 1] == 0 && buf[i + 2] == '!' && buf[i + 3] == 0) {
                        std::wstring ws;
                        size_t j = i;
                        while (j + 1 < bytesRead && ws.size() < 200) {
                            wchar_t wc = static_cast<wchar_t>(buf[j] | (buf[j + 1] << 8));
                            if (wc < 0x20 || wc > 0x7E) break;
                            ws.push_back(wc);
                            j += 2;
                        }
                        if (ws.size() > 6 && ws[0] == L'!' && ws[1] == L'!') {
                            std::string token = Helpers::WideToUtf8(ws);
                            size_t sep = token.find('!', 2);
                            if (sep != std::string::npos && sep > 2) {
                                std::string exe = token.substr(2, sep - 2);
                                std::string lowerExe = exe;
                                for (auto& ch : lowerExe) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                                if (lowerExe.find(".exe") != std::string::npos || lowerExe.find(".dll") != std::string::npos) {
                                    size_t sep2 = token.find('!', sep + 1);
                                    std::string ts = (sep2 != std::string::npos) ? token.substr(sep + 1, sep2 - sep - 1) : token.substr(sep + 1);
                                    std::string key = exe + "|" + ts;
                                    if (seen.insert(key).second) {
                                        entries.push_back(DPSEntry{ exe, ts, "DPS UTF-16 Record", token });
                                    }
                                }
                            }
                        }
                        i = j;
                    }
                }
            }
        }

        uintptr_t next = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (next <= addr) break;
        addr = next;
    }

    CloseHandle(hProc);
    std::sort(entries.begin(), entries.end(), [](const DPSEntry& a, const DPSEntry& b) {
        return a.Timestamp > b.Timestamp;
    });
    outStatus = "Scanned DPS PID " + std::to_string(pid) + " (" + std::to_string(entries.size()) + " execution traces)";
    return entries;
}

}
