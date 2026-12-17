#include "ForensicHelpers.h"
#include <wintrust.h>
#include <softpub.h>
#include <bcrypt.h>
#include <algorithm>
#include <cctype>
#include <cstdio>

#pragma comment(lib, "wintrust.lib")
#pragma comment(lib, "bcrypt.lib")

typedef NTSTATUS(WINAPI* RtlGetCompressionWorkSpaceSize_fn)(USHORT, PULONG, PULONG);
typedef NTSTATUS(WINAPI* RtlDecompressBufferEx_fn)(USHORT, PUCHAR, ULONG, PUCHAR, ULONG, PULONG, PVOID);

namespace Parsers::Helpers {

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return "";
    int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (len <= 0) return "";
    std::string out(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &out[0], len, nullptr, nullptr);
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (len <= 0) return L"";
    std::wstring out(len, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], len);
    return out;
}

std::string FiletimeToStr(uint64_t ft) {
    if (ft == 0) return "Never";
    FILETIME filetime;
    filetime.dwLowDateTime  = static_cast<DWORD>(ft & 0xFFFFFFFFULL);
    filetime.dwHighDateTime = static_cast<DWORD>(ft >> 32);
    FILETIME localFt;
    if (!FileTimeToLocalFileTime(&filetime, &localFt)) return "Invalid";
    SYSTEMTIME st;
    if (!FileTimeToSystemTime(&localFt, &st)) return "Invalid";
    char buf[64];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return std::string(buf);
}

std::string FormatByteSize(uint64_t bytes) {
    char buf[64];
    if (bytes < 1024ULL) snprintf(buf, sizeof(buf), "%llu B", bytes);
    else if (bytes < 1024ULL * 1024ULL) snprintf(buf, sizeof(buf), "%.1f KB", bytes / 1024.0);
    else snprintf(buf, sizeof(buf), "%.2f MB", bytes / (1024.0 * 1024.0));
    return std::string(buf);
}

bool EnablePrivilege(LPCWSTR privilegeName) {
    HANDLE hToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &hToken))
        return false;
    LUID luid{};
    bool ok = false;
    if (LookupPrivilegeValueW(nullptr, privilegeName, &luid)) {
        TOKEN_PRIVILEGES tp{};
        tp.PrivilegeCount = 1;
        tp.Privileges[0].Luid = luid;
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        ok = AdjustTokenPrivileges(hToken, FALSE, &tp, sizeof(tp), nullptr, nullptr) && (GetLastError() == ERROR_SUCCESS);
    }
    CloseHandle(hToken);
    return ok;
}

bool VerifyAuthenticode(const std::string& filePath) {
    if (filePath.empty()) return false;
    std::wstring wpath = Utf8ToWide(filePath);
    if (GetFileAttributesW(wpath.c_str()) == INVALID_FILE_ATTRIBUTES) return false;

    WINTRUST_FILE_INFO fileInfo{};
    fileInfo.cbStruct = sizeof(fileInfo);
    fileInfo.pcwszFilePath = wpath.c_str();

    GUID actionGuid = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_DATA wd{};
    wd.cbStruct = sizeof(wd);
    wd.dwUIChoice = WTD_UI_NONE;
    wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwUnionChoice = WTD_CHOICE_FILE;
    wd.pFile = &fileInfo;
    wd.dwStateAction = WTD_STATEACTION_VERIFY;
    wd.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;

    LONG res = WinVerifyTrust(nullptr, &actionGuid, &wd);
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &actionGuid, &wd);
    return res == ERROR_SUCCESS;
}

