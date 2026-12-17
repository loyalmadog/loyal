#include <windows.h>
#include <dwmapi.h>
#include <d3d11.h>
#include <commdlg.h>
#include <shellapi.h>
#include <tchar.h>
#include <urlmon.h>

#include "imgui.h"
#include "imgui_internal.h"
#include "backends/imgui_impl_win32.h"
#include "backends/imgui_impl_dx11.h"

#include "spdlog/spdlog.h"
#include "spdlog/sinks/basic_file_sink.h"

#include "UI/Theme.h"
#include "UI/TextureManager.h"
#include "Parsers/BAMParser.h"
#include "Parsers/PrefetchParser.h"
#include "Parsers/ServicesParser.h"
#include "Parsers/USBParser.h"
#include "Parsers/AmcacheParser.h"
#include "Parsers/JournalParser.h"
#include "Parsers/JARParser.h"
#include "Parsers/PFTraceParser.h"
#include "Parsers/InjGenParser.h"
#include "Parsers/DPSAnalyzer.h"
#include "Parsers/UserAssistParser.h"
#include "Parsers/StringsParser.h"
#include "font_inter.h"
#include "font_inter_semibold.h"
#include "scripts_embedded.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "urlmon.lib")
#pragma comment(lib, "dwmapi.lib")

static ID3D11Device*           g_pd3dDevice = nullptr;
static ID3D11DeviceContext*    g_pd3dDeviceContext = nullptr;
static IDXGISwapChain*         g_pSwapChain = nullptr;
static ID3D11RenderTargetView* g_mainRenderTargetView = nullptr;

bool CreateDeviceD3D(HWND hWnd);
void CleanupDeviceD3D();
void CreateRenderTarget();
void CleanupRenderTarget();
LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

static std::string WriteScriptToTemp(const char* scriptContent, const char* scriptName) {
    char tempDir[MAX_PATH];
    GetTempPathA(MAX_PATH, tempDir);
    std::string path = std::string(tempDir) + scriptName;
    FILE* f = fopen(path.c_str(), "wb");
    if (f) {
        fputs(scriptContent, f);
        fclose(f);
    }
    return path;
}

static std::string GetTempFilePath(const char* fileName) {
    char tempDir[MAX_PATH];
    GetTempPathA(MAX_PATH, tempDir);
    return std::string(tempDir) + fileName;
}

static bool ContainsInsensitive(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    auto it = std::search(
        haystack.begin(), haystack.end(),
        needle.begin(), needle.end(),
        [](unsigned char a, unsigned char b) {
            return std::tolower(a) == std::tolower(b);
        }
    );
    return it != haystack.end();
}

static void OpenInExplorer(const std::string& path) {
    if (path.empty()) return;
    std::string args = "/select,\"" + path + "\"";
    ShellExecuteA(NULL, "open", "explorer.exe", args.c_str(), NULL, SW_SHOWNORMAL);
}

static bool FileExistsA(const char* path) {
    return GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES;
}

static std::string BrowseForFile(HWND owner) {
    char fileBuf[MAX_PATH]{};
    OPENFILENAMEA ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = "Executables & Libraries\0*.exe;*.dll;*.jar;*.sys;*.ps1\0All Files\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (GetOpenFileNameA(&ofn)) return std::string(fileBuf);
    return "";
}

static uint64_t GetBootFileTime() {
    ULONGLONG uptimeMs = GetTickCount64();
    FILETIME nowFt;
    GetSystemTimeAsFileTime(&nowFt);
    ULARGE_INTEGER now;
    now.LowPart = nowFt.dwLowDateTime;
    now.HighPart = nowFt.dwHighDateTime;
    return now.QuadPart - (uptimeMs * 10000ULL);
}

static void FormatBootAndUptime(char* bootBuf, size_t bootLen, char* uptimeBuf, size_t upLen) {
    ULONGLONG uptimeMs = GetTickCount64();
    ULONGLONG totalSec = uptimeMs / 1000ULL;
    ULONGLONG days = totalSec / 86400ULL;
    ULONGLONG hours = (totalSec % 86400ULL) / 3600ULL;
    ULONGLONG mins = (totalSec % 3600ULL) / 60ULL;
    if (days > 0)
        snprintf(uptimeBuf, upLen, "%llud %lluh %llum", days, hours, mins);
    else
        snprintf(uptimeBuf, upLen, "%lluh %llum", hours, mins);

    uint64_t bootRaw = GetBootFileTime();
    FILETIME bootFt;
    bootFt.dwLowDateTime = (DWORD)(bootRaw & 0xFFFFFFFFULL);
    bootFt.dwHighDateTime = (DWORD)(bootRaw >> 32);
    SYSTEMTIME stUTC, stLocal;
    FileTimeToSystemTime(&bootFt, &stUTC);
    SystemTimeToTzSpecificLocalTime(NULL, &stUTC, &stLocal);
    snprintf(bootBuf, bootLen, "%02d/%02d/%04d at %02d:%02d:%02d",
        stLocal.wDay, stLocal.wMonth, stLocal.wYear, stLocal.wHour, stLocal.wMinute, stLocal.wSecond);
}

static std::vector<std::string> ReadTextFileLines(const std::string& path) {
    std::vector<std::string> lines;
    std::ifstream ifs(path);
    if (!ifs.is_open()) return lines;
    std::string line;
    while (std::getline(ifs, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    return lines;
}

static void EnableDwmStyling(HWND hwnd) {
    const DWORD DWMWA_WINDOW_CORNER_PREFERENCE_VAL = 33;
    const DWORD DWMWA_BORDER_COLOR_VAL = 34;
    DWORD cornerPref = 2;
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE_VAL, &cornerPref, sizeof(cornerPref));
    COLORREF borderCol = RGB(148, 156, 174);
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR_VAL, &borderCol, sizeof(borderCol));
}

static bool DrawModuleGridCard(const char* title, const char* desc, float w, float h, float tabAlpha) {
    static std::map<ImGuiID, float> cardHover;

    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;

    ImVec2 pMin = window->DC.CursorPos;
    ImVec2 pMax(pMin.x + w, pMin.y + h);

    const ImGuiID id = window->GetID(title);
    const ImRect bb(pMin, pMax);
    ImGui::ItemSize(ImVec2(w, h));
    if (!ImGui::ItemAdd(bb, id)) return false;

    bool hovered = false, held = false;
    bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held, 0);

    float& hovT = cardHover[id];
    hovT = ImClamp(hovT + 5.5f * ImGui::GetIO().DeltaTime * (hovered ? 1.0f : -1.0f), 0.0f, 1.0f);

    ImDrawList* dl = window->DrawList;
    int bgAlpha = hovered ? 236 : 204;
    dl->AddRectFilled(pMin, pMax, IM_COL32(255, 255, 255, static_cast<int>(bgAlpha * tabAlpha)), 14.0f);
    dl->AddRect(pMin, pMax, IM_COL32(148, 156, 174, static_cast<int>(235.0f * tabAlpha)), 14.0f, 0, 1.5f);
    if (hovT > 0.01f) {
        dl->AddRect(pMin, pMax, UI::AccentCol(static_cast<int>(210.0f * hovT * tabAlpha)), 14.0f, 0, 1.8f);
    }

    ImFont* bf = UI::g_Fonts.Bold ? UI::g_Fonts.Bold : ImGui::GetFont();
    ImFont* sf = UI::g_Fonts.Small ? UI::g_Fonts.Small : ImGui::GetFont();

    dl->AddText(bf, bf->FontSize,
        ImVec2(pMin.x + 18.0f, pMin.y + 18.0f),
        hovered ? UI::AccentCol(static_cast<int>(255 * tabAlpha)) : IM_COL32(22, 24, 32, static_cast<int>(255 * tabAlpha)),
        title);

    dl->AddText(sf, sf->FontSize,
        ImVec2(pMin.x + 18.0f, pMin.y + 46.0f),
        IM_COL32(92, 98, 114, static_cast<int>(255 * tabAlpha)),
        desc, nullptr, w - 36.0f);

    return pressed;
}

