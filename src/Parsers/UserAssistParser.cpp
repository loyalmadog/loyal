#include "UserAssistParser.h"
#include "ForensicHelpers.h"
#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <cctype>
#include <cstring>

#pragma comment(lib, "ole32.lib")

namespace Parsers {

static std::wstring Rot13(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& c : out) {
        if (c >= L'a' && c <= L'z')      c = L'a' + (c - L'a' + 13) % 26;
        else if (c >= L'A' && c <= L'Z') c = L'A' + (c - L'A' + 13) % 26;
    }
    return out;
}

static std::string ResolveKnownFolderPrefix(const std::wstring& decoded) {
    if (decoded.size() >= 38 && decoded[0] == L'{') {
        size_t closeBrace = decoded.find(L'}');
        if (closeBrace == 37) {
            std::wstring guidStr = decoded.substr(0, 38);
            GUID folderId{};
            if (SUCCEEDED(CLSIDFromString(guidStr.c_str(), &folderId))) {
                PWSTR knownPath = nullptr;
                if (SUCCEEDED(SHGetKnownFolderPath(folderId, 0, nullptr, &knownPath)) && knownPath) {
                    std::wstring full = std::wstring(knownPath) + decoded.substr(38);
                    CoTaskMemFree(knownPath);
                    return Helpers::WideToUtf8(full);
                }
            }
        }
    }
    return Helpers::WideToUtf8(decoded);
}

std::vector<UserAssistEntry> UserAssistParser::Parse() {
    std::vector<UserAssistEntry> entries;
    HKEY hUaRoot = nullptr;
    const wchar_t* basePath = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\UserAssist";
    if (RegOpenKeyExW(HKEY_CURRENT_USER, basePath, 0, KEY_READ, &hUaRoot) != ERROR_SUCCESS)
        return entries;

    for (DWORD i = 0; ; ++i) {
        wchar_t guidName[128]{};
        DWORD guidLen = 128;
        if (RegEnumKeyExW(hUaRoot, i, guidName, &guidLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
            break;

        std::wstring countPath = std::wstring(guidName) + L"\\Count";
        HKEY hCount = nullptr;
        if (RegOpenKeyExW(hUaRoot, countPath.c_str(), 0, KEY_READ, &hCount) != ERROR_SUCCESS)
            continue;

        for (DWORD v = 0; ; ++v) {
            wchar_t valName[1024]{};
            DWORD valNameLen = 1024;
            DWORD type = 0;
            BYTE data[256]{};
            DWORD dataLen = sizeof(data);
            if (RegEnumValueW(hCount, v, valName, &valNameLen, nullptr, &type, data, &dataLen) != ERROR_SUCCESS)
                break;

            if (type != REG_BINARY || dataLen < 72) continue;

            std::wstring decodedW = Rot13(std::wstring(valName, valNameLen));
            std::string resolved = ResolveKnownFolderPrefix(decodedW);
            if (resolved.find("UEME_") != std::string::npos) continue;

            UserAssistEntry e;
            e.RawName = Helpers::WideToUtf8(decodedW);
            e.Name = resolved;

            std::memcpy(&e.RunCount, data + 4, sizeof(uint32_t));
            std::memcpy(&e.FocusCount, data + 8, sizeof(uint32_t));
            uint32_t focusMs = 0;
            std::memcpy(&focusMs, data + 12, sizeof(uint32_t));
            e.FocusTimeSec = focusMs / 1000U;

            std::memcpy(&e.Timestamp, data + 60, sizeof(uint64_t));
            e.LastExecuted = Helpers::FiletimeToStr(e.Timestamp);

            if (e.Name.size() >= 3 && e.Name[1] == ':') {
                e.ExistsOnDisk = Helpers::FileExistsUtf8(e.Name);
                if (e.ExistsOnDisk) {
                    e.IsSigned = Helpers::VerifyAuthenticode(e.Name);
                }
            }
            entries.push_back(std::move(e));
        }
        RegCloseKey(hCount);
    }

    RegCloseKey(hUaRoot);

    std::sort(entries.begin(), entries.end(), [](const UserAssistEntry& a, const UserAssistEntry& b) {
        return a.Timestamp > b.Timestamp;
    });
    return entries;
}

}
