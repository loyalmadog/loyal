#include "JournalParser.h"
#include "ForensicHelpers.h"
#include <windows.h>
#include <winioctl.h>
#include <algorithm>
#include <cctype>
#include <deque>

namespace Parsers {

static std::string DecodeUsnReason(DWORD r) {
    std::string s;
    auto add = [&](DWORD flag, const char* name) {
        if (r & flag) {
            if (!s.empty()) s += " | ";
            s += name;
        }
    };
    add(USN_REASON_FILE_CREATE, "CREATE");
    add(USN_REASON_FILE_DELETE, "DELETE");
    add(USN_REASON_RENAME_OLD_NAME, "RENAME_OLD");
    add(USN_REASON_RENAME_NEW_NAME, "RENAME_NEW");
    add(USN_REASON_DATA_OVERWRITE, "OVERWRITE");
    add(USN_REASON_DATA_EXTEND, "EXTEND");
    add(USN_REASON_DATA_TRUNCATION, "TRUNCATE");
    add(USN_REASON_CLOSE, "CLOSE");
    if (s.empty()) {
        char buf[32];
        snprintf(buf, sizeof(buf), "0x%08X", static_cast<unsigned int>(r));
        s = buf;
    }
    return s;
}

static bool IsInterestingJournalFile(const std::string& name, DWORD reason) {
    if (reason & (USN_REASON_FILE_DELETE | USN_REASON_RENAME_OLD_NAME | USN_REASON_RENAME_NEW_NAME))
        return true;
    std::string low = name;
    for (auto& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    static const char* exts[] = { ".exe", ".dll", ".jar", ".pf", ".ps1", ".bat", ".cmd", ".vbs", ".msi", ".zip", ".rar", ".7z" };
    for (const char* ext : exts) {
        size_t el = strlen(ext);
        if (low.size() >= el && low.compare(low.size() - el, el, ext) == 0)
            return true;
    }
    return false;
}

std::vector<JournalEntry> JournalParser::Parse(std::string& outStatus) {
    std::deque<JournalEntry> ring;
    const size_t maxKeep = 2500;

    HANDLE hVol = CreateFileW(L"\\\\.\\C:", GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hVol == INVALID_HANDLE_VALUE) {
        outStatus = "Failed to open \\\\.\\C: (Administrator required)";
        return {};
    }

    USN_JOURNAL_DATA_V0 journal{};
    DWORD bytesRet = 0;
    if (!DeviceIoControl(hVol, FSCTL_QUERY_USN_JOURNAL, nullptr, 0, &journal, sizeof(journal), &bytesRet, nullptr)) {
        CloseHandle(hVol);
        outStatus = "FSCTL_QUERY_USN_JOURNAL failed";
        return {};
    }

    READ_USN_JOURNAL_DATA_V0 readData{};
    readData.StartUsn = journal.FirstUsn;
    readData.ReasonMask = 0xFFFFFFFF;
    readData.ReturnOnlyOnClose = FALSE;
    readData.Timeout = 0;
    readData.BytesToWaitFor = 0;
    readData.UsnJournalID = journal.UsnJournalID;

    std::vector<uint8_t> buffer(1024 * 1024);
    size_t scannedRecords = 0;
    const size_t maxScanRecords = 250000;

    while (scannedRecords < maxScanRecords) {
        DWORD outBytes = 0;
        if (!DeviceIoControl(hVol, FSCTL_READ_USN_JOURNAL, &readData, sizeof(readData),
            buffer.data(), static_cast<DWORD>(buffer.size()), &outBytes, nullptr)) {
            break;
        }
        if (outBytes <= sizeof(USN)) break;

        USN nextUsn = *reinterpret_cast<USN*>(buffer.data());
        DWORD offset = sizeof(USN);
        while (offset + sizeof(USN_RECORD_V2) <= outBytes) {
            auto* rec = reinterpret_cast<USN_RECORD_V2*>(buffer.data() + offset);
            if (rec->RecordLength == 0 || offset + rec->RecordLength > outBytes) break;
            ++scannedRecords;

            if (rec->MajorVersion == 2 && rec->FileNameLength > 0) {
                std::wstring fnW(reinterpret_cast<const wchar_t*>(reinterpret_cast<uint8_t*>(rec) + rec->FileNameOffset),
                    rec->FileNameLength / sizeof(wchar_t));
                std::string fn = Helpers::WideToUtf8(fnW);
                if (IsInterestingJournalFile(fn, rec->Reason)) {
                    JournalEntry je;
                    je.FileName = std::move(fn);
                    je.Reason = DecodeUsnReason(rec->Reason);
                    je.TimeRaw = static_cast<uint64_t>(rec->TimeStamp.QuadPart);
                    je.Timestamp = Helpers::FiletimeToStr(je.TimeRaw);
                    je.Usn = static_cast<uint64_t>(rec->Usn);
                    je.IsDeletion = (rec->Reason & USN_REASON_FILE_DELETE) != 0;
                    je.IsRename = (rec->Reason & (USN_REASON_RENAME_OLD_NAME | USN_REASON_RENAME_NEW_NAME)) != 0;
                    if (ring.size() >= maxKeep) ring.pop_front();
                    ring.push_back(std::move(je));
                }
            }
            offset += rec->RecordLength;
        }

        if (nextUsn <= readData.StartUsn) break;
        readData.StartUsn = nextUsn;
    }

    CloseHandle(hVol);

    std::vector<JournalEntry> out(ring.rbegin(), ring.rend());
    outStatus = "Scanned " + std::to_string(scannedRecords) + " USN records, kept latest " + std::to_string(out.size());
    return out;
}

}
