#include "AmcacheParser.h"
#include "ForensicHelpers.h"
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstring>
#include <unordered_set>

namespace Parsers {

static std::string ReadRegString(HKEY hKey, const wchar_t* valueName) {
    wchar_t buf[2048]{};
    DWORD sz = sizeof(buf);
    DWORD type = 0;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &sz) == ERROR_SUCCESS &&
        (type == REG_SZ || type == REG_EXPAND_SZ)) {
        return Helpers::WideToUtf8(std::wstring(buf));
    }
    return "";
}

static void ParseAmcacheHiveRoot(HKEY hRoot, std::vector<AmcacheEntry>& out, std::unordered_set<std::string>& seen) {
    HKEY hInv = nullptr;
    if (RegOpenKeyExW(hRoot, L"Root\\InventoryApplicationFile", 0, KEY_READ, &hInv) == ERROR_SUCCESS) {
        for (DWORD i = 0; i < 6000; ++i) {
            wchar_t sub[256]{};
            DWORD subLen = 256;
            FILETIME ftWrite{};
            if (RegEnumKeyExW(hInv, i, sub, &subLen, nullptr, nullptr, nullptr, &ftWrite) != ERROR_SUCCESS)
                break;

            HKEY hItem = nullptr;
            if (RegOpenKeyExW(hInv, sub, 0, KEY_READ, &hItem) != ERROR_SUCCESS) continue;

            std::string path = ReadRegString(hItem, L"LowerCaseLongPath");
            if (path.empty()) path = ReadRegString(hItem, L"Path");
            std::string name = ReadRegString(hItem, L"Name");
            std::string pub  = ReadRegString(hItem, L"Publisher");
            std::string fid  = ReadRegString(hItem, L"FileId");
            RegCloseKey(hItem);

            if (!path.empty() && seen.insert("am|" + path).second) {
                AmcacheEntry e;
                e.Path = path;
                e.Name = name.empty() ? path : name;
                e.Publisher = pub;
                e.Sha1OrInfo = fid.size() > 4 ? fid.substr(4) : fid;
                e.Source = "Amcache.hve";
                e.Timestamp = (static_cast<uint64_t>(ftWrite.dwHighDateTime) << 32) | ftWrite.dwLowDateTime;
                e.LastModified = Helpers::FiletimeToStr(e.Timestamp);
                e.ExistsOnDisk = Helpers::FileExistsUtf8(path);
                if (e.ExistsOnDisk) {
                    e.IsSigned = Helpers::VerifyAuthenticode(path);
                    if (!e.IsSigned) {
                        auto bytes = Helpers::ReadFileBytes(Helpers::Utf8ToWide(path), 8 * 1024 * 1024);
                        auto hits = Helpers::MatchYaraSignatures(bytes.data(), bytes.size());
                        for (size_t k = 0; k < hits.size(); ++k) {
                            if (k > 0) e.YaraHits += ", ";
                            e.YaraHits += hits[k];
                        }
                    }
                }
                out.push_back(std::move(e));
            }
        }
        RegCloseKey(hInv);
    }
}

static void ParseCompatAssistantStore(std::vector<AmcacheEntry>& out, std::unordered_set<std::string>& seen) {
    const wchar_t* paths[] = {
        L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Compatibility Assistant\\Store",
        L"Software\\Microsoft\\Windows NT\\CurrentVersion\\AppCompatFlags\\Compatibility Assistant\\Persisted"
    };
    for (const wchar_t* regPath : paths) {
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, regPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS) continue;
        for (DWORD i = 0; i < 4000; ++i) {
            wchar_t valName[1024]{};
            DWORD valLen = 1024;
            if (RegEnumValueW(hKey, i, valName, &valLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS)
                break;
            std::string p = Helpers::WideToUtf8(std::wstring(valName, valLen));
            if (p.size() < 4 || p[1] != ':') continue;
            if (!seen.insert("ca|" + p).second) continue;

            AmcacheEntry e;
            e.Path = p;
            size_t slash = p.find_last_of("\\/");
            e.Name = (slash != std::string::npos) ? p.substr(slash + 1) : p;
            e.Source = "CompatStore";
            e.ExistsOnDisk = Helpers::FileExistsUtf8(p);
            if (e.ExistsOnDisk) {
                WIN32_FILE_ATTRIBUTE_DATA fad{};
                if (GetFileAttributesExW(Helpers::Utf8ToWide(p).c_str(), GetFileExInfoStandard, &fad)) {
                    e.Timestamp = (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) | fad.ftLastWriteTime.dwLowDateTime;
                    e.LastModified = Helpers::FiletimeToStr(e.Timestamp);
                }
                e.IsSigned = Helpers::VerifyAuthenticode(p);
                if (!e.IsSigned) {
                    auto bytes = Helpers::ReadFileBytes(Helpers::Utf8ToWide(p), 8 * 1024 * 1024);
                    auto hits = Helpers::MatchYaraSignatures(bytes.data(), bytes.size());
                    for (size_t k = 0; k < hits.size(); ++k) {
                        if (k > 0) e.YaraHits += ", ";
                        e.YaraHits += hits[k];
                    }
                }
            } else {
                e.LastModified = "Deleted / Missing";
            }
            out.push_back(std::move(e));
        }
        RegCloseKey(hKey);
    }
}

