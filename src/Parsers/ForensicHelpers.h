#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <windows.h>

namespace Parsers::Helpers {
    std::string WideToUtf8(const std::wstring& w);
    std::wstring Utf8ToWide(const std::string& s);
    std::string FiletimeToStr(uint64_t ft);
    std::string FormatByteSize(uint64_t bytes);
    bool EnablePrivilege(LPCWSTR privilegeName);
    bool VerifyAuthenticode(const std::string& filePath);
    bool FileExistsUtf8(const std::string& path);
    std::vector<uint8_t> ReadFileBytes(const std::wstring& path, size_t maxBytes = 64 * 1024 * 1024);
    std::vector<uint8_t> DecompressPrefetchBuffer(const std::vector<uint8_t>& raw);
    std::vector<std::string> ExtractPrefetchStrings(const std::vector<uint8_t>& pfBuf);
    std::string ResolveVolumePath(const std::string& path);
    std::vector<std::string> MatchYaraSignatures(const uint8_t* data, size_t size);
    std::string ComputeSha256(const std::string& filePath);
}
