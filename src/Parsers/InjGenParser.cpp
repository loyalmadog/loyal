#include "InjGenParser.h"
#include "ForensicHelpers.h"
#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <winternl.h>
#include <algorithm>
#include <cctype>

#pragma comment(lib, "psapi.lib")

typedef NTSTATUS(WINAPI* NtQueryInfoProc_fn)(HANDLE, PROCESSINFOCLASS, PVOID, ULONG, PULONG);

namespace Parsers {

static std::string ToLowerStr(const std::string& s) {
    std::string r = s;
    for (auto& c : r) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return r;
}

static std::string ReadProcessCmdLine(HANDLE hProc, NtQueryInfoProc_fn pNtQuery) {
    if (!pNtQuery) return "";
    PROCESS_BASIC_INFORMATION pbi{};
    ULONG retLen = 0;
    if (pNtQuery(hProc, ProcessBasicInformation, &pbi, sizeof(pbi), &retLen) != 0 || !pbi.PebBaseAddress)
        return "";

    uintptr_t procParamsAddr = 0;
    SIZE_T rd = 0;
    if (!ReadProcessMemory(hProc, reinterpret_cast<uint8_t*>(pbi.PebBaseAddress) + 0x20, &procParamsAddr, sizeof(procParamsAddr), &rd) || !procParamsAddr)
        return "";

    UNICODE_STRING cmdUs{};
    if (!ReadProcessMemory(hProc, reinterpret_cast<uint8_t*>(procParamsAddr) + 0x70, &cmdUs, sizeof(cmdUs), &rd))
        return "";
    if (cmdUs.Length == 0 || cmdUs.Length > 8192 || !cmdUs.Buffer) return "";

    std::wstring cmdW(cmdUs.Length / sizeof(wchar_t), L'\0');
    if (!ReadProcessMemory(hProc, cmdUs.Buffer, &cmdW[0], cmdUs.Length, &rd))
        return "";
    return Helpers::WideToUtf8(cmdW);
}

static bool IsTargetJavaOrGameProcess(const std::string& lowName) {
    return lowName == "javaw.exe" || lowName == "java.exe" ||
           lowName.find("minecraft") != std::string::npos ||
           lowName.find("lunar") != std::string::npos ||
           lowName.find("badlion") != std::string::npos ||
           lowName.find("feather") != std::string::npos;
}

std::vector<InjGenEntry> InjGenParser::Scan(std::string& outStatus) {
    std::vector<InjGenEntry> findings;
    Helpers::EnablePrivilege(L"SeDebugPrivilege");

    HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
    auto pNtQuery = reinterpret_cast<NtQueryInfoProc_fn>(GetProcAddress(hNtdll, "NtQueryInformationProcess"));

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        outStatus = "Failed to enumerate processes";
        return findings;
    }