int APIENTRY wWinMain(_In_ HINSTANCE hInstance, _In_opt_ HINSTANCE hPrevInstance, _In_ LPWSTR lpCmdLine, _In_ int nCmdShow) {
    (void)hPrevInstance;
    (void)lpCmdLine;
    (void)nCmdShow;

    auto logger = spdlog::basic_logger_mt("Loyal", "loyal.log");
    spdlog::set_default_logger(logger);
    spdlog::info("SStool started.");

    WNDCLASSEXW wc = {
        sizeof(wc), CS_CLASSDC, WndProc, 0L, 0L, hInstance,
        nullptr, nullptr, nullptr, nullptr, L"SStoolWindowClass", nullptr
    };
    ::RegisterClassExW(&wc);

    int winWidth = 1160;
    int winHeight = 700;
    HWND hwnd = ::CreateWindowExW(
        0,
        wc.lpszClassName,
        L"SStool",
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX,
        (GetSystemMetrics(SM_CXSCREEN) - winWidth) / 2,
        (GetSystemMetrics(SM_CYSCREEN) - winHeight) / 2,
        winWidth, winHeight,
        nullptr, nullptr, wc.hInstance, nullptr
    );

    EnableDwmStyling(hwnd);

    if (!CreateDeviceD3D(hwnd)) {
        CleanupDeviceD3D();
        ::UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    ::ShowWindow(hwnd, SW_SHOWDEFAULT);
    ::UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.IniFilename = nullptr;

    ImFontConfig regCfg;
    regCfg.FontDataOwnedByAtlas = false;
    regCfg.OversampleH = 4;
    regCfg.OversampleV = 4;

    ImFontConfig boldCfg;
    boldCfg.FontDataOwnedByAtlas = false;
    boldCfg.OversampleH = 4;
    boldCfg.OversampleV = 4;

    UI::g_Fonts.Regular = io.Fonts->AddFontFromMemoryTTF((void*)g_FontInterData, (int)g_FontInterSize, 15.0f, &regCfg);
    UI::g_Fonts.Small   = io.Fonts->AddFontFromMemoryTTF((void*)g_FontInterData, (int)g_FontInterSize, 13.0f, &regCfg);
    UI::g_Fonts.Bold    = io.Fonts->AddFontFromMemoryTTF((void*)g_FontInterSemiBoldData, (int)g_FontInterSemiBoldSize, 15.0f, &boldCfg);
    UI::g_Fonts.Title   = io.Fonts->AddFontFromMemoryTTF((void*)g_FontInterSemiBoldData, (int)g_FontInterSemiBoldSize, 20.0f, &boldCfg);
    UI::g_Fonts.Hero    = io.Fonts->AddFontFromMemoryTTF((void*)g_FontInterSemiBoldData, (int)g_FontInterSemiBoldSize, 26.0f, &boldCfg);
    io.FontDefault      = UI::g_Fonts.Regular;

    std::string filelessScriptPath = WriteScriptToTemp(g_FilelessScript, "loyal_fileless.ps1");
    std::string usnScriptPath      = WriteScriptToTemp(g_USNCheckScript, "loyal_usn.ps1");
    std::string filelessReportPath = GetTempFilePath("Fileless_Scan_Results.txt");

    UI::ApplyWhiteRoomTheme(1.0f);

    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_pd3dDevice, g_pd3dDeviceContext);
    UI::TextureManager::Initialize(g_pd3dDevice);

    bool appliedTopMost = false;
    std::mutex dataMutex;

    std::vector<Parsers::BAMEntry> bamEntries;
    std::atomic<bool> bamLoaded(false), isParsingBAM(false);
    Parsers::BAMEntry selectedBAMCopy;
    bool hasSelectedBAM = false, bamFilterNotSigned = false, bamFilterRunning = false;
    char bamSearch[256] = "";

    std::vector<Parsers::PrefetchEntry> prefetchEntries;
    std::atomic<bool> prefetchLoaded(false), isParsingPrefetch(false);
    Parsers::PrefetchEntry selectedPrefetchCopy;
    bool hasSelectedPrefetch = false, pfFilterInInstance = false, pfFilterUnsigned = false, pfFilterNotFound = false;
    char pfSearch[256] = "";

    std::vector<Parsers::USBEntry> usbEntries;
    std::atomic<bool> usbLoaded(false), isParsingUSB(false);
    Parsers::USBEntry selectedUSBCopy;
    bool hasSelectedUSB = false;
    int usbFilter = 0;
    char usbSearch[256] = "";

    std::vector<Parsers::AmcacheEntry> amcacheEntries;
    std::atomic<bool> amcacheLoaded(false), isParsingAmcache(false);
    std::string amcacheStatus;
    bool amcacheUnsignedOnly = false, amcacheYaraOnly = false;
    char amcacheSearch[256] = "";

    std::vector<Parsers::JournalEntry> journalEntries;
    std::atomic<bool> journalLoaded(false), isParsingJournal(false);
    std::string journalStatus;
    bool journalDelOnly = false, journalRenameOnly = false;
    char journalSearch[256] = "";

    std::vector<Parsers::JAREntry> jarEntries;
    std::atomic<bool> jarLoaded(false), isParsingJar(false);
    std::string jarStatus;
    bool jarSuspiciousOnly = false;
    char jarSearch[256] = "";

    std::vector<Parsers::PFTraceEntry> pfTraceEntries;
    std::atomic<bool> pfTraceLoaded(false), isParsingPFTrace(false);
    std::string pfTraceStatus;
    bool pfTraceSuspiciousOnly = false;
    char pfTraceSearch[256] = "";

    std::vector<Parsers::InjGenEntry> injGenEntries;
    std::atomic<bool> injGenLoaded(false), isScanningInjGen(false);
    std::string injGenStatus;
    char injGenSearch[256] = "";

    std::vector<Parsers::DPSEntry> dpsEntries;
    std::atomic<bool> dpsLoaded(false), isScanningDPS(false);
    unsigned long dpsPid = 0;
    std::string dpsStatus;
    char dpsSearch[256] = "";

    std::vector<Parsers::UserAssistEntry> uaEntries;
    std::atomic<bool> uaLoaded(false), isParsingUA(false);
    bool uaUnsignedOnly = false;
    char uaSearch[256] = "";

    std::vector<Parsers::ProcessItem> procList;
    int selectedProcIdx = 0;
    int stringsMode = 0;
    char stringsFilePath[512] = "";
    char stringsCustomQuery[256] = "";
    std::vector<Parsers::StringMatchEntry> stringMatches;
    std::atomic<bool> stringsLoaded(false), isScanningStrings(false);
    std::string stringsStatus;

    std::vector<Parsers::ServiceEntry> servicesEntries;
    std::atomic<bool> servicesLoaded(false), isParsingServices(false);
    int servicesStatusFilter = 0;
    char servicesSearch[256] = "";

    std::vector<std::string> filelessReportLines;
    bool filelessReportChecked = false;

    std::atomic<bool> isDownloading(false);
    std::string downloadingToolName;

    std::string toastText;
    double toastUntil = 0.0;
    auto TriggerToast = [&](const std::string& msg) {
        if (msg.empty()) return;
        toastText = msg;
        toastUntil = ImGui::GetTime() + 2.5;
    };

    auto StartBAMParse = [&]() {
        if (isParsingBAM.exchange(true)) return;
        std::thread([&]() {
            auto r = Parsers::BAMParser::Parse();
            { std::lock_guard<std::mutex> lk(dataMutex); bamEntries = std::move(r); }
            bamLoaded = true; isParsingBAM = false; TriggerToast("BAM parsed");
        }).detach();
    };
    auto StartPrefetchParse = [&]() {
        if (isParsingPrefetch.exchange(true)) return;
        std::thread([&]() {
            auto r = Parsers::PrefetchParser::Parse();
            { std::lock_guard<std::mutex> lk(dataMutex); prefetchEntries = std::move(r); }
            prefetchLoaded = true; isParsingPrefetch = false; TriggerToast("Prefetch parsed");
        }).detach();
    };
    auto StartUSBParse = [&]() {
        if (isParsingUSB.exchange(true)) return;
        std::thread([&]() {
            auto r = Parsers::USBParser::Parse();
            { std::lock_guard<std::mutex> lk(dataMutex); usbEntries = std::move(r); }
            usbLoaded = true; isParsingUSB = false; TriggerToast("USB history updated");
        }).detach();
    };
    auto StartAmcacheParse = [&]() {
        if (isParsingAmcache.exchange(true)) return;
        std::thread([&]() {
            std::string st;
            auto r = Parsers::AmcacheParser::Parse(st);
            { std::lock_guard<std::mutex> lk(dataMutex); amcacheEntries = std::move(r); amcacheStatus = st; }
            amcacheLoaded = true; isParsingAmcache = false; TriggerToast("Amcache parsed");
        }).detach();
    };
    auto StartJournalParse = [&]() {
        if (isParsingJournal.exchange(true)) return;
        std::thread([&]() {
            std::string st;
            auto r = Parsers::JournalParser::Parse(st);
            { std::lock_guard<std::mutex> lk(dataMutex); journalEntries = std::move(r); journalStatus = st; }
            journalLoaded = true; isParsingJournal = false; TriggerToast("USN Journal parsed");
        }).detach();
    };
    auto StartJarParse = [&]() {
        if (isParsingJar.exchange(true)) return;
        std::thread([&]() {
            std::string st;
            auto r = Parsers::JARParser::Parse(st);
            { std::lock_guard<std::mutex> lk(dataMutex); jarEntries = std::move(r); jarStatus = st; }
            jarLoaded = true; isParsingJar = false; TriggerToast("JAR scan complete");
        }).detach();
    };
    auto StartPFTraceParse = [&]() {
        if (isParsingPFTrace.exchange(true)) return;
        std::thread([&]() {
            std::string st;
            auto r = Parsers::PFTraceParser::Parse(st);
            { std::lock_guard<std::mutex> lk(dataMutex); pfTraceEntries = std::move(r); pfTraceStatus = st; }
            pfTraceLoaded = true; isParsingPFTrace = false; TriggerToast("PFTrace parsed");
        }).detach();
    };
    auto StartInjGenScan = [&]() {
        if (isScanningInjGen.exchange(true)) return;
        std::thread([&]() {
            std::string st;
            auto r = Parsers::InjGenParser::Scan(st);
            { std::lock_guard<std::mutex> lk(dataMutex); injGenEntries = std::move(r); injGenStatus = st; }
            injGenLoaded = true; isScanningInjGen = false; TriggerToast("InjGen scan complete");
        }).detach();
    };
    auto StartDPSScan = [&]() {
        if (isScanningDPS.exchange(true)) return;
        std::thread([&]() {
            unsigned long pid = 0; std::string st;
            auto r = Parsers::DPSAnalyzer::Parse(pid, st);
            { std::lock_guard<std::mutex> lk(dataMutex); dpsEntries = std::move(r); dpsPid = pid; dpsStatus = st; }
            dpsLoaded = true; isScanningDPS = false; TriggerToast("DPS analysis complete");
        }).detach();
    };
    auto StartUAParse = [&]() {
        if (isParsingUA.exchange(true)) return;
        std::thread([&]() {
            auto r = Parsers::UserAssistParser::Parse();
            { std::lock_guard<std::mutex> lk(dataMutex); uaEntries = std::move(r); }
            uaLoaded = true; isParsingUA = false; TriggerToast("UserAssist parsed");
        }).detach();
    };
    auto StartServicesParse = [&]() {
        if (isParsingServices.exchange(true)) return;
        std::thread([&]() {
            auto r = Parsers::ServicesParser::Parse();
            { std::lock_guard<std::mutex> lk(dataMutex); servicesEntries = std::move(r); }
            servicesLoaded = true; isParsingServices = false; TriggerToast("Services queried");
        }).detach();
    };

    enum ToolId {
        TOOL_GRID = 0,
        TOOL_PREFETCH,
        TOOL_BAM,
        TOOL_AMCACHE,
        TOOL_JOURNAL,
        TOOL_USN_CHECK,
        TOOL_FILELESS,
        TOOL_JAR,
        TOOL_PFTRACE,
        TOOL_INJGEN,
        TOOL_DPS,
        TOOL_USB,
        TOOL_USERASSIST,
        TOOL_STRINGS,
        TOOL_UTILITIES
    };

    enum TabId { TAB_TOOLS = 0, TAB_SERVICES = 1, TAB_THEME = 2 };
    static const char* kTabLabels[3] = { "Tools", "Services", "Theme" };

    int   activeTab   = TAB_TOOLS;
    int   activeTool  = TOOL_GRID;
    float tabAnim     = 1.0f;
    float tabDir      = 1.0f;
    bool  indInit     = false;
    float indicatorX  = 0.0f;
    float indicatorW  = 0.0f;

    auto SwitchTab = [&](int nextTab) {
        if (nextTab == activeTab) return;
        tabDir = (nextTab > activeTab) ? 1.0f : -1.0f;
        activeTab = nextTab;
        tabAnim = 0.0f;
        if (nextTab == TAB_SERVICES && !servicesLoaded && !isParsingServices) StartServicesParse();
    };

    auto OpenTool = [&](int toolId) {
        activeTool = toolId;
        if (toolId == TOOL_BAM && !bamLoaded && !isParsingBAM) StartBAMParse();
        if (toolId == TOOL_PREFETCH && !prefetchLoaded && !isParsingPrefetch) StartPrefetchParse();
        if (toolId == TOOL_AMCACHE && !amcacheLoaded && !isParsingAmcache) StartAmcacheParse();
        if (toolId == TOOL_JOURNAL && !journalLoaded && !isParsingJournal) StartJournalParse();
        if (toolId == TOOL_FILELESS) { filelessReportLines = ReadTextFileLines(filelessReportPath); filelessReportChecked = true; }
        if (toolId == TOOL_JAR && !jarLoaded && !isParsingJar) StartJarParse();
        if (toolId == TOOL_PFTRACE && !pfTraceLoaded && !isParsingPFTrace) StartPFTraceParse();
        if (toolId == TOOL_INJGEN && !injGenLoaded && !isScanningInjGen) StartInjGenScan();
        if (toolId == TOOL_DPS && !dpsLoaded && !isScanningDPS) StartDPSScan();
        if (toolId == TOOL_USB && !usbLoaded && !isParsingUSB) StartUSBParse();
        if (toolId == TOOL_USERASSIST && !uaLoaded && !isParsingUA) StartUAParse();
        if (toolId == TOOL_STRINGS && procList.empty()) procList = Parsers::StringsParser::ListProcesses();
    };

    bool done = false;
    while (!done) {
        MSG msg;
        while (::PeekMessage(&msg, nullptr, 0U, 0U, PM_REMOVE)) {
            ::TranslateMessage(&msg);
            ::DispatchMessage(&msg);
            if (msg.message == WM_QUIT)
                done = true;
        }
        if (done) break;

        if (UI::g_Theme.AlwaysOnTop != appliedTopMost) {
            appliedTopMost = UI::g_Theme.AlwaysOnTop;
            SetWindowPos(hwnd, appliedTopMost ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }

        if (UI::g_Theme.RainbowTheme) {
            float hue = std::fmod(static_cast<float>(ImGui::GetTime()) * 0.22f, 1.0f);
            float rr = 0.0f, rg = 0.0f, rb = 0.0f;
            ImGui::ColorConvertHSVtoRGB(hue, 0.82f, 0.86f, rr, rg, rb);
            UI::g_Theme.R = ImClamp(static_cast<int>(rr * 255.0f + 0.5f), 0, 255);
            UI::g_Theme.G = ImClamp(static_cast<int>(rg * 255.0f + 0.5f), 0, 255);
            UI::g_Theme.B = ImClamp(static_cast<int>(rb * 255.0f + 0.5f), 0, 255);
        }

        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();

        UI::ApplyWhiteRoomTheme(1.0f);

        char bootTimeStr[64], uptimeStr[64];
        FormatBootAndUptime(bootTimeStr, sizeof(bootTimeStr), uptimeStr, sizeof(uptimeStr));

        const float frameDt = ImClamp(io.DeltaTime, 0.001f, 0.05f);
        tabAnim = ImMin(1.0f, tabAnim + frameDt * 7.5f);
        const float invAnim  = 1.0f - tabAnim;
        const float tabEased = 1.0f - invAnim * invAnim * invAnim;

        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);
        ImGui::SetNextWindowBgAlpha(0.99f);

        ImGui::Begin("White Room", nullptr,
            ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings |
            ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse |
            ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollWithMouse);

        ImVec2 winPos  = ImGui::GetWindowPos();
        ImVec2 winSize = io.DisplaySize;
        ImDrawList* draw = ImGui::GetWindowDrawList();

        if (UI::g_Theme.AnimatedBg) {
            UI::DrawWhiteRoomBackground(draw, winPos, winSize, 1.0f);
        }

        const float headerH = 56.0f;
        const float footerH = 44.0f;

        draw->AddRectFilled(
            winPos,
            ImVec2(winPos.x + winSize.x, winPos.y + headerH),
            IM_COL32(236, 239, 246, 245)
        );
        draw->AddLine(
            ImVec2(winPos.x + 18.0f, winPos.y + headerH),
            ImVec2(winPos.x + winSize.x - 18.0f, winPos.y + headerH),
            UI::AccentCol(200), 2.0f
        );

        ImGui::PushFont(UI::g_Fonts.Title);
        ImGui::SetCursorPos(ImVec2(22.0f, 15.0f));
        ImGui::TextColored(ImColor(22, 24, 32, 255).Value, "SS");
        ImGui::SameLine(0.0f, 0.0f);
        ImGui::TextColored(UI::AccentVec4(), "tool");
        const float brandEndX = ImGui::GetItemRectMax().x - winPos.x;
        ImGui::PopFont();

        float tabX[3]{};
        float tabW[3]{};
        const float tabsStartX = ImMax(130.0f, brandEndX + 26.0f);
        const float tabGap     = 8.0f;
        {
            float curX = tabsStartX;
            for (int i = 0; i < 3; ++i) {
                float tw = ImGui::CalcTextSize(kTabLabels[i]).x + 36.0f;
                tabX[i] = curX;
                tabW[i] = tw;
                curX += tw + tabGap;
            }
        }

        if (!indInit) {
            indicatorX = tabX[activeTab];
            indicatorW = tabW[activeTab];
            indInit = true;
        }

        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ButtonTextAlign, ImVec2(0.5f, 0.5f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10.0f);
        for (int i = 0; i < 3; ++i) {
            const bool selected = (activeTab == i);
            ImGui::SetCursorPos(ImVec2(tabX[i], 10.0f));
            ImGui::PushStyleColor(ImGuiCol_Button, selected ? IM_COL32(255, 255, 255, 245) : IM_COL32(226, 230, 240, 235));
            ImGui::PushStyleColor(ImGuiCol_ButtonHovered, IM_COL32(255, 255, 255, 250));
            ImGui::PushStyleColor(ImGuiCol_Text, selected ? UI::AccentVec4() : ImColor(56, 62, 78, 255).Value);
            if (ImGui::Button(kTabLabels[i], ImVec2(tabW[i], 36.0f))) {
                SwitchTab(i);
            }
            ImGui::PopStyleColor(3);
        }
        ImGui::PopStyleVar(3);

        const float indLerp = 1.0f - std::exp(-22.0f * frameDt);
        indicatorX += (tabX[activeTab] - indicatorX) * indLerp;
        indicatorW += (tabW[activeTab] - indicatorW) * indLerp;
        draw->AddLine(
            ImVec2(winPos.x + indicatorX + 8.0f, winPos.y + 44.0f),
            ImVec2(winPos.x + indicatorX + indicatorW - 8.0f, winPos.y + 44.0f),
            UI::AccentCol(255), 2.6f
        );

        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(6.0f, 6.0f));
        ImGui::SetCursorPos(ImVec2(winSize.x - 196.0f, 11.0f));
        if (UI::AnimatedButton("Boot Time", ImVec2(96.0f, 34.0f))) {
            ImGui::OpenPopup("BootTimePopup");
        }
        UI::ShowTooltip("View system last boot time.");

        ImGui::SetCursorPos(ImVec2(winSize.x - 90.0f, 11.0f));
        if (UI::AnimatedButton("-", ImVec2(34.0f, 34.0f))) {
            ShowWindow(hwnd, SW_MINIMIZE);
        }

        ImGui::SetCursorPos(ImVec2(winSize.x - 48.0f, 11.0f));
        if (UI::AnimatedButton("X", ImVec2(34.0f, 34.0f), true)) {
            done = true;
        }
        ImGui::PopStyleVar();

        ImGui::SetCursorPos(ImVec2(0.0f, 0.0f));
        ImGui::InvisibleButton("##HeaderDrag", ImVec2(tabsStartX - 6.0f, headerH));
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
            ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
        } else if (ImGui::IsItemActive() && ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
            ReleaseCapture();
            SendMessageW(hwnd, WM_NCLBUTTONDOWN, HTCAPTION, 0);
        }

        const float padX        = 24.0f;
        const float bodyTop     = headerH + 16.0f;
        const float bodyBottom  = winSize.y - footerH - 12.0f;
        const float bodyH       = bodyBottom - bodyTop;
        const float fullW       = winSize.x - padX * 2.0f;
        const float slideOffset = (1.0f - tabEased) * 24.0f * tabDir;
        const float bodyX       = padX + slideOffset;
        const float tabAlpha    = 0.25f + 0.75f * tabEased;

        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, tabAlpha);
        ImGui::PushClipRect(
            ImVec2(winPos.x + padX - 4.0f, winPos.y + bodyTop - 4.0f),
            ImVec2(winPos.x + winSize.x - padX + 4.0f, winPos.y + bodyBottom + 4.0f),
            true
        );

        auto DrawToolBackBar = [&](const char* modName) {
            ImGui::SetCursorPos(ImVec2(bodyX, bodyTop));
            if (UI::AnimatedButton("< Back", ImVec2(88.0f, 36.0f))) {
                activeTool = TOOL_GRID;
            }
            ImGui::SetCursorPos(ImVec2(bodyX + 104.0f, bodyTop + 6.0f));
            ImGui::PushFont(UI::g_Fonts.Title);
            ImGui::TextColored(ImColor(22, 24, 32, 255).Value, "%s", modName);
            ImGui::PopFont();
        };

        if (activeTab == TAB_TOOLS) {
            if (activeTool == TOOL_GRID) {
                ImGui::SetCursorPos(ImVec2(bodyX, bodyTop));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##ToolsCardGrid", ImVec2(fullW, bodyH), false)) {
                    struct CardDef { const char* title; const char* desc; int toolId; };
                    static const CardDef cards[] = {
                        { "PrefetchView++",   "Parses prefetch extracting file info",       TOOL_PREFETCH },
                        { "BAMReveal",        "Parses BAM forensic artefact",               TOOL_BAM },
                        { "AmcacheParser",    "Parses AMCache with YARA + signatures",      TOOL_AMCACHE },
                        { "JournalParser",    "Parses NTFS USNJournal entries",             TOOL_JOURNAL },
                        { "CheckDeletedUSN",  "Compares USN timestamp vs boot time",        TOOL_USN_CHECK },
                        { "Fileless",         "Detect fileless via eventlog + memdump",     TOOL_FILELESS },
                        { "JARParser",        "Parses JAR prefetch, DcomLaunch strings, etc", TOOL_JAR },
                        { "PFTrace",          "Rundll32/Regsvr32 prefetch analysis",        TOOL_PFTRACE },
                        { "InjGen",           "Detects JNI/JVMTI memory injections",        TOOL_INJGEN },
                        { "DPS-Analyzer",     "Analyzes DPS memory",                        TOOL_DPS },
                        { "USBDetector",      "Detects USB device history",                 TOOL_USB },
                        { "UserAssistView",   "Parser UserAssist artifact",                 TOOL_USERASSIST },
                        { "StringsParser",    "Strings + YARA + signatures scanner",        TOOL_STRINGS },
                        { "External Tools",   "Everything Search & JournalTrace",           TOOL_UTILITIES }
                    };

                    const int cols    = 4;
                    const float gapX  = 14.0f;
                    const float gapY  = 14.0f;
                    const float availW = ImGui::GetContentRegionAvail().x - 6.0f;
                    const float cardW = (availW - gapX * (cols - 1)) / cols;
                    const float cardH = 112.0f;

                    for (int idx = 0; idx < static_cast<int>(sizeof(cards) / sizeof(cards[0])); ++idx) {
                        int r = idx / cols;
                        int c = idx % cols;
                        ImGui::SetCursorPos(ImVec2(c * (cardW + gapX), r * (cardH + gapY)));
                        if (DrawModuleGridCard(cards[idx].title, cards[idx].desc, cardW, cardH, tabAlpha)) {
                            OpenTool(cards[idx].toolId);
                        }
                    }
                }
                ImGui::EndChild();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_BAM) {
                DrawToolBackBar("BAMReveal");
                const float subTop = bodyTop + 46.0f;

                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton(isParsingBAM ? "Parsing..." : "Parse Again", ImVec2(142.0f, 36.0f), true)) StartBAMParse();
                ImGui::SetCursorPos(ImVec2(bodyX + 158.0f, subTop + 2.0f));
                UI::Toggle2("Not Signed Only", &bamFilterNotSigned);
                ImGui::SetCursorPos(ImVec2(bodyX + 324.0f, subTop + 2.0f));
                UI::Toggle2("Running Only", &bamFilterRunning);
                ImGui::SetCursorPos(ImVec2(bodyX + fullW - 280.0f, subTop));
                UI::SearchBox("bam_search", "Search executable or date...", bamSearch, sizeof(bamSearch), 280.0f);

                const float cardTop = subTop + 46.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);

                ImGui::SetCursorPos(ImVec2(bodyX + 12.0f, cardTop + 10.0f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##BAMScroll", ImVec2(fullW - 24.0f, bodyBottom - cardTop - 20.0f), false)) {
                    if (isParsingBAM && !bamLoaded) {
                        ImVec2 av = ImGui::GetContentRegionAvail();
                        UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(ImGui::GetCursorScreenPos().x + av.x * 0.5f, ImGui::GetCursorScreenPos().y + av.y * 0.5f), 14.0f, UI::AccentCol());
                    } else if (bamLoaded) {
                        std::lock_guard<std::mutex> lock(dataMutex);
                        std::string searchStr(bamSearch);
                        bool openPopup = false;
                        if (ImGui::BeginTable("BAMTable", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Sortable | ImGuiTableFlags_BordersInnerH, ImGui::GetContentRegionAvail())) {
                            ImGui::TableSetupScrollFreeze(0, 1);
                            ImGui::TableSetupColumn("Last Execution", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultSort, 165.0f, 0);
                            ImGui::TableSetupColumn("Executable Path", ImGuiTableColumnFlags_WidthStretch, 0.0f, 1);
                            ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 175.0f, 2);
                            ImGui::TableHeadersRow();
                            if (ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs()) {
                                if (specs->SpecsDirty) {
                                    std::sort(bamEntries.begin(), bamEntries.end(), [specs](const Parsers::BAMEntry& a, const Parsers::BAMEntry& b) {
                                        const auto* s = &specs->Specs[0];
                                        int d = 0;
                                        if (s->ColumnUserID == 0) d = (a.Timestamp < b.Timestamp) ? -1 : (a.Timestamp > b.Timestamp ? 1 : 0);
                                        else if (s->ColumnUserID == 1) d = _stricmp(a.ExecutablePath.c_str(), b.ExecutablePath.c_str());
                                        else d = (int)a.IsSigned - (int)b.IsSigned;
                                        return s->SortDirection == ImGuiSortDirection_Ascending ? d < 0 : d > 0;
                                    });
                                    specs->SpecsDirty = false;
                                }
                            }
                            for (size_t i = 0; i < bamEntries.size(); ++i) {
                                const auto& entry = bamEntries[i];
                                if (!ContainsInsensitive(entry.ExecutablePath, searchStr) && !ContainsInsensitive(entry.ExecutionTime, searchStr)) continue;
                                if (bamFilterNotSigned && entry.IsSigned) continue;
                                if (bamFilterRunning && !entry.IsRunning) continue;
                                ImGui::TableNextRow(0, 31.0f);
                                ImGui::TableSetColumnIndex(0);
                                ImGui::TextColored(UI::Light::Cobalt, "%s", entry.ExecutionTime.c_str());
                                ImGui::TableSetColumnIndex(1);
                                if (ID3D11ShaderResourceView* icon = UI::TextureManager::GetFileIcon(entry.ExecutablePath)) {
                                    ImGui::Image((void*)icon, ImVec2(16, 16)); ImGui::SameLine(0, 8.0f);
                                }
                                std::string selId = entry.ExecutablePath + "##bam" + std::to_string(i);
                                if (ImGui::Selectable(selId.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                                    if (io.KeyCtrl) { ImGui::SetClipboardText(entry.ExecutablePath.c_str()); TriggerToast("Path copied"); }
                                    else { selectedBAMCopy = entry; hasSelectedBAM = true; openPopup = true; }
                                }
                                if (ImGui::BeginPopupContextItem()) {
                                    if (ImGui::MenuItem("Copy Path")) { ImGui::SetClipboardText(entry.ExecutablePath.c_str()); TriggerToast("Path copied"); }
                                    if (ImGui::MenuItem("Open File Location")) OpenInExplorer(entry.ExecutablePath);
                                    ImGui::EndPopup();
                                }
                                ImGui::TableSetColumnIndex(2);
                                UI::DrawTableBadge(entry.IsSigned ? "Signed" : "Unsigned", entry.IsSigned ? UI::Light::Emerald : UI::Light::Crimson);
                                if (entry.IsRunning) { ImGui::SameLine(0, 6.0f); UI::DrawTableBadge("Running", UI::Light::Cobalt); }
                            }
                            ImGui::EndTable();
                        }
                        if (openPopup) ImGui::OpenPopup("BAMDetailPopup");
                        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f, 20.0f));
                        ImGui::SetNextWindowSize(ImVec2(560, 320), ImGuiCond_Always);
                        if (ImGui::BeginPopupModal("BAMDetailPopup", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
                            if (hasSelectedBAM) {
                                const auto& e = selectedBAMCopy;
                                ImGui::PushFont(UI::g_Fonts.Title); ImGui::TextColored(UI::AccentVec4(), "BAM Execution Details"); ImGui::PopFont();
                                ImGui::Dummy(ImVec2(0, 4.0f));
                                UI::DrawBadge(e.IsSigned ? "Signed (Microsoft)" : "Not Signed", e.IsSigned ? UI::Light::Emerald : UI::Light::Crimson);
                                ImGui::SameLine(0, 8.0f);
                                UI::DrawBadge(e.IsRunning ? "Active Process" : "Not Running", e.IsRunning ? UI::Light::Cobalt : UI::Light::Slate);
                                ImGui::Dummy(ImVec2(0, 10.0f)); ImGui::Separator(); ImGui::Dummy(ImVec2(0, 10.0f));
                                auto InfoRow = [](const char* k, const char* v) {
                                    ImGui::TextColored(UI::Light::TextMuted, "%s", k); ImGui::SameLine(140.0f);
                                    ImGui::PushTextWrapPos(520.0f); ImGui::TextUnformatted(v && *v ? v : "-"); ImGui::PopTextWrapPos(); ImGui::Dummy(ImVec2(0, 4.0f));
                                };
                                InfoRow("Executable Path", e.ExecutablePath.c_str());
                                InfoRow("Last Execution", e.ExecutionTime.c_str());
                                InfoRow("User SID", e.SID.c_str());
                                ImGui::SetCursorPosY(262.0f);
                                if (UI::AnimatedButton("Copy Path", ImVec2(126.0f, 36.0f))) { ImGui::SetClipboardText(e.ExecutablePath.c_str()); TriggerToast("Path copied"); }
                                ImGui::SameLine(0, 10.0f);
                                if (UI::AnimatedButton("Open Folder", ImVec2(130.0f, 36.0f))) OpenInExplorer(e.ExecutablePath);
                                ImGui::SameLine(560.0f - 24.0f - 105.0f);
                                if (UI::AnimatedButton("Close", ImVec2(105.0f, 36.0f), true)) ImGui::CloseCurrentPopup();
                            }
                            ImGui::EndPopup();
                        }
                        ImGui::PopStyleVar();
                    }
                }
                ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_PREFETCH) {
                DrawToolBackBar("PrefetchView++");
                const float subTop = bodyTop + 46.0f;

                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton(isParsingPrefetch ? "Parsing..." : "Parse Again", ImVec2(142.0f, 36.0f), true)) StartPrefetchParse();
                ImGui::SetCursorPos(ImVec2(bodyX + 158.0f, subTop + 2.0f)); UI::Toggle2("Since Boot", &pfFilterInInstance);
                ImGui::SetCursorPos(ImVec2(bodyX + 292.0f, subTop + 2.0f)); UI::Toggle2("Unsigned", &pfFilterUnsigned);
                ImGui::SetCursorPos(ImVec2(bodyX + 418.0f, subTop + 2.0f)); UI::Toggle2("Not Found", &pfFilterNotFound);
                ImGui::SetCursorPos(ImVec2(bodyX + fullW - 280.0f, subTop));
                UI::SearchBox("pf_search", "Search executable or date...", pfSearch, sizeof(pfSearch), 280.0f);

                uint64_t bootTimestamp = pfFilterInInstance ? GetBootFileTime() : 0;
                const float cardTop = subTop + 46.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);

                ImGui::SetCursorPos(ImVec2(bodyX + 12.0f, cardTop + 10.0f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##PFScroll", ImVec2(fullW - 24.0f, bodyBottom - cardTop - 20.0f), false)) {
                    if (isParsingPrefetch && !prefetchLoaded) {
                        ImVec2 av = ImGui::GetContentRegionAvail();
                        UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(ImGui::GetCursorScreenPos().x + av.x * 0.5f, ImGui::GetCursorScreenPos().y + av.y * 0.5f), 14.0f, UI::AccentCol());
                    } else if (prefetchLoaded) {
                        std::lock_guard<std::mutex> lock(dataMutex);
                        std::string searchStr(pfSearch);
                        bool openPopup = false;
                        if (ImGui::BeginTable("PrefetchTable", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Sortable | ImGuiTableFlags_BordersInnerH, ImGui::GetContentRegionAvail())) {
                            ImGui::TableSetupScrollFreeze(0, 1);
                            ImGui::TableSetupColumn("Last Execution", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultSort, 165.0f, 0);
                            ImGui::TableSetupColumn("Executable", ImGuiTableColumnFlags_WidthStretch, 0.0f, 1);
                            ImGui::TableSetupColumn("Runs", ImGuiTableColumnFlags_WidthFixed, 65.0f, 2);
                            ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 130.0f, 3);
                            ImGui::TableHeadersRow();
                            if (ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs()) {
                                if (specs->SpecsDirty) {
                                    std::sort(prefetchEntries.begin(), prefetchEntries.end(), [specs](const Parsers::PrefetchEntry& a, const Parsers::PrefetchEntry& b) {
                                        const auto* s = &specs->Specs[0];
                                        int d = 0;
                                        if (s->ColumnUserID == 0) d = (a.LastRunTimestamp < b.LastRunTimestamp) ? -1 : (a.LastRunTimestamp > b.LastRunTimestamp ? 1 : 0);
                                        else if (s->ColumnUserID == 1) d = _stricmp(a.ExecutableName.c_str(), b.ExecutableName.c_str());
                                        else if (s->ColumnUserID == 2) d = (int)a.RunHistory.size() - (int)b.RunHistory.size();
                                        else d = (int)a.ExistsOnDisk - (int)b.ExistsOnDisk;
                                        return s->SortDirection == ImGuiSortDirection_Ascending ? d < 0 : d > 0;
                                    });
                                    specs->SpecsDirty = false;
                                }
                            }
                            for (size_t i = 0; i < prefetchEntries.size(); ++i) {
                                const auto& entry = prefetchEntries[i];
                                if (!ContainsInsensitive(entry.ExecutableName, searchStr) && !ContainsInsensitive(entry.ResolvedPath, searchStr) && !ContainsInsensitive(entry.LastRunTime, searchStr)) continue;
                                if (pfFilterInInstance && entry.LastRunTimestamp < bootTimestamp) continue;
                                if (pfFilterNotFound && entry.ExistsOnDisk) continue;
                                if (pfFilterUnsigned && (!entry.ExistsOnDisk || entry.IsSigned)) continue;
                                ImGui::TableNextRow(0, 31.0f);
                                ImGui::TableSetColumnIndex(0); ImGui::TextColored(UI::Light::Cobalt, "%s", entry.LastRunTime.c_str());
                                ImGui::TableSetColumnIndex(1);
                                if (entry.ExistsOnDisk && !entry.ResolvedPath.empty()) {
                                    if (ID3D11ShaderResourceView* icon = UI::TextureManager::GetFileIcon(entry.ResolvedPath)) { ImGui::Image((void*)icon, ImVec2(16, 16)); ImGui::SameLine(0, 8.0f); }
                                }
                                std::string selId = entry.ExecutableName + "##pf" + std::to_string(i);
                                if (ImGui::Selectable(selId.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                                    selectedPrefetchCopy = entry; hasSelectedPrefetch = true; openPopup = true;
                                }
                                if (ImGui::BeginPopupContextItem()) {
                                    if (entry.ExistsOnDisk && ImGui::MenuItem("Copy Resolved Path")) { ImGui::SetClipboardText(entry.ResolvedPath.c_str()); TriggerToast("Path copied"); }
                                    if (entry.ExistsOnDisk && ImGui::MenuItem("Open File Location")) OpenInExplorer(entry.ResolvedPath);
                                    ImGui::EndPopup();
                                }
                                ImGui::TableSetColumnIndex(2); ImGui::TextColored(UI::Light::TextSecondary, "%zu", entry.RunHistory.size());
                                ImGui::TableSetColumnIndex(3);
                                if (!entry.ExistsOnDisk) UI::DrawTableBadge("Missing", UI::Light::Slate);
                                else if (!entry.IsSigned) UI::DrawTableBadge("Unsigned", UI::Light::Crimson);
                                else UI::DrawTableBadge("Signed", UI::Light::Emerald);
                            }
                            ImGui::EndTable();
                        }
                        if (openPopup) ImGui::OpenPopup("PrefetchDetailPopup");
                        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f, 20.0f));
                        ImGui::SetNextWindowSize(ImVec2(560, 400), ImGuiCond_Always);
                        if (ImGui::BeginPopupModal("PrefetchDetailPopup", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
                            if (hasSelectedPrefetch) {
                                const auto& e = selectedPrefetchCopy;
                                ImGui::PushFont(UI::g_Fonts.Title); ImGui::TextColored(UI::AccentVec4(), "%s", e.ExecutableName.c_str()); ImGui::PopFont();
                                ImGui::Dummy(ImVec2(0, 4.0f));
                                if (!e.ExistsOnDisk) UI::DrawBadge("Not Found on Disk", UI::Light::Slate);
                                else UI::DrawBadge(e.IsSigned ? "Signed" : "Unsigned", e.IsSigned ? UI::Light::Emerald : UI::Light::Crimson);
                                ImGui::Dummy(ImVec2(0, 8.0f));
                                if (ImGui::BeginTabBar("PrefetchDetailTabs")) {
                                    if (ImGui::BeginTabItem("Details")) {
                                        ImGui::Dummy(ImVec2(0, 8.0f));
                                        auto Row = [](const char* k, const char* v) {
                                            ImGui::TextColored(UI::Light::TextMuted, "%s", k); ImGui::SameLine(135.0f);
                                            ImGui::PushTextWrapPos(520.0f); ImGui::TextUnformatted(v && *v ? v : "-"); ImGui::PopTextWrapPos();
                                        };
                                        Row("Prefetch File", e.PrefetchFile.c_str()); Row("PF Size", e.PfSize.c_str());
                                        Row("PF Created", e.PfCreated.c_str()); Row("PF Modified", e.PfModified.c_str());
                                        ImGui::Dummy(ImVec2(0, 8.0f)); ImGui::Separator(); ImGui::Dummy(ImVec2(0, 8.0f));
                                        if (e.ExistsOnDisk) {
                                            Row("Resolved Path", e.ResolvedPath.c_str()); Row("Exe Size", e.ExeSize.c_str());
                                            Row("Exe Created", e.ExeCreated.c_str()); Row("Exe Modified", e.ExeModified.c_str());
                                        } else ImGui::TextColored(UI::Light::TextMuted, "Executable could not be located on disk.");
                                        ImGui::EndTabItem();
                                    }
                                    if (ImGui::BeginTabItem("Execution History")) {
                                        ImGui::Dummy(ImVec2(0, 8.0f));
                                        ImGui::BeginChild("PFRunHist", ImVec2(0, 200.0f), false);
                                        for (size_t ri = 0; ri < e.RunHistory.size(); ++ri) {
                                            ImGui::TextColored(UI::AccentVec4(), "Run #%zu", ri + 1); ImGui::SameLine(95.0f);
                                            ImGui::TextUnformatted(e.RunHistory[ri].c_str());
                                        }
                                        ImGui::EndChild();
                                        ImGui::EndTabItem();
                                    }
                                    ImGui::EndTabBar();
                                }
                                ImGui::SetCursorPosY(342.0f);
                                if (e.ExistsOnDisk) {
                                    if (UI::AnimatedButton("Copy Path", ImVec2(126.0f, 36.0f))) { ImGui::SetClipboardText(e.ResolvedPath.c_str()); TriggerToast("Path copied"); }
                                    ImGui::SameLine(0, 10.0f);
                                    if (UI::AnimatedButton("Open Folder", ImVec2(130.0f, 36.0f))) OpenInExplorer(e.ResolvedPath);
                                }
                                ImGui::SameLine(560.0f - 24.0f - 105.0f);
                                if (UI::AnimatedButton("Close", ImVec2(105.0f, 36.0f), true)) ImGui::CloseCurrentPopup();
                            }
                            ImGui::EndPopup();
                        }
                        ImGui::PopStyleVar();
                    }
                }
                ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_AMCACHE) {
                DrawToolBackBar("AmcacheParser");
                const float subTop = bodyTop + 46.0f;

                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton(isParsingAmcache ? "Parsing..." : "Parse Amcache", ImVec2(150.0f, 36.0f), true)) StartAmcacheParse();
                ImGui::SetCursorPos(ImVec2(bodyX + 166.0f, subTop + 2.0f)); UI::Toggle2("Unsigned", &amcacheUnsignedOnly);
                ImGui::SetCursorPos(ImVec2(bodyX + 292.0f, subTop + 2.0f)); UI::Toggle2("YARA Hits", &amcacheYaraOnly);
                ImGui::SetCursorPos(ImVec2(bodyX + fullW - 280.0f, subTop));
                UI::SearchBox("am_search", "Search path, SHA1, publisher, YARA...", amcacheSearch, sizeof(amcacheSearch), 280.0f);

                const float cardTop = subTop + 46.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);

                ImGui::SetCursorPos(ImVec2(bodyX + 12.0f, cardTop + 10.0f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##AmcacheScroll", ImVec2(fullW - 24.0f, bodyBottom - cardTop - 20.0f), false)) {
                    if (isParsingAmcache && !amcacheLoaded) {
                        ImVec2 av = ImGui::GetContentRegionAvail();
                        UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(ImGui::GetCursorScreenPos().x + av.x * 0.5f, ImGui::GetCursorScreenPos().y + av.y * 0.5f), 14.0f, UI::AccentCol());
                    } else if (amcacheLoaded) {
                        std::lock_guard<std::mutex> lock(dataMutex);
                        ImGui::TextColored(UI::Light::TextMuted, "%s", amcacheStatus.c_str());
                        ImGui::Dummy(ImVec2(0, 4.0f));
                        std::string q(amcacheSearch);
                        if (ImGui::BeginTable("AmcacheTable", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH, ImGui::GetContentRegionAvail())) {
                            ImGui::TableSetupScrollFreeze(0, 1);
                            ImGui::TableSetupColumn("Timestamp", ImGuiTableColumnFlags_WidthFixed, 155.0f);
                            ImGui::TableSetupColumn("Path", ImGuiTableColumnFlags_WidthStretch);
                            ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthFixed, 100.0f);
                            ImGui::TableSetupColumn("YARA", ImGuiTableColumnFlags_WidthFixed, 150.0f);
                            ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 110.0f);
                            ImGui::TableHeadersRow();
                            for (size_t i = 0; i < amcacheEntries.size(); ++i) {
                                const auto& e = amcacheEntries[i];
                                if (amcacheUnsignedOnly && (!e.ExistsOnDisk || e.IsSigned)) continue;
                                if (amcacheYaraOnly && e.YaraHits.empty()) continue;
                                if (!ContainsInsensitive(e.Path, q) && !ContainsInsensitive(e.Name, q) && !ContainsInsensitive(e.Publisher, q) && !ContainsInsensitive(e.YaraHits, q)) continue;
                                ImGui::TableNextRow(0, 30.0f);
                                ImGui::TableSetColumnIndex(0); ImGui::TextColored(UI::Light::Cobalt, "%s", e.LastModified.c_str());
                                ImGui::TableSetColumnIndex(1);
                                std::string lbl = e.Path + "##am" + std::to_string(i);
                                if (ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                                    ImGui::SetClipboardText(e.Path.c_str()); TriggerToast("Path copied");
                                }
                                if (ImGui::BeginPopupContextItem()) {
                                    if (ImGui::MenuItem("Copy Path")) { ImGui::SetClipboardText(e.Path.c_str()); TriggerToast("Path copied"); }
                                    if (e.ExistsOnDisk && ImGui::MenuItem("Open File Location")) OpenInExplorer(e.Path);
                                    ImGui::EndPopup();
                                }
                                ImGui::TableSetColumnIndex(2); ImGui::TextColored(UI::Light::TextSecondary, "%s", e.Source.c_str());
                                ImGui::TableSetColumnIndex(3);
                                if (!e.YaraHits.empty()) UI::DrawTableBadge(e.YaraHits.c_str(), UI::Light::Crimson);
                                else ImGui::TextDisabled("Clean");
                                ImGui::TableSetColumnIndex(4);
                                if (!e.ExistsOnDisk) UI::DrawTableBadge("Missing", UI::Light::Slate);
                                else UI::DrawTableBadge(e.IsSigned ? "Signed" : "Unsigned", e.IsSigned ? UI::Light::Emerald : UI::Light::Crimson);
                            }
                            ImGui::EndTable();
                        }
                    }
                }
                ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_JOURNAL) {
                DrawToolBackBar("JournalParser");
                const float subTop = bodyTop + 46.0f;

                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton(isParsingJournal ? "Reading..." : "Read USN Journal", ImVec2(166.0f, 36.0f), true)) StartJournalParse();
                ImGui::SetCursorPos(ImVec2(bodyX + 182.0f, subTop + 2.0f)); UI::Toggle2("Deletions Only", &journalDelOnly);
                ImGui::SetCursorPos(ImVec2(bodyX + 332.0f, subTop + 2.0f)); UI::Toggle2("Renames Only", &journalRenameOnly);
                ImGui::SetCursorPos(ImVec2(bodyX + fullW - 280.0f, subTop));
                UI::SearchBox("jrn_search", "Search filename or reason...", journalSearch, sizeof(journalSearch), 280.0f);

                const float cardTop = subTop + 46.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);

                ImGui::SetCursorPos(ImVec2(bodyX + 12.0f, cardTop + 10.0f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##JournalScroll", ImVec2(fullW - 24.0f, bodyBottom - cardTop - 20.0f), false)) {
                    if (isParsingJournal && !journalLoaded) {
                        ImVec2 av = ImGui::GetContentRegionAvail();
                        UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(ImGui::GetCursorScreenPos().x + av.x * 0.5f, ImGui::GetCursorScreenPos().y + av.y * 0.5f), 14.0f, UI::AccentCol());
                    } else if (journalLoaded) {
                        std::lock_guard<std::mutex> lock(dataMutex);
                        ImGui::TextColored(UI::Light::TextMuted, "%s", journalStatus.c_str());
                        ImGui::Dummy(ImVec2(0, 4.0f));
                        std::string q(journalSearch);
                        if (ImGui::BeginTable("JournalTable", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH, ImGui::GetContentRegionAvail())) {
                            ImGui::TableSetupScrollFreeze(0, 1);
                            ImGui::TableSetupColumn("Timestamp", ImGuiTableColumnFlags_WidthFixed, 165.0f);
                            ImGui::TableSetupColumn("File Name", ImGuiTableColumnFlags_WidthStretch);
                            ImGui::TableSetupColumn("Reason", ImGuiTableColumnFlags_WidthFixed, 260.0f);
                            ImGui::TableHeadersRow();
                            for (size_t i = 0; i < journalEntries.size(); ++i) {
                                const auto& e = journalEntries[i];
                                if (journalDelOnly && !e.IsDeletion) continue;
                                if (journalRenameOnly && !e.IsRename) continue;
                                if (!ContainsInsensitive(e.FileName, q) && !ContainsInsensitive(e.Reason, q)) continue;
                                ImGui::TableNextRow(0, 30.0f);
                                ImGui::TableSetColumnIndex(0); ImGui::TextColored(UI::Light::Cobalt, "%s", e.Timestamp.c_str());
                                ImGui::TableSetColumnIndex(1);
                                std::string lbl = e.FileName + "##jrn" + std::to_string(i);
                                if (ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                                    ImGui::SetClipboardText(e.FileName.c_str()); TriggerToast("Filename copied");
                                }
                                ImGui::TableSetColumnIndex(2);
                                UI::DrawTableBadge(e.Reason.c_str(), e.IsDeletion ? UI::Light::Crimson : (e.IsRename ? UI::Light::Amber : UI::Light::Slate));
                            }
                            ImGui::EndTable();
                        }
                    }
                }
                ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_USN_CHECK) {
                DrawToolBackBar("CheckDeletedUSN");
                const float subTop = bodyTop + 46.0f;
                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton("Run USN Integrity Check", ImVec2(210.0f, 36.0f), true)) {
                    ShellExecuteA(NULL, "open", "cmd.exe", (std::string("/c powershell.exe -ExecutionPolicy Bypass -File \"") + usnScriptPath + "\"").c_str(), NULL, SW_SHOWNORMAL);
                }
                const float cardTop = subTop + 48.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + cardTop + 190.0f), tabAlpha, 14.0f);
                ImGui::SetCursorPos(ImVec2(bodyX + 22.0f, cardTop + 18.0f));
                ImGui::PushFont(UI::g_Fonts.Title); ImGui::TextColored(ImColor(22, 24, 32, 255).Value, "NTFS USN Journal Verification"); ImGui::PopFont();
                ImGui::SetCursorPos(ImVec2(bodyX + 22.0f, cardTop + 56.0f));
                ImGui::PushTextWrapPos(bodyX + fullW - 22.0f);
                ImGui::TextColored(UI::Light::TextSecondary,
                    "Inspects C:\\$Extend\\$UsnJrnl:$J creation timestamp and compares it against the last Windows boot time (%s).", bootTimeStr);
                ImGui::PopTextWrapPos();
                ImGui::SetCursorPos(ImVec2(bodyX + 22.0f, cardTop + 124.0f));
                UI::DrawBadge("Intact: Created Before Boot", UI::Light::Emerald); ImGui::SameLine(0, 10.0f);
                UI::DrawBadge("Suspicious: Recreated After Boot", UI::Light::Crimson);
            }
            else if (activeTool == TOOL_FILELESS) {
                DrawToolBackBar("Fileless & RAM Scanner");
                const float subTop = bodyTop + 46.0f;

                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton("Launch Live Scan", ImVec2(176.0f, 36.0f), true)) {
                    ShellExecuteA(NULL, "open", "cmd.exe", (std::string("/k powershell.exe -ExecutionPolicy Bypass -File \"") + filelessScriptPath + "\"").c_str(), NULL, SW_SHOWNORMAL);
                }
                ImGui::SetCursorPos(ImVec2(bodyX + 188.0f, subTop));
                if (UI::AnimatedButton("Reload Report", ImVec2(146.0f, 36.0f))) {
                    filelessReportLines = ReadTextFileLines(filelessReportPath);
                    filelessReportChecked = true;
                    TriggerToast(filelessReportLines.empty() ? "No report found yet" : "Report reloaded");
                }
                if (!filelessReportLines.empty()) {
                    ImGui::SetCursorPos(ImVec2(bodyX + 346.0f, subTop));
                    if (UI::AnimatedButton("Open TXT", ImVec2(116.0f, 36.0f))) ShellExecuteA(NULL, "open", filelessReportPath.c_str(), NULL, NULL, SW_SHOWNORMAL);
                }
                const float cardTop = subTop + 48.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);
                ImGui::SetCursorPos(ImVec2(bodyX + 18.0f, cardTop + 14.0f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##FilelessLog", ImVec2(fullW - 36.0f, bodyBottom - cardTop - 28.0f), false)) {
                    if (!filelessReportChecked || filelessReportLines.empty()) {
                        ImGui::TextColored(UI::Light::TextSecondary, "Click \"Launch Live Scan\" to scan EventLogs + RAM, then click \"Reload Report\".");
                    } else {
                        for (const auto& l : filelessReportLines) {
                            ImVec4 col = UI::Light::TextSecondary;
                            if (l.rfind("[!]", 0) == 0 || l.rfind("[#]", 0) == 0) col = UI::Light::Crimson;
                            else if (l.rfind("[+]", 0) == 0) col = UI::Light::Emerald;
                            else if (l.rfind("[", 0) == 0) col = UI::Light::Cobalt;
                            ImGui::TextColored(col, "%s", l.c_str());
                        }
                    }
                }
                ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_JAR) {
                DrawToolBackBar("JARParser");
                const float subTop = bodyTop + 46.0f;

                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton(isParsingJar ? "Scanning..." : "Scan JAR Traces", ImVec2(160.0f, 36.0f), true)) StartJarParse();
                ImGui::SetCursorPos(ImVec2(bodyX + 178.0f, subTop + 2.0f)); UI::Toggle2("Suspicious Only", &jarSuspiciousOnly);
                ImGui::SetCursorPos(ImVec2(bodyX + fullW - 280.0f, subTop));
                UI::SearchBox("jar_search", "Search .jar path or source...", jarSearch, sizeof(jarSearch), 280.0f);

                const float cardTop = subTop + 46.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);

                ImGui::SetCursorPos(ImVec2(bodyX + 12.0f, cardTop + 10.0f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##JarScroll", ImVec2(fullW - 24.0f, bodyBottom - cardTop - 20.0f), false)) {
                    if (isParsingJar && !jarLoaded) {
                        ImVec2 av = ImGui::GetContentRegionAvail();
                        UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(ImGui::GetCursorScreenPos().x + av.x * 0.5f, ImGui::GetCursorScreenPos().y + av.y * 0.5f), 14.0f, UI::AccentCol());
                    } else if (jarLoaded) {
                        std::lock_guard<std::mutex> lock(dataMutex);
                        ImGui::TextColored(UI::Light::TextMuted, "%s", jarStatus.c_str());
                        ImGui::Dummy(ImVec2(0, 4.0f));
                        std::string q(jarSearch);
                        if (ImGui::BeginTable("JarTable", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH, ImGui::GetContentRegionAvail())) {
                            ImGui::TableSetupScrollFreeze(0, 1);
                            ImGui::TableSetupColumn("Timestamp", ImGuiTableColumnFlags_WidthFixed, 155.0f);
                            ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthFixed, 165.0f);
                            ImGui::TableSetupColumn("Path / Memory String", ImGuiTableColumnFlags_WidthStretch);
                            ImGui::TableSetupColumn("Flags", ImGuiTableColumnFlags_WidthFixed, 140.0f);
                            ImGui::TableHeadersRow();
                            for (size_t i = 0; i < jarEntries.size(); ++i) {
                                const auto& e = jarEntries[i];
                                if (jarSuspiciousOnly && !e.IsSuspicious) continue;
                                if (!ContainsInsensitive(e.PathOrString, q) && !ContainsInsensitive(e.Source, q) && !ContainsInsensitive(e.YaraHits, q)) continue;
                                ImGui::TableNextRow(0, 30.0f);
                                ImGui::TableSetColumnIndex(0); ImGui::TextColored(UI::Light::Cobalt, "%s", e.Timestamp.c_str());
                                ImGui::TableSetColumnIndex(1); ImGui::TextColored(UI::Light::TextSecondary, "%s", e.Source.c_str());
                                ImGui::TableSetColumnIndex(2);
                                std::string lbl = e.PathOrString + "##jar" + std::to_string(i);
                                if (ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                                    ImGui::SetClipboardText(e.PathOrString.c_str()); TriggerToast("Copied");
                                }
                                ImGui::TableSetColumnIndex(3);
                                if (!e.YaraHits.empty()) UI::DrawTableBadge(e.YaraHits.c_str(), UI::Light::Crimson);
                                else UI::DrawTableBadge(e.IsSuspicious ? "Suspicious" : "Observed", e.IsSuspicious ? UI::Light::Amber : UI::Light::Slate);
                            }
                            ImGui::EndTable();
                        }
                    }
                }
                ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_PFTRACE) {
                DrawToolBackBar("PFTrace");
                const float subTop = bodyTop + 46.0f;

                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton(isParsingPFTrace ? "Analyzing..." : "Analyze Loaders", ImVec2(160.0f, 36.0f), true)) StartPFTraceParse();
                ImGui::SetCursorPos(ImVec2(bodyX + 178.0f, subTop + 2.0f)); UI::Toggle2("Suspicious Only", &pfTraceSuspiciousOnly);
                ImGui::SetCursorPos(ImVec2(bodyX + fullW - 280.0f, subTop));
                UI::SearchBox("pft_search", "Search DLL/EXE or loader...", pfTraceSearch, sizeof(pfTraceSearch), 280.0f);

                const float cardTop = subTop + 46.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);

                ImGui::SetCursorPos(ImVec2(bodyX + 12.0f, cardTop + 10.0f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##PFTraceScroll", ImVec2(fullW - 24.0f, bodyBottom - cardTop - 20.0f), false)) {
                    if (isParsingPFTrace && !pfTraceLoaded) {
                        ImVec2 av = ImGui::GetContentRegionAvail();
                        UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(ImGui::GetCursorScreenPos().x + av.x * 0.5f, ImGui::GetCursorScreenPos().y + av.y * 0.5f), 14.0f, UI::AccentCol());
                    } else if (pfTraceLoaded) {
                        std::lock_guard<std::mutex> lock(dataMutex);
                        ImGui::TextColored(UI::Light::TextMuted, "%s", pfTraceStatus.c_str());
                        ImGui::Dummy(ImVec2(0, 4.0f));
                        std::string q(pfTraceSearch);
                        if (ImGui::BeginTable("PFTraceTable", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH, ImGui::GetContentRegionAvail())) {
                            ImGui::TableSetupScrollFreeze(0, 1);
                            ImGui::TableSetupColumn("Last Run", ImGuiTableColumnFlags_WidthFixed, 155.0f);
                            ImGui::TableSetupColumn("Loader PF", ImGuiTableColumnFlags_WidthFixed, 185.0f);
                            ImGui::TableSetupColumn("Referenced File", ImGuiTableColumnFlags_WidthStretch);
                            ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 115.0f);
                            ImGui::TableHeadersRow();
                            for (size_t i = 0; i < pfTraceEntries.size(); ++i) {
                                const auto& e = pfTraceEntries[i];
                                if (pfTraceSuspiciousOnly && !e.IsSuspicious) continue;
                                if (!ContainsInsensitive(e.ReferencedPath, q) && !ContainsInsensitive(e.SourcePF, q)) continue;
                                ImGui::TableNextRow(0, 30.0f);
                                ImGui::TableSetColumnIndex(0); ImGui::TextColored(UI::Light::Cobalt, "%s", e.LastRunTime.c_str());
                                ImGui::TableSetColumnIndex(1); ImGui::TextColored(UI::Light::TextSecondary, "%s", e.SourcePF.c_str());
                                ImGui::TableSetColumnIndex(2);
                                std::string lbl = e.ReferencedPath + "##pft" + std::to_string(i);
                                if (ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                                    ImGui::SetClipboardText(e.ReferencedPath.c_str()); TriggerToast("Path copied");
                                }
                                if (ImGui::BeginPopupContextItem()) {
                                    if (ImGui::MenuItem("Copy Path")) { ImGui::SetClipboardText(e.ReferencedPath.c_str()); TriggerToast("Path copied"); }
                                    if (e.ExistsOnDisk && ImGui::MenuItem("Open File Location")) OpenInExplorer(e.ReferencedPath);
                                    ImGui::EndPopup();
                                }
                                ImGui::TableSetColumnIndex(3);
                                if (!e.ExistsOnDisk) UI::DrawTableBadge("Missing", UI::Light::Amber);
                                else UI::DrawTableBadge(e.IsSigned ? "Signed" : "Unsigned", e.IsSigned ? UI::Light::Emerald : UI::Light::Crimson);
                            }
                            ImGui::EndTable();
                        }
                    }
                }
                ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_INJGEN) {
                DrawToolBackBar("InjGen");
                const float subTop = bodyTop + 46.0f;

                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton(isScanningInjGen ? "Scanning..." : "Scan JNI / JVMTI", ImVec2(170.0f, 36.0f), true)) StartInjGenScan();
                ImGui::SetCursorPos(ImVec2(bodyX + fullW - 280.0f, subTop));
                UI::SearchBox("inj_search", "Search process or finding...", injGenSearch, sizeof(injGenSearch), 280.0f);

                const float cardTop = subTop + 46.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);

                ImGui::SetCursorPos(ImVec2(bodyX + 12.0f, cardTop + 10.0f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##InjScroll", ImVec2(fullW - 24.0f, bodyBottom - cardTop - 20.0f), false)) {
                    if (isScanningInjGen && !injGenLoaded) {
                        ImVec2 av = ImGui::GetContentRegionAvail();
                        UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(ImGui::GetCursorScreenPos().x + av.x * 0.5f, ImGui::GetCursorScreenPos().y + av.y * 0.5f), 14.0f, UI::AccentCol());
                    } else if (injGenLoaded) {
                        std::lock_guard<std::mutex> lock(dataMutex);
                        ImGui::TextColored(UI::Light::TextMuted, "%s", injGenStatus.c_str());
                        ImGui::Dummy(ImVec2(0, 4.0f));
                        if (injGenEntries.empty()) {
                            ImGui::TextColored(UI::Light::Emerald, "No JNI / JVMTI or anonymous JVM memory injections detected.");
                        } else {
                            std::string q(injGenSearch);
                            if (ImGui::BeginTable("InjTable", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH, ImGui::GetContentRegionAvail())) {
                                ImGui::TableSetupScrollFreeze(0, 1);
                                ImGui::TableSetupColumn("Process (PID)", ImGuiTableColumnFlags_WidthFixed, 170.0f);
                                ImGui::TableSetupColumn("Detection", ImGuiTableColumnFlags_WidthFixed, 190.0f);
                                ImGui::TableSetupColumn("Detail", ImGuiTableColumnFlags_WidthStretch);
                                ImGui::TableSetupColumn("Severity", ImGuiTableColumnFlags_WidthFixed, 95.0f);
                                ImGui::TableHeadersRow();
                                for (size_t i = 0; i < injGenEntries.size(); ++i) {
                                    const auto& e = injGenEntries[i];
                                    if (!ContainsInsensitive(e.ProcessName, q) && !ContainsInsensitive(e.Detail, q) && !ContainsInsensitive(e.DetectionType, q)) continue;
                                    ImGui::TableNextRow(0, 30.0f);
                                    ImGui::TableSetColumnIndex(0); ImGui::TextColored(UI::Light::TextInk, "%s (%lu)", e.ProcessName.c_str(), e.Pid);
                                    ImGui::TableSetColumnIndex(1); ImGui::TextColored(UI::Light::Cobalt, "%s", e.DetectionType.c_str());
                                    ImGui::TableSetColumnIndex(2);
                                    std::string lbl = e.Detail + "##inj" + std::to_string(i);
                                    if (ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                                        ImGui::SetClipboardText(e.Detail.c_str()); TriggerToast("Detail copied");
                                    }
                                    ImGui::TableSetColumnIndex(3);
                                    UI::DrawTableBadge(e.Severity.c_str(), e.Severity == "HIGH" ? UI::Light::Crimson : UI::Light::Amber);
                                }
                                ImGui::EndTable();
                            }
                        }
                    }
                }
                ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_DPS) {
                DrawToolBackBar("DPS-Analyzer");
                const float subTop = bodyTop + 46.0f;

                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton(isScanningDPS ? "Scanning..." : "Analyze DPS Memory", ImVec2(180.0f, 36.0f), true)) StartDPSScan();
                ImGui::SetCursorPos(ImVec2(bodyX + fullW - 280.0f, subTop));
                UI::SearchBox("dps_search", "Search executable or timestamp...", dpsSearch, sizeof(dpsSearch), 280.0f);

                const float cardTop = subTop + 46.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);

                ImGui::SetCursorPos(ImVec2(bodyX + 12.0f, cardTop + 10.0f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##DPSScroll", ImVec2(fullW - 24.0f, bodyBottom - cardTop - 20.0f), false)) {
                    if (isScanningDPS && !dpsLoaded) {
                        ImVec2 av = ImGui::GetContentRegionAvail();
                        UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(ImGui::GetCursorScreenPos().x + av.x * 0.5f, ImGui::GetCursorScreenPos().y + av.y * 0.5f), 14.0f, UI::AccentCol());
                    } else if (dpsLoaded) {
                        std::lock_guard<std::mutex> lock(dataMutex);
                        ImGui::TextColored(UI::Light::TextMuted, "%s", dpsStatus.c_str());
                        ImGui::Dummy(ImVec2(0, 4.0f));
                        std::string q(dpsSearch);
                        if (ImGui::BeginTable("DPSTable", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH, ImGui::GetContentRegionAvail())) {
                            ImGui::TableSetupScrollFreeze(0, 1);
                            ImGui::TableSetupColumn("Timestamp", ImGuiTableColumnFlags_WidthFixed, 170.0f);
                            ImGui::TableSetupColumn("Executable", ImGuiTableColumnFlags_WidthFixed, 230.0f);
                            ImGui::TableSetupColumn("Source", ImGuiTableColumnFlags_WidthFixed, 130.0f);
                            ImGui::TableSetupColumn("Raw Memory Trace", ImGuiTableColumnFlags_WidthStretch);
                            ImGui::TableHeadersRow();
                            for (size_t i = 0; i < dpsEntries.size(); ++i) {
                                const auto& e = dpsEntries[i];
                                if (!ContainsInsensitive(e.Executable, q) && !ContainsInsensitive(e.Timestamp, q) && !ContainsInsensitive(e.RawSnippet, q)) continue;
                                ImGui::TableNextRow(0, 30.0f);
                                ImGui::TableSetColumnIndex(0); ImGui::TextColored(UI::Light::Cobalt, "%s", e.Timestamp.c_str());
                                ImGui::TableSetColumnIndex(1); ImGui::PushFont(UI::g_Fonts.Bold); ImGui::TextColored(UI::Light::TextInk, "%s", e.Executable.c_str()); ImGui::PopFont();
                                ImGui::TableSetColumnIndex(2); UI::DrawTableBadge(e.SourceKind.c_str(), UI::Light::Slate);
                                ImGui::TableSetColumnIndex(3);
                                std::string lbl = e.RawSnippet + "##dps" + std::to_string(i);
                                if (ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                                    ImGui::SetClipboardText(e.RawSnippet.c_str()); TriggerToast("Trace copied");
                                }
                            }
                            ImGui::EndTable();
                        }
                    }
                }
                ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_USB) {
                DrawToolBackBar("USBDetector");
                const float subTop = bodyTop + 46.0f;

                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton(isParsingUSB ? "Scanning..." : "Refresh USB", ImVec2(136.0f, 36.0f), true)) StartUSBParse();
                ImGui::SetCursorPos(ImVec2(bodyX + 150.0f, subTop)); if (UI::AnimatedButton("All", ImVec2(72.0f, 36.0f), usbFilter == 0)) usbFilter = 0;
                ImGui::SetCursorPos(ImVec2(bodyX + 230.0f, subTop)); if (UI::AnimatedButton("Connected", ImVec2(104.0f, 36.0f), usbFilter == 1)) usbFilter = 1;
                ImGui::SetCursorPos(ImVec2(bodyX + 342.0f, subTop)); if (UI::AnimatedButton("Disconnected", ImVec2(120.0f, 36.0f), usbFilter == 2)) usbFilter = 2;
                ImGui::SetCursorPos(ImVec2(bodyX + fullW - 280.0f, subTop));
                UI::SearchBox("usb_search", "Search device, vendor, VID/PID...", usbSearch, sizeof(usbSearch), 280.0f);

                const float cardTop = subTop + 46.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);

                ImGui::SetCursorPos(ImVec2(bodyX + 12.0f, cardTop + 10.0f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##USBScroll", ImVec2(fullW - 24.0f, bodyBottom - cardTop - 20.0f), false)) {
                    if (isParsingUSB && !usbLoaded) {
                        ImVec2 av = ImGui::GetContentRegionAvail();
                        UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(ImGui::GetCursorScreenPos().x + av.x * 0.5f, ImGui::GetCursorScreenPos().y + av.y * 0.5f), 14.0f, UI::AccentCol());
                    } else if (usbLoaded) {
                        std::lock_guard<std::mutex> lock(dataMutex);
                        std::string searchStr(usbSearch);
                        bool openPopup = false;
                        if (ImGui::BeginTable("USBTable", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Sortable | ImGuiTableFlags_BordersInnerH, ImGui::GetContentRegionAvail())) {
                            ImGui::TableSetupScrollFreeze(0, 1);
                            ImGui::TableSetupColumn("Device Name", ImGuiTableColumnFlags_WidthStretch, 0.0f, 0);
                            ImGui::TableSetupColumn("Vendor / Desc", ImGuiTableColumnFlags_WidthStretch, 0.0f, 1);
                            ImGui::TableSetupColumn("VID / PID", ImGuiTableColumnFlags_WidthFixed, 105.0f, 2);
                            ImGui::TableSetupColumn("Last Connected", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_DefaultSort, 155.0f, 3);
                            ImGui::TableSetupColumn("Last Removed", ImGuiTableColumnFlags_WidthFixed, 155.0f, 4);
                            ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 120.0f, 5);
                            ImGui::TableHeadersRow();
                            if (ImGuiTableSortSpecs* specs = ImGui::TableGetSortSpecs()) {
                                if (specs->SpecsDirty) {
                                    std::sort(usbEntries.begin(), usbEntries.end(), [specs](const Parsers::USBEntry& a, const Parsers::USBEntry& b) {
                                        const auto* s = &specs->Specs[0];
                                        int d = 0;
                                        if (s->ColumnUserID == 0) d = _stricmp(a.FriendlyName.c_str(), b.FriendlyName.c_str());
                                        else if (s->ColumnUserID == 1) d = _stricmp(a.DeviceDesc.c_str(), b.DeviceDesc.c_str());
                                        else if (s->ColumnUserID == 3) d = (a.LastTimestamp < b.LastTimestamp) ? -1 : (a.LastTimestamp > b.LastTimestamp ? 1 : 0);
                                        else if (s->ColumnUserID == 4) d = (a.RemoveTimestamp < b.RemoveTimestamp) ? -1 : (a.RemoveTimestamp > b.RemoveTimestamp ? 1 : 0);
                                        else if (s->ColumnUserID == 5) d = (int)a.IsConnected - (int)b.IsConnected;
                                        return s->SortDirection == ImGuiSortDirection_Ascending ? d < 0 : d > 0;
                                    });
                                    specs->SpecsDirty = false;
                                }
                            }
                            for (size_t i = 0; i < usbEntries.size(); ++i) {
                                const auto& e = usbEntries[i];
                                if (usbFilter == 1 && !e.IsConnected) continue;
                                if (usbFilter == 2 && e.IsConnected) continue;
                                if (!ContainsInsensitive(e.FriendlyName, searchStr) && !ContainsInsensitive(e.DeviceDesc, searchStr) && !ContainsInsensitive(e.VID, searchStr) && !ContainsInsensitive(e.PID, searchStr) && !ContainsInsensitive(e.SerialNumber, searchStr)) continue;
                                ImGui::TableNextRow(0, 31.0f);
                                ImGui::TableSetColumnIndex(0);
                                std::string devName = e.FriendlyName.empty() ? e.DeviceClass : e.FriendlyName;
                                std::string selId = devName + "##usb" + std::to_string(i);
                                if (ImGui::Selectable(selId.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                                    selectedUSBCopy = e; hasSelectedUSB = true; openPopup = true;
                                }
                                ImGui::TableSetColumnIndex(1); ImGui::TextColored(UI::Light::TextSecondary, "%s", e.DeviceDesc.empty() ? e.Manufacturer.c_str() : e.DeviceDesc.c_str());
                                ImGui::TableSetColumnIndex(2);
                                if (!e.VID.empty() || !e.PID.empty()) ImGui::TextColored(UI::Light::Cobalt, "%s:%s", e.VID.c_str(), e.PID.c_str());
                                else ImGui::TextDisabled("-");
                                ImGui::TableSetColumnIndex(3); ImGui::TextUnformatted(e.LastConnected.empty() ? "-" : e.LastConnected.c_str());
                                ImGui::TableSetColumnIndex(4); ImGui::TextColored(UI::Light::TextSecondary, "%s", e.LastRemoved.empty() ? "-" : e.LastRemoved.c_str());
                                ImGui::TableSetColumnIndex(5); UI::DrawTableBadge(e.IsConnected ? "Connected" : "Disconnected", e.IsConnected ? UI::Light::Emerald : UI::Light::Crimson);
                            }
                            ImGui::EndTable();
                        }
                        if (openPopup) ImGui::OpenPopup("USBDetailPopup");
                        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f, 20.0f));
                        ImGui::SetNextWindowSize(ImVec2(560, 400), ImGuiCond_Always);
                        if (ImGui::BeginPopupModal("USBDetailPopup", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoSavedSettings)) {
                            if (hasSelectedUSB) {
                                const auto& e = selectedUSBCopy;
                                ImGui::PushFont(UI::g_Fonts.Title); ImGui::TextColored(UI::AccentVec4(), "%s", e.FriendlyName.empty() ? e.DeviceClass.c_str() : e.FriendlyName.c_str()); ImGui::PopFont();
                                ImGui::Dummy(ImVec2(0, 4.0f)); UI::DrawBadge(e.IsConnected ? "Currently Connected" : "Disconnected", e.IsConnected ? UI::Light::Emerald : UI::Light::Crimson);
                                ImGui::Dummy(ImVec2(0, 10.0f)); ImGui::Separator(); ImGui::Dummy(ImVec2(0, 10.0f));
                                auto Row = [](const char* l, const char* v) { ImGui::TextColored(UI::Light::TextMuted, "%s", l); ImGui::SameLine(155.0f); ImGui::TextUnformatted(v && *v ? v : "-"); };
                                Row("Device Name", e.FriendlyName.c_str()); Row("Manufacturer", e.Manufacturer.c_str());
                                std::string vp = e.VID + " / " + e.PID; Row("VID / PID", vp.c_str());
                                Row("Serial Number", e.SerialNumber.c_str()); Row("Class", e.DeviceClass.c_str()); Row("Capabilities", e.Capabilities.c_str());
                                ImGui::Dummy(ImVec2(0, 8.0f)); ImGui::Separator(); ImGui::Dummy(ImVec2(0, 8.0f));
                                Row("First Connected", e.FirstConnected.c_str()); Row("Last Connected", e.LastConnected.c_str()); Row("Last Removed", e.LastRemoved.c_str());
                                ImGui::SetCursorPosY(342.0f);
                                if (!e.SerialNumber.empty() && UI::AnimatedButton("Copy Serial", ImVec2(126.0f, 36.0f))) { ImGui::SetClipboardText(e.SerialNumber.c_str()); TriggerToast("Serial copied"); }
                                ImGui::SameLine(560.0f - 24.0f - 105.0f);
                                if (UI::AnimatedButton("Close", ImVec2(105.0f, 36.0f), true)) ImGui::CloseCurrentPopup();
                            }
                            ImGui::EndPopup();
                        }
                        ImGui::PopStyleVar();
                    }
                }
                ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_USERASSIST) {
                DrawToolBackBar("UserAssistView");
                const float subTop = bodyTop + 46.0f;

                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton(isParsingUA ? "Parsing..." : "Parse UserAssist", ImVec2(156.0f, 36.0f), true)) StartUAParse();
                ImGui::SetCursorPos(ImVec2(bodyX + 174.0f, subTop + 2.0f)); UI::Toggle2("Unsigned / Missing", &uaUnsignedOnly);
                ImGui::SetCursorPos(ImVec2(bodyX + fullW - 280.0f, subTop));
                UI::SearchBox("ua_search", "Search application or path...", uaSearch, sizeof(uaSearch), 280.0f);

                const float cardTop = subTop + 46.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);

                ImGui::SetCursorPos(ImVec2(bodyX + 12.0f, cardTop + 10.0f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##UAScroll", ImVec2(fullW - 24.0f, bodyBottom - cardTop - 20.0f), false)) {
                    if (isParsingUA && !uaLoaded) {
                        ImVec2 av = ImGui::GetContentRegionAvail();
                        UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(ImGui::GetCursorScreenPos().x + av.x * 0.5f, ImGui::GetCursorScreenPos().y + av.y * 0.5f), 14.0f, UI::AccentCol());
                    } else if (uaLoaded) {
                        std::lock_guard<std::mutex> lock(dataMutex);
                        std::string q(uaSearch);
                        if (ImGui::BeginTable("UATable", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH, ImGui::GetContentRegionAvail())) {
                            ImGui::TableSetupScrollFreeze(0, 1);
                            ImGui::TableSetupColumn("Last Executed", ImGuiTableColumnFlags_WidthFixed, 160.0f);
                            ImGui::TableSetupColumn("Application / Path", ImGuiTableColumnFlags_WidthStretch);
                            ImGui::TableSetupColumn("Runs", ImGuiTableColumnFlags_WidthFixed, 65.0f);
                            ImGui::TableSetupColumn("Focus (s)", ImGuiTableColumnFlags_WidthFixed, 85.0f);
                            ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 110.0f);
                            ImGui::TableHeadersRow();
                            for (size_t i = 0; i < uaEntries.size(); ++i) {
                                const auto& e = uaEntries[i];
                                if (uaUnsignedOnly && (e.ExistsOnDisk && e.IsSigned)) continue;
                                if (!ContainsInsensitive(e.Name, q) && !ContainsInsensitive(e.LastExecuted, q)) continue;
                                ImGui::TableNextRow(0, 30.0f);
                                ImGui::TableSetColumnIndex(0); ImGui::TextColored(UI::Light::Cobalt, "%s", e.LastExecuted.c_str());
                                ImGui::TableSetColumnIndex(1);
                                std::string lbl = e.Name + "##ua" + std::to_string(i);
                                if (ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                                    ImGui::SetClipboardText(e.Name.c_str()); TriggerToast("Path copied");
                                }
                                if (ImGui::BeginPopupContextItem()) {
                                    if (ImGui::MenuItem("Copy Path")) { ImGui::SetClipboardText(e.Name.c_str()); TriggerToast("Path copied"); }
                                    if (e.ExistsOnDisk && ImGui::MenuItem("Open File Location")) OpenInExplorer(e.Name);
                                    ImGui::EndPopup();
                                }
                                ImGui::TableSetColumnIndex(2); ImGui::TextColored(UI::Light::TextSecondary, "%u", e.RunCount);
                                ImGui::TableSetColumnIndex(3); ImGui::TextColored(UI::Light::TextSecondary, "%us", e.FocusTimeSec);
                                ImGui::TableSetColumnIndex(4);
                                if (e.Name.size() >= 3 && e.Name[1] == ':') {
                                    if (!e.ExistsOnDisk) UI::DrawTableBadge("Missing", UI::Light::Slate);
                                    else UI::DrawTableBadge(e.IsSigned ? "Signed" : "Unsigned", e.IsSigned ? UI::Light::Emerald : UI::Light::Crimson);
                                } else {
                                    UI::DrawTableBadge("GUID/App", UI::Light::Slate);
                                }
                            }
                            ImGui::EndTable();
                        }
                    }
                }
                ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_STRINGS) {
                DrawToolBackBar("StringsParser");
                const float subTop = bodyTop + 46.0f;

                ImGui::SetCursorPos(ImVec2(bodyX, subTop));
                if (UI::AnimatedButton("Process Memory", ImVec2(150.0f, 36.0f), stringsMode == 0)) stringsMode = 0;
                ImGui::SetCursorPos(ImVec2(bodyX + 158.0f, subTop));
                if (UI::AnimatedButton("File on Disk", ImVec2(130.0f, 36.0f), stringsMode == 1)) stringsMode = 1;

                if (stringsMode == 0) {
                    ImGui::SetCursorPos(ImVec2(bodyX + 300.0f, subTop));
                    if (UI::AnimatedButton("Refresh PIDs", ImVec2(120.0f, 36.0f))) {
                        procList = Parsers::StringsParser::ListProcesses();
                        if (selectedProcIdx >= static_cast<int>(procList.size())) selectedProcIdx = 0;
                    }
                    ImGui::SetCursorPos(ImVec2(bodyX + 430.0f, subTop + 2.0f));
                    ImGui::SetNextItemWidth(220.0f);
                    std::string preview = (!procList.empty() && selectedProcIdx < static_cast<int>(procList.size()))
                        ? (procList[selectedProcIdx].Name + " (" + std::to_string(procList[selectedProcIdx].Pid) + ")")
                        : "Select Process";
                    if (ImGui::BeginCombo("##ProcCombo", preview.c_str())) {
                        for (int pi = 0; pi < static_cast<int>(procList.size()); ++pi) {
                            std::string item = procList[pi].Name + " (" + std::to_string(procList[pi].Pid) + ")";
                            if (ImGui::Selectable(item.c_str(), pi == selectedProcIdx)) selectedProcIdx = pi;
                        }
                        ImGui::EndCombo();
                    }
                } else {
                    ImGui::SetCursorPos(ImVec2(bodyX + 300.0f, subTop + 2.0f));
                    ImGui::SetNextItemWidth(240.0f);
                    ImGui::InputTextWithHint("##FilePathIn", "Path to .exe / .dll / .jar...", stringsFilePath, sizeof(stringsFilePath));
                    ImGui::SetCursorPos(ImVec2(bodyX + 548.0f, subTop));
                    if (UI::AnimatedButton("Browse...", ImVec2(96.0f, 36.0f))) {
                        std::string picked = BrowseForFile(hwnd);
                        if (!picked.empty()) snprintf(stringsFilePath, sizeof(stringsFilePath), "%s", picked.c_str());
                    }
                }

                ImGui::SetCursorPos(ImVec2(bodyX + fullW - 336.0f, subTop + 2.0f));
                UI::SearchBox("str_custom", "Optional string query...", stringsCustomQuery, sizeof(stringsCustomQuery), 220.0f);

                ImGui::SetCursorPos(ImVec2(bodyX + fullW - 106.0f, subTop));
                if (UI::AnimatedButton(isScanningStrings ? "Scanning..." : "Scan", ImVec2(106.0f, 36.0f), true)) {
                    if (!isScanningStrings.exchange(true)) {
                        int modeCopy = stringsMode;
                        unsigned long pidCopy = (!procList.empty() && selectedProcIdx < static_cast<int>(procList.size())) ? procList[selectedProcIdx].Pid : 0;
                        std::string fpCopy(stringsFilePath);
                        std::string qCopy(stringsCustomQuery);
                        std::thread([&, modeCopy, pidCopy, fpCopy, qCopy]() {
                            std::string st;
                            auto res = (modeCopy == 0)
                                ? Parsers::StringsParser::ScanProcess(pidCopy, qCopy, st)
                                : Parsers::StringsParser::ScanFile(fpCopy, qCopy, st);
                            { std::lock_guard<std::mutex> lk(dataMutex); stringMatches = std::move(res); stringsStatus = st; }
                            stringsLoaded = true; isScanningStrings = false; TriggerToast("Strings scan done");
                        }).detach();
                    }
                }

                const float cardTop = subTop + 46.0f;
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);

                ImGui::SetCursorPos(ImVec2(bodyX + 12.0f, cardTop + 10.0f));
                ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
                ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
                if (ImGui::BeginChild("##StringsScroll", ImVec2(fullW - 24.0f, bodyBottom - cardTop - 20.0f), false)) {
                    if (isScanningStrings) {
                        ImVec2 av = ImGui::GetContentRegionAvail();
                        UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(ImGui::GetCursorScreenPos().x + av.x * 0.5f, ImGui::GetCursorScreenPos().y + av.y * 0.5f), 14.0f, UI::AccentCol());
                    } else if (stringsLoaded) {
                        std::lock_guard<std::mutex> lock(dataMutex);
                        ImGui::TextColored(UI::Light::TextMuted, "%s", stringsStatus.c_str());
                        ImGui::Dummy(ImVec2(0, 4.0f));
                        if (ImGui::BeginTable("StringsTable", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH, ImGui::GetContentRegionAvail())) {
                            ImGui::TableSetupScrollFreeze(0, 1);
                            ImGui::TableSetupColumn("Rule / Type", ImGuiTableColumnFlags_WidthFixed, 195.0f);
                            ImGui::TableSetupColumn("Offset / Region", ImGuiTableColumnFlags_WidthFixed, 155.0f);
                            ImGui::TableSetupColumn("Matched Text", ImGuiTableColumnFlags_WidthStretch);
                            ImGui::TableHeadersRow();
                            for (size_t i = 0; i < stringMatches.size(); ++i) {
                                const auto& m = stringMatches[i];
                                ImGui::TableNextRow(0, 29.0f);
                                ImGui::TableSetColumnIndex(0);
                                ImVec4 col = (m.RuleOrType.rfind("YARA:", 0) == 0) ? UI::Light::Crimson : (m.RuleOrType == "Signature" ? UI::Light::Cobalt : UI::Light::Amber);
                                UI::DrawTableBadge(m.RuleOrType.c_str(), col);
                                ImGui::TableSetColumnIndex(1); ImGui::TextColored(UI::Light::TextSecondary, "%s", m.OffsetOrRegion.c_str());
                                ImGui::TableSetColumnIndex(2);
                                std::string lbl = m.MatchedText + "##str" + std::to_string(i);
                                if (ImGui::Selectable(lbl.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                                    ImGui::SetClipboardText(m.MatchedText.c_str()); TriggerToast("Copied");
                                }
                            }
                            ImGui::EndTable();
                        }
                    } else {
                        ImGui::TextColored(UI::Light::TextSecondary, "Select a running process or a file on disk and click \"Scan\" to run YARA signatures, Authenticode check, and string matching.");
                    }
                }
                ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
            }
            else if (activeTool == TOOL_UTILITIES) {
                DrawToolBackBar("External Tools");
                const float subTop = bodyTop + 48.0f;
                const float uCardW = 340.0f;
                const float uCardH = 190.0f;

                bool evInstalled = FileExistsA("C:\\Program Files\\Everything\\Everything.exe") ||
                                   FileExistsA("C:\\Program Files (x86)\\Everything\\Everything.exe") ||
                                   FileExistsA("Everything.exe") ||
                                   FileExistsA("Everything_Setup.exe");

                UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + subTop), ImVec2(winPos.x + bodyX + uCardW, winPos.y + subTop + uCardH), tabAlpha, 14.0f);
                ImGui::SetCursorPos(ImVec2(bodyX + 20.0f, subTop + 18.0f));
                ImGui::PushFont(UI::g_Fonts.Title); ImGui::TextColored(ImColor(22, 24, 32, 255).Value, "Everything Search"); ImGui::PopFont();
                ImGui::SetCursorPos(ImVec2(bodyX + 20.0f, subTop + 52.0f));
                ImGui::PushTextWrapPos(bodyX + uCardW - 20.0f);
                ImGui::TextColored(UI::Light::TextSecondary, "Instant NTFS filename search across all local drives.");
                ImGui::PopTextWrapPos();
                ImGui::SetCursorPos(ImVec2(bodyX + 20.0f, subTop + 132.0f));
                if (UI::AnimatedButton(evInstalled ? "Launch Everything" : "Download Everything", ImVec2(uCardW - 40.0f, 38.0f), true)) {
                    if (FileExistsA("C:\\Program Files\\Everything\\Everything.exe")) ShellExecuteA(NULL, "open", "C:\\Program Files\\Everything\\Everything.exe", NULL, NULL, SW_SHOWNORMAL);
                    else if (FileExistsA("C:\\Program Files (x86)\\Everything\\Everything.exe")) ShellExecuteA(NULL, "open", "C:\\Program Files (x86)\\Everything\\Everything.exe", NULL, NULL, SW_SHOWNORMAL);
                    else if (FileExistsA("Everything.exe")) ShellExecuteA(NULL, "open", "Everything.exe", NULL, NULL, SW_SHOWNORMAL);
                    else if (FileExistsA("Everything_Setup.exe")) ShellExecuteA(NULL, "open", "Everything_Setup.exe", NULL, NULL, SW_SHOWNORMAL);
                    else {
                        isDownloading = true; downloadingToolName = "Everything";
                        std::thread([&isDownloading]() {
                            URLDownloadToFileA(NULL, "https://www.voidtools.com/Everything-1.4.1.1024.x64-Setup.exe", "Everything_Setup.exe", 0, NULL);
                            ShellExecuteA(NULL, "open", "Everything_Setup.exe", NULL, NULL, SW_SHOWNORMAL);
                            isDownloading = false;
                        }).detach();
                    }
                }

                const float uCard2X = bodyX + uCardW + 20.0f;
                bool jtInstalled = FileExistsA("JournalTrace.exe");
                UI::DrawWhiteCard(draw, ImVec2(winPos.x + uCard2X, winPos.y + subTop), ImVec2(winPos.x + uCard2X + uCardW, winPos.y + subTop + uCardH), tabAlpha, 14.0f);
                ImGui::SetCursorPos(ImVec2(uCard2X + 20.0f, subTop + 18.0f));
                ImGui::PushFont(UI::g_Fonts.Title); ImGui::TextColored(ImColor(22, 24, 32, 255).Value, "JournalTrace"); ImGui::PopFont();
                ImGui::SetCursorPos(ImVec2(uCard2X + 20.0f, subTop + 52.0f));
                ImGui::PushTextWrapPos(uCard2X + uCardW - 20.0f);
                ImGui::TextColored(UI::Light::TextSecondary, "GUI parser for NTFS USN Journal deleted and renamed file traces.");
                ImGui::PopTextWrapPos();
                ImGui::SetCursorPos(ImVec2(uCard2X + 20.0f, subTop + 132.0f));
                if (UI::AnimatedButton(jtInstalled ? "Launch JournalTrace" : "Download JournalTrace", ImVec2(uCardW - 40.0f, 38.0f), true)) {
                    if (jtInstalled) ShellExecuteA(NULL, "open", "JournalTrace.exe", NULL, NULL, SW_SHOWNORMAL);
                    else {
                        isDownloading = true; downloadingToolName = "JournalTrace";
                        std::thread([&isDownloading]() {
                            URLDownloadToFileA(NULL, "https://github.com/spokwn/JournalTrace/releases/latest/download/JournalTrace.exe", "JournalTrace.exe", 0, NULL);
                            ShellExecuteA(NULL, "open", "JournalTrace.exe", NULL, NULL, SW_SHOWNORMAL);
                            isDownloading = false;
                        }).detach();
                    }
                }
            }
        }
        else if (activeTab == TAB_SERVICES) {
            ImGui::SetCursorPos(ImVec2(bodyX, bodyTop));
            if (UI::AnimatedButton(isParsingServices ? "Querying..." : "Refresh Services", ImVec2(160.0f, 38.0f), true)) StartServicesParse();
            ImGui::SetCursorPos(ImVec2(bodyX + 174.0f, bodyTop)); if (UI::AnimatedButton("All", ImVec2(68.0f, 38.0f), servicesStatusFilter == 0)) servicesStatusFilter = 0;
            ImGui::SetCursorPos(ImVec2(bodyX + 250.0f, bodyTop)); if (UI::AnimatedButton("Running", ImVec2(92.0f, 38.0f), servicesStatusFilter == 1)) servicesStatusFilter = 1;
            ImGui::SetCursorPos(ImVec2(bodyX + 350.0f, bodyTop)); if (UI::AnimatedButton("Stopped", ImVec2(92.0f, 38.0f), servicesStatusFilter == 2)) servicesStatusFilter = 2;
            ImGui::SetCursorPos(ImVec2(bodyX + 450.0f, bodyTop)); if (UI::AnimatedButton("Not Found", ImVec2(106.0f, 38.0f), servicesStatusFilter == 3)) servicesStatusFilter = 3;
            ImGui::SetCursorPos(ImVec2(bodyX + fullW - 280.0f, bodyTop + 1.0f));
            UI::SearchBox("svc_search", "Search service name...", servicesSearch, sizeof(servicesSearch), 280.0f);

            const float cardTop = bodyTop + 50.0f;
            UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + cardTop), ImVec2(winPos.x + bodyX + fullW, winPos.y + bodyBottom), tabAlpha, 14.0f);
            ImGui::SetCursorPos(ImVec2(bodyX + 12.0f, cardTop + 10.0f));
            ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
            ImGui::PushStyleVar(ImGuiStyleVar_ChildBorderSize, 0.0f);
            if (ImGui::BeginChild("##ServicesScroll", ImVec2(fullW - 24.0f, bodyBottom - cardTop - 20.0f), false)) {
                if (isParsingServices && !servicesLoaded) {
                    ImVec2 av = ImGui::GetContentRegionAvail();
                    UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(ImGui::GetCursorScreenPos().x + av.x * 0.5f, ImGui::GetCursorScreenPos().y + av.y * 0.5f), 14.0f, UI::AccentCol());
                } else {
                    std::lock_guard<std::mutex> lock(dataMutex);
                    std::string searchStr(servicesSearch);
                    if (ImGui::BeginTable("ServicesTable", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH, ImGui::GetContentRegionAvail())) {
                        ImGui::TableSetupScrollFreeze(0, 1);
                        ImGui::TableSetupColumn("Service Name", ImGuiTableColumnFlags_WidthFixed, 185.0f);
                        ImGui::TableSetupColumn("Display Name", ImGuiTableColumnFlags_WidthStretch);
                        ImGui::TableSetupColumn("Status", ImGuiTableColumnFlags_WidthFixed, 130.0f);
                        ImGui::TableHeadersRow();
                        for (const auto& entry : servicesEntries) {
                            if (servicesStatusFilter == 1 && entry.Status != "Running") continue;
                            if (servicesStatusFilter == 2 && entry.Status != "Stopped") continue;
                            if (servicesStatusFilter == 3 && entry.Status != "Not Found") continue;
                            if (!ContainsInsensitive(entry.Name, searchStr) && !ContainsInsensitive(entry.DisplayName, searchStr)) continue;
                            ImGui::TableNextRow(0, 31.0f);
                            ImGui::TableSetColumnIndex(0); ImGui::PushFont(UI::g_Fonts.Bold); ImGui::TextColored(UI::Light::TextInk, "%s", entry.Name.c_str()); ImGui::PopFont();
                            ImGui::TableSetColumnIndex(1); ImGui::TextColored(UI::Light::TextSecondary, "%s", entry.DisplayName.c_str());
                            ImGui::TableSetColumnIndex(2);
                            ImVec4 col = UI::Light::Amber;
                            if (entry.Status == "Running") col = UI::Light::Emerald;
                            else if (entry.Status == "Stopped") col = UI::Light::Crimson;
                            else if (entry.Status == "Not Found") col = UI::Light::Slate;
                            UI::DrawTableBadge(entry.Status.c_str(), col);
                        }
                        ImGui::EndTable();
                    }
                }
            }
            ImGui::EndChild(); ImGui::PopStyleVar(); ImGui::PopStyleColor();
        }
        else if (activeTab == TAB_THEME) {
            UI::DrawWhiteCard(draw, ImVec2(winPos.x + bodyX, winPos.y + bodyTop), ImVec2(winPos.x + bodyX + 620.0f, winPos.y + bodyTop + 290.0f), tabAlpha, 14.0f);
            ImGui::SetCursorPos(ImVec2(bodyX + 22.0f, bodyTop + 18.0f));
            ImGui::PushFont(UI::g_Fonts.Title); ImGui::TextColored(ImColor(22, 24, 32, 255).Value, "White Room Appearance"); ImGui::PopFont();
            ImGui::SetCursorPos(ImVec2(bodyX + 22.0f, bodyTop + 62.0f));
            ImGui::TextColored(UI::Light::TextInk, "Theme Accent:");

            struct AccentPreset { const char* name; int r, g, b; };
            static const AccentPreset presets[6] = {
                { "Crimson", 175, 36, 52 }, { "Cobalt", 37, 99, 235 }, { "Emerald", 16, 165, 115 },
                { "Violet", 124, 58, 237 }, { "Amber", 217, 119, 6 }, { "Slate", 71, 85, 105 }
            };
            for (int p = 0; p < 6; ++p) {
                ImGui::SameLine(0.0f, 10.0f); ImGui::PushID(p);
                ImVec4 pCol(presets[p].r / 255.0f, presets[p].g / 255.0f, presets[p].b / 255.0f, 1.0f);
                if (ImGui::ColorButton(presets[p].name, pCol, ImGuiColorEditFlags_NoTooltip, ImVec2(26.0f, 26.0f))) {
                    UI::g_Theme.RainbowTheme = false;
                    UI::g_Theme.R = presets[p].r; UI::g_Theme.G = presets[p].g; UI::g_Theme.B = presets[p].b;
                    TriggerToast(std::string("Theme: ") + presets[p].name);
                }
                UI::ShowTooltip(presets[p].name); ImGui::PopID();
            }

            float colArr[3] = { UI::g_Theme.R / 255.0f, UI::g_Theme.G / 255.0f, UI::g_Theme.B / 255.0f };
            ImGui::SameLine(0.0f, 14.0f); ImGui::SetNextItemWidth(100.0f);
            if (ImGui::ColorEdit3("##CustomAccent", colArr, ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel)) {
                UI::g_Theme.RainbowTheme = false;
                UI::g_Theme.R = ImClamp(static_cast<int>(colArr[0] * 255.0f + 0.5f), 0, 255);
                UI::g_Theme.G = ImClamp(static_cast<int>(colArr[1] * 255.0f + 0.5f), 0, 255);
                UI::g_Theme.B = ImClamp(static_cast<int>(colArr[2] * 255.0f + 0.5f), 0, 255);
            }

            ImGui::SetCursorPos(ImVec2(bodyX + 22.0f, bodyTop + 114.0f)); UI::Toggle2("Animated BG", &UI::g_Theme.AnimatedBg);
            ImGui::SetCursorPos(ImVec2(bodyX + 230.0f, bodyTop + 114.0f)); UI::Toggle2("Rainbow Theme", &UI::g_Theme.RainbowTheme);
            ImGui::SetCursorPos(ImVec2(bodyX + 22.0f, bodyTop + 166.0f));
            if (UI::Toggle2("Always On Top", &UI::g_Theme.AlwaysOnTop)) TriggerToast(UI::g_Theme.AlwaysOnTop ? "Pinned on top" : "TopMost disabled");
            ImGui::SetCursorPos(ImVec2(bodyX + 22.0f, bodyTop + 226.0f));
            if (UI::AnimatedButton("Reset Defaults", ImVec2(150.0f, 38.0f), true)) {
                UI::g_Theme.R = 175; UI::g_Theme.G = 36; UI::g_Theme.B = 52;
                UI::g_Theme.AnimatedBg = true; UI::g_Theme.RainbowTheme = false; UI::g_Theme.AlwaysOnTop = false;
                TriggerToast("White Room defaults restored");
            }
        }

        ImGui::PopClipRect();
        ImGui::PopStyleVar();

        const float barY = winSize.y - footerH;
        draw->AddLine(ImVec2(winPos.x + 18.0f, winPos.y + barY), ImVec2(winPos.x + winSize.x - 18.0f, winPos.y + barY), IM_COL32(200, 206, 220, 200), 1.2f);
        ImGui::SetCursorPos(ImVec2(24.0f, barY + 13.0f));
        ImGui::TextColored(ImColor(88, 94, 110, 255).Value, "made by abde");

        double nowTime = ImGui::GetTime();
        if (!toastText.empty() && nowTime < toastUntil) {
            double rem = toastUntil - nowTime;
            float alphaT = (rem < 0.45) ? static_cast<float>(rem / 0.45) : 1.0f;
            ImVec2 tSz = ImGui::CalcTextSize(toastText.c_str());
            float pillW = ImMin(320.0f, tSz.x + 26.0f);
            float pillX = winPos.x + (winSize.x - pillW) * 0.5f;
            float pillY = winPos.y + barY + 8.0f;
            ImVec2 tMin(pillX, pillY), tMax(pillX + pillW, pillY + 28.0f);
            draw->AddRectFilled(tMin, tMax, IM_COL32(255, 255, 255, static_cast<int>(240.0f * alphaT)), 12.0f);
            draw->AddRect(tMin, tMax, UI::AccentCol(static_cast<int>(215.0f * alphaT)), 12.0f, 0, 1.4f);
            draw->AddText(ImVec2(tMin.x + (pillW - tSz.x) * 0.5f, tMin.y + (28.0f - tSz.y) * 0.5f), IM_COL32(22, 24, 32, static_cast<int>(255.0f * alphaT)), toastText.c_str());
        }

        if (isDownloading && !ImGui::IsPopupOpen("DownloadingPopup")) ImGui::OpenPopup("DownloadingPopup");
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(26.0f, 22.0f));
        ImGui::SetNextWindowSize(ImVec2(360, 128), ImGuiCond_Always);
        if (ImGui::BeginPopupModal("DownloadingPopup", NULL, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) {
            ImVec2 p = ImGui::GetCursorScreenPos();
            UI::DrawSpinner(ImGui::GetWindowDrawList(), ImVec2(p.x + 12.0f, p.y + 12.0f), 10.0f, UI::AccentCol());
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 34.0f);
            ImGui::PushFont(UI::g_Fonts.Title); ImGui::TextColored(UI::AccentVec4(), "Downloading %s...", downloadingToolName.c_str()); ImGui::PopFont();
            ImGui::Dummy(ImVec2(0, 10.0f)); ImGui::TextColored(UI::Light::TextSecondary, "Please wait while the tool downloads.");
            if (!isDownloading) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();

        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(24.0f, 20.0f));
        ImGui::SetNextWindowSize(ImVec2(380, 196), ImGuiCond_Always);
        if (ImGui::BeginPopupModal("BootTimePopup", NULL, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) {
            ImGui::PushFont(UI::g_Fonts.Title); ImGui::TextColored(UI::AccentVec4(), "System Last Boot Time"); ImGui::PopFont();
            ImGui::Dummy(ImVec2(0, 8.0f)); ImGui::Separator(); ImGui::Dummy(ImVec2(0, 10.0f));
            ImGui::TextColored(UI::Light::TextMuted, "Last Boot"); ImGui::SameLine(120.0f); ImGui::TextColored(UI::Light::Cobalt, "%s", bootTimeStr);
            ImGui::Dummy(ImVec2(0, 6.0f));
            ImGui::TextColored(UI::Light::TextMuted, "Uptime"); ImGui::SameLine(120.0f); ImGui::TextColored(UI::Light::Emerald, "%s", uptimeStr);
            ImGui::SetCursorPosY(140.0f); ImGui::SetCursorPosX((380.0f - 120.0f) * 0.5f);
            if (UI::AnimatedButton("Close", ImVec2(120.0f, 36.0f), true)) ImGui::CloseCurrentPopup();
            ImGui::SetItemDefaultFocus();
            ImGui::EndPopup();
        }
        ImGui::PopStyleVar();

        ImGui::End();

        ImGui::Render();
        const float clearColor[4] = { 0.965f, 0.973f, 0.984f, 1.0f };
        g_pd3dDeviceContext->OMSetRenderTargets(1, &g_mainRenderTargetView, nullptr);
        g_pd3dDeviceContext->ClearRenderTargetView(g_mainRenderTargetView, clearColor);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());

        g_pSwapChain->Present(1, 0);
    }

    UI::TextureManager::Shutdown();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();

    CleanupDeviceD3D();
    ::DestroyWindow(hwnd);
    ::UnregisterClassW(wc.lpszClassName, wc.hInstance);

    return 0;
}