bool FileExistsUtf8(const std::string& path) {
    if (path.empty()) return false;
    std::wstring wp = Utf8ToWide(path);
    return GetFileAttributesW(wp.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::vector<uint8_t> ReadFileBytes(const std::wstring& path, size_t maxBytes) {
    HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return {};

    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(hFile, &sz) || sz.QuadPart <= 0) {
        CloseHandle(hFile);
        return {};
    }
    size_t toRead = static_cast<size_t>((std::min)(static_cast<uint64_t>(sz.QuadPart), static_cast<uint64_t>(maxBytes)));
    std::vector<uint8_t> buf(toRead);
    DWORD totalRead = 0;
    while (totalRead < toRead) {
        DWORD chunk = 0;
        DWORD req = static_cast<DWORD>((std::min)(toRead - totalRead, static_cast<size_t>(1024 * 1024)));
        if (!ReadFile(hFile, buf.data() + totalRead, req, &chunk, nullptr) || chunk == 0) break;
        totalRead += chunk;
    }
    buf.resize(totalRead);
    CloseHandle(hFile);
    return buf;
}

std::vector<uint8_t> DecompressPrefetchBuffer(const std::vector<uint8_t>& raw) {
    if (raw.size() < 8) return {};
    uint32_t sig = *reinterpret_cast<const uint32_t*>(raw.data());
    if (sig != 0x044D414D) return raw;

    uint32_t uncompressedSize = *reinterpret_cast<const uint32_t*>(raw.data() + 4);
    if (uncompressedSize == 0 || uncompressedSize > 100U * 1024U * 1024U) return {};

    HMODULE hNtdll = GetModuleHandleW(L"ntdll.dll");
    if (!hNtdll) return {};
    auto pGetWS = reinterpret_cast<RtlGetCompressionWorkSpaceSize_fn>(GetProcAddress(hNtdll, "RtlGetCompressionWorkSpaceSize"));
    auto pDecomp = reinterpret_cast<RtlDecompressBufferEx_fn>(GetProcAddress(hNtdll, "RtlDecompressBufferEx"));
    if (!pGetWS || !pDecomp) return {};

    USHORT algo = 0x8004;
    ULONG wsSize = 0, fragSize = 0;
    if (pGetWS(algo, &wsSize, &fragSize) != 0) {
        algo = 0x0004;
        if (pGetWS(algo, &wsSize, &fragSize) != 0) return {};
    }

    std::vector<uint8_t> ws(wsSize);
    std::vector<uint8_t> out(uncompressedSize);
    ULONG finalSize = 0;
    NTSTATUS st = pDecomp(algo, out.data(), uncompressedSize,
        const_cast<PUCHAR>(raw.data() + 8), static_cast<ULONG>(raw.size() - 8),
        &finalSize, ws.data());
    if (st != 0) return {};
    out.resize(finalSize);
    return out;
}

std::vector<std::string> ExtractPrefetchStrings(const std::vector<uint8_t>& pfBuf) {
    std::vector<std::string> results;
    if (pfBuf.size() < 0x70) return results;

    uint32_t signature = *reinterpret_cast<const uint32_t*>(pfBuf.data() + 0x04);
    if (signature != 0x41434353) return results;

    uint32_t strOff = *reinterpret_cast<const uint32_t*>(pfBuf.data() + 0x64);
    uint32_t strSize = *reinterpret_cast<const uint32_t*>(pfBuf.data() + 0x68);
    if (strOff >= pfBuf.size() || strSize == 0 || strOff + strSize > pfBuf.size()) return results;

    const wchar_t* p = reinterpret_cast<const wchar_t*>(pfBuf.data() + strOff);
    size_t wcharCount = strSize / sizeof(wchar_t);
    size_t idx = 0;
    while (idx < wcharCount) {
        if (p[idx] == L'\0') { ++idx; continue; }
        size_t start = idx;
        while (idx < wcharCount && p[idx] != L'\0') ++idx;
        std::wstring ws(p + start, idx - start);
        if (!ws.empty()) {
            results.push_back(ResolveVolumePath(WideToUtf8(ws)));
        }
    }
    return results;
}

std::string ResolveVolumePath(const std::string& path) {
    if (path.rfind("\\VOLUME{", 0) == 0) {
        size_t endBrace = path.find('}');
        if (endBrace != std::string::npos && endBrace + 1 < path.size()) {
            std::string rel = path.substr(endBrace + 1);
            if (!rel.empty() && rel[0] == '\\') {
                std::string cand = "C:" + rel;
                if (FileExistsUtf8(cand)) return cand;
                for (char d = 'D'; d <= 'Z'; ++d) {
                    cand[0] = d;
                    if (FileExistsUtf8(cand)) return cand;
                }
                return "C:" + rel;
            }
        }
    }
    return path;
}

std::vector<std::string> MatchYaraSignatures(const uint8_t* data, size_t size) {
    std::vector<std::string> matched;
    if (!data || size == 0) return matched;

    struct Rule { const char* name; const char* pattern; };
    static const Rule rules[] = {
        { "YARA:Injection_WinAPI",     "VirtualAllocEx" },
        { "YARA:Injection_WriteMem",   "WriteProcessMemory" },
        { "YARA:Injection_RemoteThd",  "CreateRemoteThread" },
        { "YARA:ReflectiveLoader",     "ReflectiveLoader" },
        { "YARA:AMSI_Bypass",          "AmsiScanBuffer" },
        { "YARA:JNI_Hook",             "JNI_GetCreatedJavaVMs" },
        { "YARA:JVMTI_Agent",          "jvmti" },
        { "YARA:JVM_DefineClass",      "DefineClass" },
        { "YARA:Client_Vape",          "vape.gg" },
        { "YARA:Client_Slinky",        "slinky" },
        { "YARA:Client_Doomsday",      "doomsday" },
        { "YARA:Client_Drip",          "drip.gg" },
        { "YARA:Cheat_AutoClicker",    "autoclicker" },
        { "YARA:Cheat_KillAura",       "killaura" },
        { "YARA:Cheat_Velocity",       "setVelocity" },
        { "YARA:PS_IEX_Download",      "DownloadString" },
        { "YARA:PS_EncodedExec",       "FromBase64String" }
    };

    std::string lowerBuf;
    lowerBuf.resize(size);
    for (size_t i = 0; i < size; ++i) {
        uint8_t c = data[i];
        lowerBuf[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : static_cast<char>(c);
    }

    auto toLowerStr = [](const char* s) {
        std::string r(s);
        for (auto& ch : r) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return r;
    };

    for (const auto& rule : rules) {
        std::string pat = toLowerStr(rule.pattern);
        if (lowerBuf.find(pat) != std::string::npos) {
            matched.push_back(rule.name);
            continue;
        }
        std::string u16;
        u16.reserve(pat.size() * 2);
        for (char c : pat) { u16.push_back(c); u16.push_back('\0'); }
        if (lowerBuf.find(u16) != std::string::npos) {
            matched.push_back(rule.name);
        }
    }
    return matched;
}

std::string ComputeSha256(const std::string& filePath) {
    auto data = ReadFileBytes(Utf8ToWide(filePath), 32 * 1024 * 1024);
    if (data.empty()) return "";

    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    if (BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return "";

    DWORD objLen = 0, cbData = 0;
    BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(DWORD), &cbData, 0);
    std::vector<uint8_t> hashObj(objLen);
    uint8_t digest[32]{};
    std::string hex;

    if (BCryptCreateHash(hAlg, &hHash, hashObj.data(), objLen, nullptr, 0, 0) == 0) {
        BCryptHashData(hHash, data.data(), static_cast<ULONG>(data.size()), 0);
        if (BCryptFinishHash(hHash, digest, 32, 0) == 0) {
            char tmp[3];
            for (int i = 0; i < 32; ++i) {
                snprintf(tmp, sizeof(tmp), "%02x", digest[i]);
                hex += tmp;
            }
        }
        BCryptDestroyHash(hHash);
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return hex;
}

}
