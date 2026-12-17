#include "JARParser.h"
#include "ForensicHelpers.h"
#include <windows.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <unordered_set>

namespace Parsers {

static std::string ToLowerStr(const std::string& s) {
    std::string r = s;
    for (auto& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

static DWORD FindServicePid(const wchar_t* svcName) {
    SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) return 0;
    SC_HANDLE svc = OpenServiceW(scm, svcName, SERVICE_QUERY_STATUS);
    if (!svc) { CloseServiceHandle(scm); return 0; }
    SERVICE_STATUS_PROCESS ssp{};
    DWORD needed = 0, pid = 0;
    if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed))
        pid = ssp.dwProcessId;
    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return pid;
}

static void ScanProcessForJarStrings(DWORD pid, const std::string& srcLabel, std::vector<JAREntry>& out, std::unordered_set<std::string>& seen) {
    HANDLE hProc = OpenProcess(PROCESS_VM_READ | PROCESS_QUERY_INFORMATION, FALSE, pid);
    if (!hProc) return;

    MEMORY_BASIC_INFORMATION mbi{};
    uintptr_t addr = 0;
    size_t scannedBytes = 0;
    const size_t maxScan = 96 * 1024 * 1024;

    while (scannedBytes < maxScan && VirtualQueryEx(hProc, reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == sizeof(mbi)) {
        bool readable = (mbi.State == MEM_COMMIT) &&
                        (mbi.Type == MEM_PRIVATE) &&
                        ((mbi.Protect & PAGE_READWRITE) || (mbi.Protect & PAGE_READONLY)) &&
                        !(mbi.Protect & PAGE_GUARD) &&
                        mbi.RegionSize > 0 &&
                        mbi.RegionSize <= 16 * 1024 * 1024;
        if (readable) {
            std::vector<uint8_t> buf(mbi.RegionSize);
            SIZE_T rd = 0;
            if (ReadProcessMemory(hProc, mbi.BaseAddress, buf.data(), buf.size(), &rd) && rd > 8) {
                scannedBytes += rd;
                for (size_t i = 0; i + 5 < rd; ++i) {
                    if ((buf[i] == '.' && (buf[i+1] == 'j' || buf[i+1] == 'J') && (buf[i+2] == 'a' || buf[i+2] == 'A') && (buf[i+3] == 'r' || buf[i+3] == 'R'))) {
                        size_t s = i;
                        while (s > 0 && (i - s) < 220 && buf[s - 1] >= 0x20 && buf[s - 1] <= 0x7E) --s;
                        std::string tok(reinterpret_cast<const char*>(buf.data() + s), (i + 4) - s);
                        if (tok.size() >= 6 && seen.insert(srcLabel + "|" + tok).second) {
                            JAREntry e;
                            e.Source = srcLabel;
                            e.PathOrString = tok;
                            e.Timestamp = "In Memory";
                            std::string low = ToLowerStr(tok);
                            e.IsSuspicious = (low.find("temp") != std::string::npos || low.find("appdata") != std::string::npos || low.find("downloads") != std::string::npos);
                            out.push_back(std::move(e));
                        }
                    }
                }
            }
        }
        uintptr_t next = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
        if (next <= addr) break;
        addr = next;
    }
    CloseHandle(hProc);
}

static void ScanDirectoryForJars(const std::string& dir, int depth, std::vector<JAREntry>& out, std::unordered_set<std::string>& seen) {
    if (depth > 2 || out.size() > 1500) return;
    WIN32_FIND_DATAA fd{};
    HANDLE hFind = FindFirstFileA((dir + "\\*").c_str(), &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        std::string name = fd.cFileName;
        if (name == "." || name == "..") continue;
        std::string full = dir + "\\" + name;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            ScanDirectoryForJars(full, depth + 1, out, seen);
        } else {
            std::string low = ToLowerStr(name);
            if (low.size() > 4 && low.compare(low.size() - 4, 4, ".jar") == 0) {
                if (seen.insert("disk|" + full).second) {
                    JAREntry e;
                    e.Source = "Disk JAR";
                    e.PathOrString = full;
                    e.TimeRaw = (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
                    e.Timestamp = Helpers::FiletimeToStr(e.TimeRaw);

                    auto data = Helpers::ReadFileBytes(Helpers::Utf8ToWide(full), 4 * 1024 * 1024);
                    auto hits = Helpers::MatchYaraSignatures(data.data(), data.size());
                    for (size_t k = 0; k < hits.size(); ++k) {
                        if (k > 0) e.YaraHits += ", ";
                        e.YaraHits += hits[k];
                    }
                    e.IsSuspicious = !e.YaraHits.empty() || ToLowerStr(full).find("\\temp\\") != std::string::npos;
                    out.push_back(std::move(e));
                }
            }
        }
    } while (FindNextFileA(hFind, &fd));
    FindClose(hFind);
}

std::vector<JAREntry> JARParser::Parse(std::string& outStatus) {
    std::vector<JAREntry> entries;
    std::unordered_set<std::string> seen;
    Helpers::EnablePrivilege(L"SeDebugPrivilege");

    WIN32_FIND_DATAA fd{};
    HANDLE hFind = FindFirstFileA("C:\\Windows\\Prefetch\\JAVA*.pf", &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            std::string pfPath = std::string("C:\\Windows\\Prefetch\\") + fd.cFileName;
            auto raw = Helpers::ReadFileBytes(Helpers::Utf8ToWide(pfPath), 16 * 1024 * 1024);
            auto buf = Helpers::DecompressPrefetchBuffer(raw);
            if (buf.size() >= 0x90) {
                uint64_t ts = 0;
                uint32_t ver = *reinterpret_cast<const uint32_t*>(buf.data());
                if (ver == 17) std::memcpy(&ts, buf.data() + 0x78, 8);
                else std::memcpy(&ts, buf.data() + 0x80, 8);
                std::string tsStr = Helpers::FiletimeToStr(ts);

                auto refs = Helpers::ExtractPrefetchStrings(buf);
                for (const auto& r : refs) {
                    std::string low = ToLowerStr(r);
                    if (low.find(".jar") != std::string::npos || low.find("mods") != std::string::npos) {
                        if (seen.insert("pf|" + r).second) {
                            JAREntry e;
                            e.Source = std::string("PF: ") + fd.cFileName;
                            e.PathOrString = r;
                            e.TimeRaw = ts;
                            e.Timestamp = tsStr;
                            e.IsSuspicious = (low.find("temp") != std::string::npos || low.find("downloads") != std::string::npos);
                            entries.push_back(std::move(e));
                        }
                    }
                }
            }
        } while (FindNextFileA(hFind, &fd));
        FindClose(hFind);
    }

    DWORD dcomPid = FindServicePid(L"DcomLaunch");
    if (dcomPid != 0) {
        ScanProcessForJarStrings(dcomPid, "DcomLaunch Mem", entries, seen);
    }

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);
        if (Process32FirstW(snap, &pe)) {
            do {
                std::string pn = ToLowerStr(Helpers::WideToUtf8(pe.szExeFile));
                if (pn == "java.exe" || pn == "javaw.exe") {
                    ScanProcessForJarStrings(pe.th32ProcessID, pn + " (" + std::to_string(pe.th32ProcessID) + ")", entries, seen);
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
    }

    const char* envVars[] = { "APPDATA", "LOCALAPPDATA", "TEMP" };
    for (const char* ev : envVars) {
        char pathBuf[MAX_PATH]{};
        if (GetEnvironmentVariableA(ev, pathBuf, MAX_PATH) > 0) {
            if (std::string(ev) == "APPDATA") {
                ScanDirectoryForJars(std::string(pathBuf) + "\\.minecraft\\mods", 0, entries, seen);
            }
            ScanDirectoryForJars(pathBuf, 0, entries, seen);
        }
    }

    std::sort(entries.begin(), entries.end(), [](const JAREntry& a, const JAREntry& b) {
        if (a.IsSuspicious != b.IsSuspicious) return a.IsSuspicious;
        return a.TimeRaw > b.TimeRaw;
    });

    outStatus = "Found " + std::to_string(entries.size()) + " JAR artifacts (Prefetch, DcomLaunch, Disk)";
    return entries;
}

}