bool CreateDeviceD3D(HWND hWnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferDesc.RefreshRate.Numerator = 60;
    sd.BufferDesc.RefreshRate.Denominator = 1;
    sd.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_MODE_SWITCH;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hWnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL featureLevel;
    const D3D_FEATURE_LEVEL featureLevelArray[2] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
    HRESULT res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    if (res == DXGI_ERROR_UNSUPPORTED) {
        res = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
            featureLevelArray, 2, D3D11_SDK_VERSION, &sd, &g_pSwapChain, &g_pd3dDevice, &featureLevel, &g_pd3dDeviceContext);
    }
    if (res != S_OK) return false;
    CreateRenderTarget();
    return true;
}

void CleanupDeviceD3D() {
    CleanupRenderTarget();
    if (g_pSwapChain) { g_pSwapChain->Release(); g_pSwapChain = nullptr; }
    if (g_pd3dDeviceContext) { g_pd3dDeviceContext->Release(); g_pd3dDeviceContext = nullptr; }
    if (g_pd3dDevice) { g_pd3dDevice->Release(); g_pd3dDevice = nullptr; }
}

void CreateRenderTarget() {
    ID3D11Texture2D* pBackBuffer = nullptr;
    g_pSwapChain->GetBuffer(0, IID_PPV_ARGS(&pBackBuffer));
    if (pBackBuffer) { g_pd3dDevice->CreateRenderTargetView(pBackBuffer, nullptr, &g_mainRenderTargetView); pBackBuffer->Release(); }
}