static void ParseShimCache(std::vector<AmcacheEntry>& out, std::unordered_set<std::string>& seen) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\AppCompatCache", 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return;

    DWORD type = 0, sz = 0;
    if (RegQueryValueExW(hKey, L"AppCompatCache", nullptr, &type, nullptr, &sz) == ERROR_SUCCESS && sz > 0x34) {
        std::vector<uint8_t> buf(sz);
        if (RegQueryValueExW(hKey, L"AppCompatCache", nullptr, &type, buf.data(), &sz) == ERROR_SUCCESS) {
            size_t off = 0x34;
            if (sz > 0x34 && std::memcmp(buf.data() + 0x34, "10ts", 4) != 0 && sz > 0x30) {
                for (size_t s = 0; s + 4 < (std::min)(sz, DWORD(256)); ++s) {
                    if (std::memcmp(buf.data() + s, "10ts", 4) == 0) { off = s; break; }
                }
            }
            while (off + 16 <= buf.size() && out.size() < 4000) {
                if (std::memcmp(buf.data() + off, "10ts", 4) != 0) break;
                uint32_t dataSize = *reinterpret_cast<const uint32_t*>(buf.data() + off + 8);
                if (off + 12 + dataSize > buf.size()) break;
                if (dataSize > 16) {
                    uint16_t pathLen = *reinterpret_cast<const uint16_t*>(buf.data() + off + 12);
                    if (14 + pathLen <= dataSize && pathLen >= 4) {
                        std::wstring wp(reinterpret_cast<const wchar_t*>(buf.data() + off + 14), pathLen / 2);
                        std::string p = Helpers::WideToUtf8(wp);
                        if (p.rfind("SYSVOL\\", 0) == 0) p = "C:\\" + p.substr(7);
                        uint64_t modFt = 0;
                        if (14 + pathLen + 8 <= dataSize) {
                            std::memcpy(&modFt, buf.data() + off + 14 + pathLen, sizeof(uint64_t));
                        }
                        if (!p.empty() && seen.insert("sh|" + p).second) {
                            AmcacheEntry e;
                            e.Path = p;
                            size_t slash = p.find_last_of("\\/");
                            e.Name = (slash != std::string::npos) ? p.substr(slash + 1) : p;
                            e.Source = "Shimcache";
                            e.Timestamp = modFt;
                            e.LastModified = Helpers::FiletimeToStr(modFt);
                            e.ExistsOnDisk = Helpers::FileExistsUtf8(p);
                            if (e.ExistsOnDisk) e.IsSigned = Helpers::VerifyAuthenticode(p);
                            out.push_back(std::move(e));
                        }
                    }
                }
                off += 12 + dataSize;
            }
        }
    }
    RegCloseKey(hKey);
}

std::vector<AmcacheEntry> AmcacheParser::Parse(std::string& outStatus) {
    std::vector<AmcacheEntry> entries;
    std::unordered_set<std::string> seen;

    Helpers::EnablePrivilege(L"SeBackupPrivilege");
    Helpers::EnablePrivilege(L"SeRestorePrivilege");

    bool hiveLoaded = false;
    HKEY hRoot = nullptr;
    if (RegLoadAppKeyW(L"C:\\Windows\\AppCompat\\Programs\\Amcache.hve", &hRoot, KEY_READ, REG_PROCESS_APPKEY, 0) == ERROR_SUCCESS) {
        ParseAmcacheHiveRoot(hRoot, entries, seen);
        RegCloseKey(hRoot);
        hiveLoaded = true;
    } else {
        for (int idx = 1; idx <= 12; ++idx) {
            std::wstring vss = L"\\\\?\\GLOBALROOT\\Device\\HarddiskVolumeShadowCopy" + std::to_wstring(idx) +
                               L"\\Windows\\AppCompat\\Programs\\Amcache.hve";
            if (RegLoadAppKeyW(vss.c_str(), &hRoot, KEY_READ, REG_PROCESS_APPKEY, 0) == ERROR_SUCCESS) {
                ParseAmcacheHiveRoot(hRoot, entries, seen);
                RegCloseKey(hRoot);
                hiveLoaded = true;
                break;
            }
        }
    }

    ParseCompatAssistantStore(entries, seen);
    ParseShimCache(entries, seen);

    std::sort(entries.begin(), entries.end(), [](const AmcacheEntry& a, const AmcacheEntry& b) {
        if (a.YaraHits.empty() != b.YaraHits.empty()) return !a.YaraHits.empty();
        return a.Timestamp > b.Timestamp;
    });

    outStatus = std::string(hiveLoaded ? "Amcache.hve + " : "Amcache.hve locked; ") +
                "CompatStore + Shimcache (" + std::to_string(entries.size()) + " entries)";
    return entries;
}

}