    int scannedProcs = 0;
    DWORD selfPid = GetCurrentProcessId();
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);

    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == 0 || pe.th32ProcessID == 4 || pe.th32ProcessID == selfPid) continue;
            std::string pName = Helpers::WideToUtf8(pe.szExeFile);
            std::string lowName = ToLowerStr(pName);

            HANDLE hProc = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pe.th32ProcessID);
            if (!hProc) continue;
            ++scannedProcs;

            bool isJavaOrMc = IsTargetJavaOrGameProcess(lowName);

            std::string cmd = ReadProcessCmdLine(hProc, pNtQuery);
            std::string lowCmd = ToLowerStr(cmd);
            if (lowCmd.find("-javaagent") != std::string::npos ||
                lowCmd.find("-agentlib") != std::string::npos ||
                lowCmd.find("-agentpath") != std::string::npos ||
                lowCmd.find("-xrun") != std::string::npos) {
                findings.push_back(InjGenEntry{
                    pe.th32ProcessID, pName, "JVMTI / Agent Flag", cmd, "HIGH"
                });
            }

            HMODULE mods[1024]{};
            DWORD needed = 0;
            bool hasJvm = false;
            if (EnumProcessModulesEx(hProc, mods, sizeof(mods), &needed, LIST_MODULES_ALL)) {
                DWORD count = (std::min)(needed / static_cast<DWORD>(sizeof(HMODULE)), DWORD(1024));
                for (DWORD i = 0; i < count; ++i) {
                    wchar_t modPathW[MAX_PATH]{};
                    if (GetModuleFileNameExW(hProc, mods[i], modPathW, MAX_PATH)) {
                        std::string modPath = Helpers::WideToUtf8(modPathW);
                        std::string lowMod = ToLowerStr(modPath);
                        if (lowMod.find("jvm.dll") != std::string::npos) hasJvm = true;

                        if (isJavaOrMc || hasJvm) {
                            bool inSuspiciousDir = lowMod.find("\\temp\\") != std::string::npos ||
                                                   lowMod.find("\\downloads\\") != std::string::npos ||
                                                   lowMod.find("\\desktop\\") != std::string::npos;
                            if (inSuspiciousDir) {
                                bool signedOk = Helpers::VerifyAuthenticode(modPath);
                                findings.push_back(InjGenEntry{
                                    pe.th32ProcessID, pName,
                                    signedOk ? "Suspicious Path DLL" : "Unsigned Injected DLL",
                                    modPath, signedOk ? "MEDIUM" : "HIGH"
                                });
                            }
                        }
                    }
                }
            }

            if (isJavaOrMc || hasJvm) {
                MEMORY_BASIC_INFORMATION mbi{};
                uintptr_t addr = 0;
                while (VirtualQueryEx(hProc, reinterpret_cast<LPCVOID>(addr), &mbi, sizeof(mbi)) == sizeof(mbi)) {
                    if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE &&
                        (mbi.Protect == PAGE_EXECUTE_READWRITE || mbi.Protect == PAGE_EXECUTE_READ) &&
                        mbi.RegionSize >= 4096 && mbi.RegionSize <= 32 * 1024 * 1024) {
                        wchar_t mapped[MAX_PATH]{};
                        if (GetMappedFileNameW(hProc, mbi.BaseAddress, mapped, MAX_PATH) == 0) {
                            size_t readSz = (std::min)(mbi.RegionSize, static_cast<SIZE_T>(256 * 1024));
                            std::vector<uint8_t> mem(readSz);
                            SIZE_T rd = 0;
                            if (ReadProcessMemory(hProc, mbi.BaseAddress, mem.data(), readSz, &rd) && rd >= 64) {
                                bool hasMz = (mem[0] == 0x4D && mem[1] == 0x5A);
                                bool hasJniStr = false;
                                if (!hasMz) {
                                    auto hits = Helpers::MatchYaraSignatures(mem.data(), rd);
                                    for (const auto& h : hits) {
                                        if (h.find("JNI") != std::string::npos || h.find("JVMTI") != std::string::npos || h.find("Reflective") != std::string::npos) {
                                            hasJniStr = true;
                                            break;
                                        }
                                    }
                                }
                                if (hasMz || hasJniStr) {
                                    char addrBuf[64];
                                    snprintf(addrBuf, sizeof(addrBuf), "0x%llX (%s)",
                                        static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(mbi.BaseAddress)),
                                        Helpers::FormatByteSize(mbi.RegionSize).c_str());
                                    findings.push_back(InjGenEntry{
                                        pe.th32ProcessID, pName,
                                        hasMz ? "Anonymous PE in JVM" : "JNI/JVMTI Memory Match",
                                        addrBuf, "HIGH"
                                    });
                                }
                            }
                        }
                    }
                    uintptr_t next = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
                    if (next <= addr) break;
                    addr = next;
                }
            }

            CloseHandle(hProc);
        } while (Process32NextW(snap, &pe));
    }

    CloseHandle(snap);
    outStatus = "Scanned " + std::to_string(scannedProcs) + " processes (" + std::to_string(findings.size()) + " JNI/JVMTI findings)";
    return findings;
}

}