void CleanupRenderTarget() {
    if (g_mainRenderTargetView) { g_mainRenderTargetView->Release(); g_mainRenderTargetView = nullptr; }
}

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

LRESULT WINAPI WndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (ImGui_ImplWin32_WndProcHandler(hWnd, msg, wParam, lParam)) return true;

    switch (msg) {
    case WM_NCCALCSIZE:
        if (wParam == TRUE) {
            if (IsZoomed(hWnd)) {
                NCCALCSIZE_PARAMS* p = reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam);
                HMONITOR hMon = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
                MONITORINFO mi = { sizeof(mi) };
                if (GetMonitorInfoW(hMon, &mi)) p->rgrc[0] = mi.rcWork;
            }
            return 0;
        }
        break;
    case WM_GETMINMAXINFO: {
        MINMAXINFO* mmi = reinterpret_cast<MINMAXINFO*>(lParam);
        mmi->ptMinTrackSize.x = 960;
        mmi->ptMinTrackSize.y = 620;
        return 0;
    }
    case WM_NCHITTEST: {
        if (!IsZoomed(hWnd)) {
            RECT rc; GetWindowRect(hWnd, &rc);
            POINT pt = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            const int border = 6;
            bool left = pt.x < rc.left + border, right = pt.x >= rc.right - border;
            bool top = pt.y < rc.top + border, bottom = pt.y >= rc.bottom - border;
            if (top && left) return HTTOPLEFT; if (top && right) return HTTOPRIGHT;
            if (bottom && left) return HTBOTTOMLEFT; if (bottom && right) return HTBOTTOMRIGHT;
            if (left) return HTLEFT; if (right) return HTRIGHT;
            if (top) return HTTOP; if (bottom) return HTBOTTOM;
        }
        break;
    }
    case WM_SIZE:
        if (g_pd3dDevice != nullptr && wParam != SIZE_MINIMIZED) {
            CleanupRenderTarget();
            g_pSwapChain->ResizeBuffers(0, (UINT)LOWORD(lParam), (UINT)HIWORD(lParam), DXGI_FORMAT_UNKNOWN, 0);
            CreateRenderTarget();
        }
        return 0;
    case WM_SYSCOMMAND:
        if ((wParam & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY:
        ::PostQuitMessage(0);
        return 0;
    }
    return ::DefWindowProcW(hWnd, msg, wParam, lParam);
}
