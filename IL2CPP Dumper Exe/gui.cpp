#define _CRT_SECURE_NO_WARNINGS
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif

#include "gui.h"
#include "dumper.h"
#include "dump_config.h"
#include "updater.h"
#include "version.h"
#include "../shared/dump_util.h"

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>

#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "ole32.lib")

namespace fs = std::filesystem;

namespace {

// Cool graphite — keep it flat and quiet.
constexpr COLORREF COL_BG = RGB(14, 14, 16);
constexpr COLORREF COL_SURFACE = RGB(22, 22, 26);
constexpr COLORREF COL_SURFACE2 = RGB(28, 28, 34);
constexpr COLORREF COL_BORDER = RGB(48, 48, 56);
constexpr COLORREF COL_BORDER_H = RGB(90, 90, 102);
constexpr COLORREF COL_TEXT = RGB(232, 232, 236);
constexpr COLORREF COL_MUTED = RGB(120, 120, 132);
constexpr COLORREF COL_DIM = RGB(72, 72, 82);
constexpr COLORREF COL_BTN = RGB(32, 32, 38);
constexpr COLORREF COL_BTN_H = RGB(44, 44, 52);
constexpr COLORREF COL_PRIMARY = RGB(238, 238, 242);
constexpr COLORREF COL_PRIMARY_H = RGB(255, 255, 255);
constexpr COLORREF COL_ON_PRIMARY = RGB(18, 18, 20);
constexpr COLORREF COL_OK = RGB(140, 200, 150);
constexpr COLORREF COL_LINE = RGB(36, 36, 42);
constexpr COLORREF COL_FOCUS = RGB(176, 176, 196);
constexpr COLORREF COL_CHIP_ON = RGB(40, 40, 48);
constexpr COLORREF COL_CHIP_ON_H = RGB(50, 50, 60);
constexpr COLORREF COL_CHIP_ON_BORDER = RGB(72, 72, 84);

// Spacing sits on a 4px grid. Radius is the real corner radius (RoundFill doubles it for GDI).
constexpr int kPage = 32;        // page edge
constexpr int kGap = 12;         // gap between siblings
constexpr int kPad = 20;         // padding inside panels
constexpr int kRadiusControl = 8;
constexpr int kRadiusPanel = 12;
constexpr int kControlH = 40;
constexpr int kDropH = 96;
constexpr int kChipH = 28;
constexpr int kChipGap = 8;
constexpr int kOptCount = 13;

enum : int {
    ID_DROP_ASM = 1001,
    ID_DROP_META,
    ID_BTN_DUMP,
    ID_BTN_BROWSE_ASM,
    ID_BTN_BROWSE_META,
    ID_BTN_UPDATE,
    ID_BTN_SET_OUT,
    ID_BTN_OPEN_OUT,
    ID_OUT_PATH,
    ID_OPT_UNITY,
    ID_OPT_CPP,
    ID_OPT_CS,
    ID_OPT_RS,
    ID_OPT_PY,
    ID_OPT_JSON,
    ID_OPT_INDEX,
    ID_OPT_IMAGES,
    ID_OPT_SCRIPTS,
    ID_OPT_STUBS,
    ID_OPT_STRINGS,
    ID_OPT_DIFF,
    ID_OPT_BODIES,
    ID_LOG,
    ID_BTN_COPY_LOG,
    ID_BTN_CLEAR_LOG,
};

enum : UINT {
    MSG_FLUSH_LOG = WM_APP + 1,
    MSG_REFRESH = WM_APP + 2,
    MSG_OFFER_UPDATE = WM_APP + 3,
};

struct Ui {
    HWND hwnd = nullptr;
    HWND logEdit = nullptr;
    HFONT fontUi = nullptr;
    HFONT fontTitle = nullptr;
    HFONT fontLabel = nullptr;
    HFONT fontMono = nullptr;
    HFONT fontBtn = nullptr;
    HBRUSH brLog = nullptr;

    std::wstring assembly;
    std::wstring metadata;
    std::wstring output;
    std::wstring lastDump;      // last stamped dump folder (Open uses this)

    RECT rcAsm{}, rcMeta{}, rcDump{}, rcUpdate{}, rcSetOut{}, rcOpenOut{};
    RECT rcBrowseAsm{}, rcBrowseMeta{};
    RECT rcOutPath{}, rcOpts{};
    RECT rcOpt[kOptCount]{};
    RECT rcLogFrame{};
    RECT rcCopyLog{}, rcClearLog{};

    DumpConfig cfg{};

    int hover = 0;
    int focusId = 0;            // keyboard focus (a control id from FocusOrder)
    bool focusVisible = false;  // ring shows only after keyboard use
    std::atomic<bool> dumping{ false };
    std::atomic<bool> updateBusy{ false };
    std::atomic<bool> alive{ true };

    std::mutex logMu;
    std::wstring logPending;
    UpdateInfo lastUpdate{};
};

struct OptDef {
    int id;
    const wchar_t* label;
    bool DumpConfig::* flag;
};

constexpr OptDef kOpts[] = {
    { ID_OPT_UNITY,   L"Unity/System", &DumpConfig::include_unity_engine },
    { ID_OPT_CPP,     L"C++",          &DumpConfig::emit_cpp },
    { ID_OPT_CS,      L"C#",           &DumpConfig::emit_cs },
    { ID_OPT_RS,      L"Rust",         &DumpConfig::emit_rs },
    { ID_OPT_PY,      L"Python",       &DumpConfig::emit_py },
    { ID_OPT_JSON,    L"JSON",         &DumpConfig::emit_json },
    { ID_OPT_INDEX,   L"Index",        &DumpConfig::emit_index },
    { ID_OPT_IMAGES,  L"Images",       &DumpConfig::emit_images },
    { ID_OPT_SCRIPTS, L"Scripts",      &DumpConfig::emit_scripts },
    { ID_OPT_STUBS,   L"Stubs",        &DumpConfig::emit_stubs },
    { ID_OPT_STRINGS, L"Strings",      &DumpConfig::emit_strings },
    { ID_OPT_DIFF,    L"Diff",         &DumpConfig::emit_diff },
    { ID_OPT_BODIES,  L"Bodies",       &DumpConfig::emit_method_bodies },
};
static_assert(sizeof(kOpts) / sizeof(kOpts[0]) == kOptCount, "opt rect array size");

Ui g;

bool* OptFlag(int id) {
    for (const auto& o : kOpts) {
        if (o.id == id) return &(g.cfg.*(o.flag));
    }
    return nullptr;
}

bool AnyEmitEnabled() {
    return g.cfg.emit_cpp || g.cfg.emit_cs || g.cfg.emit_rs || g.cfg.emit_py ||
           g.cfg.emit_json || g.cfg.emit_index || g.cfg.emit_images ||
           g.cfg.emit_scripts || g.cfg.emit_stubs || g.cfg.emit_strings ||
           g.cfg.emit_diff || g.cfg.emit_method_bodies;
}

bool IsFilterOnlyOpt(int id) {
    return id == ID_OPT_UNITY || id == ID_OPT_BODIES;
}

bool UiAlive() {
    return g.alive.load() && g.hwnd != nullptr;
}

void PostUi(UINT msg) {
    if (UiAlive()) PostMessageW(g.hwnd, msg, 0, 0);
}

std::wstring PsSingleQuoted(const std::wstring& path) {
    std::wstring out = L"'";
    for (wchar_t c : path) {
        if (c == L'\'') out += L"''";
        else out += c;
    }
    out += L"'";
    return out;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

std::wstring DesktopGameDumpW() {
    wchar_t desktop[MAX_PATH]{};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_DESKTOP, nullptr, SHGFP_TYPE_CURRENT, desktop))) {
        return std::wstring(desktop) + L"\\GameDump";
    }
    return L"C:\\GameDump";
}

fs::path SettingsPath() {
    wchar_t appdata[MAX_PATH]{};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, appdata))) {
        return {};
    }
    return fs::path(appdata) / L"IL2CPP-Dumper" / L"settings.ini";
}

void SaveSettings() {
    const fs::path path = SettingsPath();
    if (path.empty()) return;
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream out(path);
    if (!out) return;
    auto yn = [](bool v) { return v ? "1" : "0"; };
    out << "assembly=" << WideToUtf8(g.assembly) << "\n";
    out << "metadata=" << WideToUtf8(g.metadata) << "\n";
    out << "output=" << WideToUtf8(g.output) << "\n";
    out << "unity=" << yn(g.cfg.include_unity_engine) << "\n";
    out << "cpp=" << yn(g.cfg.emit_cpp) << "\n";
    out << "cs=" << yn(g.cfg.emit_cs) << "\n";
    out << "rs=" << yn(g.cfg.emit_rs) << "\n";
    out << "py=" << yn(g.cfg.emit_py) << "\n";
    out << "json=" << yn(g.cfg.emit_json) << "\n";
    out << "index=" << yn(g.cfg.emit_index) << "\n";
    out << "images=" << yn(g.cfg.emit_images) << "\n";
    out << "scripts=" << yn(g.cfg.emit_scripts) << "\n";
    out << "stubs=" << yn(g.cfg.emit_stubs) << "\n";
    out << "strings=" << yn(g.cfg.emit_strings) << "\n";
    out << "diff=" << yn(g.cfg.emit_diff) << "\n";
    out << "bodies=" << yn(g.cfg.emit_method_bodies) << "\n";
}

bool ParseBool(const std::string& v) {
    return v == "1" || v == "true" || v == "yes" || v == "on";
}

void LoadSettings() {
    const fs::path path = SettingsPath();
    if (path.empty()) return;
    std::ifstream in(path);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const std::string val = line.substr(eq + 1);
        auto asPath = [&](std::wstring& dest) {
            if (val.empty()) return;
            std::error_code ec;
            if (fs::exists(fs::path(val), ec)) dest = Utf8ToWide(val);
        };
        if (key == "assembly") asPath(g.assembly);
        else if (key == "metadata") asPath(g.metadata);
        else if (key == "output") {
            if (!val.empty()) g.output = Utf8ToWide(val);
        } else if (key == "unity") g.cfg.include_unity_engine = ParseBool(val);
        else if (key == "cpp") g.cfg.emit_cpp = ParseBool(val);
        else if (key == "cs") g.cfg.emit_cs = ParseBool(val);
        else if (key == "rs") g.cfg.emit_rs = ParseBool(val);
        else if (key == "py") g.cfg.emit_py = ParseBool(val);
        else if (key == "json") g.cfg.emit_json = ParseBool(val);
        else if (key == "index") g.cfg.emit_index = ParseBool(val);
        else if (key == "images") g.cfg.emit_images = ParseBool(val);
        else if (key == "scripts") g.cfg.emit_scripts = ParseBool(val);
        else if (key == "stubs") g.cfg.emit_stubs = ParseBool(val);
        else if (key == "strings") g.cfg.emit_strings = ParseBool(val);
        else if (key == "diff") g.cfg.emit_diff = ParseBool(val);
        else if (key == "bodies") g.cfg.emit_method_bodies = ParseBool(val);
    }
}

void AppendLog(const std::wstring& line);

void MaybeWarnArch() {
    if (g.assembly.empty()) return;
    const std::string hint = dump_util::ArchHint(WideToUtf8(g.assembly));
    if (!hint.empty()) AppendLog(L"[*] " + Utf8ToWide(hint));
}

bool IsMetadataFileW(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    uint32_t magic = 0;
    in.read(reinterpret_cast<char*>(&magic), 4);
    return magic == 0xFAB11BAFu;
}

bool FindNamedDll(const fs::path& folder, int depth, fs::path& assembly) {
    if (depth < 0) return false;
    for (const wchar_t* name : { L"GameAssembly.dll", L"UserAssembly.dll" }) {
        const fs::path p = folder / name;
        if (fs::exists(p) && fs::is_regular_file(p)) {
            assembly = p;
            return true;
        }
    }
    if (depth == 0) return false;
    std::error_code ec;
    for (auto& ent : fs::directory_iterator(folder, ec)) {
        if (ec) break;
        if (!ent.is_directory(ec)) continue;
        auto name = ent.path().filename().wstring();
        if (name == L"." || name == L".." || name == L"MonoBleedingEdge") continue;
        if (FindNamedDll(ent.path(), depth - 1, assembly)) return true;
    }
    return false;
}

bool FindMetadataNear(const fs::path& folder, fs::path& metadata) {
    const fs::path candidates[] = {
        folder / L"global-metadata.dat",
        folder / L"il2cpp_data" / L"Metadata" / L"global-metadata.dat",
        folder / L"Data" / L"il2cpp_data" / L"Metadata" / L"global-metadata.dat",
    };
    for (const auto& c : candidates) {
        if (fs::exists(c)) { metadata = c; return true; }
    }
    std::error_code ec;
    for (auto& ent : fs::directory_iterator(folder, ec)) {
        if (ec) break;
        if (!ent.is_directory(ec)) continue;
        auto name = ent.path().filename().wstring();
        if (name.size() > 5 && name.substr(name.size() - 5) == L"_Data") {
            auto m = ent.path() / L"il2cpp_data" / L"Metadata" / L"global-metadata.dat";
            if (fs::exists(m)) { metadata = m; return true; }
        }
    }
    return false;
}

bool FindInFolder(const fs::path& folder, fs::path& assembly, fs::path& metadata) {
    FindNamedDll(folder, 3, assembly);
    FindMetadataNear(folder, metadata);
    if (!assembly.empty() && metadata.empty()) {
        FindMetadataNear(assembly.parent_path(), metadata);
        if (metadata.empty() && assembly.parent_path().has_parent_path())
            FindMetadataNear(assembly.parent_path().parent_path(), metadata);
    }
    return !assembly.empty() && !metadata.empty();
}

void AppendLog(const std::wstring& line) {
    std::lock_guard lock(g.logMu);
    if (!g.logPending.empty() && g.logPending.back() != L'\n') g.logPending.push_back(L'\n');
    g.logPending += line;
    if (!line.empty() && line.back() != L'\n') g.logPending.push_back(L'\n');
    PostUi(MSG_FLUSH_LOG);
}

void AppendLogUtf8(const std::string& line) {
    AppendLog(Utf8ToWide(line));
}

void FlushLogToEdit() {
    std::wstring chunk;
    {
        std::lock_guard lock(g.logMu);
        chunk.swap(g.logPending);
    }
    if (chunk.empty() || !g.logEdit) return;
    std::wstring crlf;
    crlf.reserve(chunk.size() + 16);
    for (wchar_t c : chunk) {
        if (c == L'\n') crlf += L'\r';
        crlf += c;
    }
    chunk.swap(crlf);
    int len = GetWindowTextLengthW(g.logEdit);
    SendMessageW(g.logEdit, EM_SETSEL, len, len);
    SendMessageW(g.logEdit, EM_REPLACESEL, FALSE, (LPARAM)chunk.c_str());
}

void CopyLogToClipboard() {
    if (!g.logEdit) return;
    FlushLogToEdit();
    const int len = GetWindowTextLengthW(g.logEdit);
    std::wstring text(static_cast<size_t>(len), L'\0');
    if (len > 0) GetWindowTextW(g.logEdit, text.data(), len + 1);
    if (!OpenClipboard(g.hwnd)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) {
        CloseClipboard();
        return;
    }
    if (void* dest = GlobalLock(mem)) {
        memcpy(dest, text.c_str(), bytes);
        GlobalUnlock(mem);
    }
    SetClipboardData(CF_UNICODETEXT, mem);
    CloseClipboard();
    AppendLog(L"[+] copied console");
}

void ClearLog() {
    {
        std::lock_guard lock(g.logMu);
        g.logPending.clear();
    }
    if (g.logEdit) SetWindowTextW(g.logEdit, L"");
    AppendLog(L"[+] console cleared");
}

void Layout(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    const int top = 96;   // below the header hairline at y=80

    g.rcAsm = { kPage, top, w - kPage, top + kDropH };
    g.rcMeta = { kPage, top + kDropH + kGap, w - kPage, top + kDropH * 2 + kGap };

    const int browseW = 88;
    const int browseH = 32;
    const int browseY = (kDropH - browseH) / 2;
    g.rcBrowseAsm = { g.rcAsm.right - browseW - kPad, g.rcAsm.top + browseY,
                      g.rcAsm.right - kPad, g.rcAsm.top + browseY + browseH };
    g.rcBrowseMeta = { g.rcMeta.right - browseW - kPad, g.rcMeta.top + browseY,
                       g.rcMeta.right - kPad, g.rcMeta.top + browseY + browseH };

    const int rowY = g.rcMeta.bottom + 16;
    const int dumpW = 160;
    const int sideW = 112;
    g.rcDump = { kPage, rowY, kPage + dumpW, rowY + kControlH };
    g.rcUpdate = { kPage + dumpW + kGap, rowY, kPage + dumpW + kGap + sideW, rowY + kControlH };
    g.rcSetOut = { kPage + dumpW + kGap * 2 + sideW, rowY,
                   kPage + dumpW + kGap * 2 + sideW * 2, rowY + kControlH };
    g.rcOpenOut = { kPage + dumpW + kGap * 3 + sideW * 2, rowY,
                    kPage + dumpW + kGap * 3 + sideW * 3, rowY + kControlH };

    const int outY = rowY + kControlH + kGap;
    const int outH = 36;
    g.rcOutPath = { kPage, outY, w - kPage, outY + outH };

    // Option chips wrap under the output path: dot, label, 12px padding each side.
    int ox = kPage;
    int oy = outY + outH + kGap;
    const int maxX = w - kPage;
    HDC measure = GetDC(hwnd);
    HFONT oldFont = (HFONT)SelectObject(measure, g.fontLabel ? g.fontLabel : GetStockObject(DEFAULT_GUI_FONT));
    for (int i = 0; i < kOptCount; ++i) {
        SIZE sz{};
        GetTextExtentPoint32W(measure, kOpts[i].label, (int)wcslen(kOpts[i].label), &sz);
        const int chipW = sz.cx + 36;
        if (ox + chipW > maxX && ox > kPage) {
            ox = kPage;
            oy += kChipH + kChipGap;
        }
        g.rcOpt[i] = { ox, oy, ox + chipW, oy + kChipH };
        ox += chipW + kChipGap;
    }
    SelectObject(measure, oldFont);
    ReleaseDC(hwnd, measure);

    g.rcOpts = { kPage, outY + outH + kGap, w - kPage, oy + kChipH };

    const int logTop = g.rcOpts.bottom + 16;
    g.rcLogFrame = { kPage, logTop, w - kPage, h - kPage };
    const int logBtnW = 56;
    const int logBtnH = 24;
    const int logBtnY = logTop + 8;
    g.rcClearLog = { w - kPage - 16 - logBtnW, logBtnY,
                     w - kPage - 16, logBtnY + logBtnH };
    g.rcCopyLog = { g.rcClearLog.left - 8 - logBtnW, logBtnY,
                    g.rcClearLog.left - 8, logBtnY + logBtnH };
    if (g.logEdit) {
        const int pad = 16;
        const int labelH = 40;
        MoveWindow(g.logEdit, kPage + pad, logTop + labelH,
                   w - kPage * 2 - pad * 2, h - kPage - pad - (logTop + labelH), TRUE);
    }
}
HFONT MakeFont(int px, int weight, const wchar_t* face, bool mono = false) {
    return CreateFontW(-px, 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, (mono ? FIXED_PITCH | FF_MODERN : DEFAULT_PITCH | FF_SWISS), face);
}

void FillRectColor(HDC hdc, const RECT& r, COLORREF c) {
    HBRUSH br = CreateSolidBrush(c);
    FillRect(hdc, &r, br);
    DeleteObject(br);
}

// `radius` is the visual corner radius; GDI's RoundRect takes the corner ellipse diameter.
void RoundFill(HDC hdc, const RECT& r, int radius, COLORREF fill, COLORREF border) {
    HBRUSH br = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBr = SelectObject(hdc, br);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    RoundRect(hdc, r.left, r.top, r.right, r.bottom, radius * 2, radius * 2);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(br);
    DeleteObject(pen);
}

void FillDot(HDC hdc, int x, int cy, int size, COLORREF c) {
    HBRUSH br = CreateSolidBrush(c);
    HPEN pen = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ oldBr = SelectObject(hdc, br);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    Ellipse(hdc, x, cy - size / 2, x + size, cy + size / 2);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(br);
    DeleteObject(pen);
}
void DrawTextIn(HDC hdc, const RECT& r, const wchar_t* text, COLORREF color, HFONT font, UINT fmt) {
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, color);
    HGDIOBJ old = SelectObject(hdc, font);
    RECT rr = r;
    DrawTextW(hdc, text, -1, &rr, fmt);
    SelectObject(hdc, old);
}

void DrawHLine(HDC hdc, int x1, int x2, int y, COLORREF c) {
    HPEN pen = CreatePen(PS_SOLID, 1, c);
    HGDIOBJ old = SelectObject(hdc, pen);
    MoveToEx(hdc, x1, y, nullptr);
    LineTo(hdc, x2, y);
    SelectObject(hdc, old);
    DeleteObject(pen);
}

std::wstring DisplayName(const std::wstring& path) {
    if (path.empty()) return {};
    size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return path;
    return path.substr(slash + 1);
}

bool PtIn(const RECT& r, int x, int y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

int HitTest(int x, int y) {
    if (PtIn(g.rcDump, x, y)) return ID_BTN_DUMP;
    if (PtIn(g.rcUpdate, x, y)) return ID_BTN_UPDATE;
    if (PtIn(g.rcSetOut, x, y)) return ID_BTN_SET_OUT;
    if (PtIn(g.rcOpenOut, x, y)) return ID_BTN_OPEN_OUT;
    if (PtIn(g.rcBrowseAsm, x, y)) return ID_BTN_BROWSE_ASM;
    if (PtIn(g.rcBrowseMeta, x, y)) return ID_BTN_BROWSE_META;
    if (PtIn(g.rcCopyLog, x, y)) return ID_BTN_COPY_LOG;
    if (PtIn(g.rcClearLog, x, y)) return ID_BTN_CLEAR_LOG;
    for (int i = 0; i < kOptCount; ++i) {
        if (PtIn(g.rcOpt[i], x, y)) return kOpts[i].id;
    }
    if (PtIn(g.rcOutPath, x, y)) return ID_OUT_PATH;
    if (PtIn(g.rcAsm, x, y)) return ID_DROP_ASM;
    if (PtIn(g.rcMeta, x, y)) return ID_DROP_META;
    return 0;
}

void DrawChip(HDC hdc, const RECT& r, const wchar_t* label, bool on, bool hover) {
    COLORREF fill, border, text;
    if (on) {
        fill = hover ? COL_CHIP_ON_H : COL_CHIP_ON;
        border = COL_CHIP_ON_BORDER;
        text = COL_TEXT;
    } else {
        fill = hover ? COL_BTN : COL_BG;
        border = hover ? COL_BORDER_H : COL_BORDER;
        text = COL_MUTED;
    }
    RoundFill(hdc, r, kRadiusControl, fill, border);
    const int cy = (r.top + r.bottom) / 2;
    if (on) FillDot(hdc, r.left + 12, cy, 6, COL_TEXT);
    RECT tr = { r.left + 24, r.top, r.right - 12, r.bottom };
    DrawTextIn(hdc, tr, label, text, g.fontLabel, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

void DrawPrimaryBtn(HDC hdc, const RECT& r, const wchar_t* label, bool hover, bool enabled) {
    if (!enabled) {
        RoundFill(hdc, r, kRadiusControl, COL_BTN, COL_BORDER);
        DrawTextIn(hdc, r, label, COL_DIM, g.fontBtn, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        return;
    }
    const COLORREF fill = hover ? COL_PRIMARY_H : COL_PRIMARY;
    RoundFill(hdc, r, kRadiusControl, fill, fill);
    DrawTextIn(hdc, r, label, COL_ON_PRIMARY, g.fontBtn, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void DrawGhostBtn(HDC hdc, const RECT& r, const wchar_t* label, bool hover, bool enabled) {
    COLORREF fill = hover && enabled ? COL_BTN_H : COL_BTN;
    COLORREF border = hover && enabled ? COL_BORDER_H : COL_BORDER;
    RoundFill(hdc, r, kRadiusControl, fill, border);
    DrawTextIn(hdc, r, label, enabled ? COL_TEXT : COL_DIM, g.fontBtn,
               DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

// A drop zone: status dot + label, then the picked file name and its full path.
void DrawDropZone(HDC hdc, const RECT& r, const wchar_t* label, const wchar_t* hint,
                  const std::wstring& path, bool hover) {
    const bool filled = !path.empty();
    RoundFill(hdc, r, kRadiusPanel, hover ? COL_SURFACE2 : COL_SURFACE,
              hover ? COL_BORDER_H : COL_BORDER);

    const int right = r.right - kPad - 88 - kPad;   // leave room for Browse
    RECT titleRc = { r.left + kPad, r.top + 16, right, r.top + 36 };
    FillDot(hdc, r.left + kPad, (titleRc.top + titleRc.bottom) / 2, 8, filled ? COL_OK : COL_DIM);
    titleRc.left += 20;
    DrawTextIn(hdc, titleRc, label, COL_MUTED, g.fontLabel, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    RECT pathRc = { r.left + kPad, r.top + 40, right, r.bottom - 16 };
    if (filled) {
        std::wstring name = DisplayName(path);
        RECT nameRc = { pathRc.left, pathRc.top, pathRc.right, pathRc.top + 24 };
        RECT fullRc = { pathRc.left, pathRc.top + 24, pathRc.right, pathRc.bottom };
        DrawTextIn(hdc, nameRc, name.c_str(), COL_TEXT, g.fontUi,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawTextIn(hdc, fullRc, path.c_str(), COL_MUTED, g.fontLabel,
                   DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_PATH_ELLIPSIS);
    } else {
        DrawTextIn(hdc, pathRc, hint, COL_MUTED, g.fontUi, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
}

const RECT* RectForId(int id);
void DrawFocusRing(HDC hdc, const RECT& r);

void Paint(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    FillRectColor(mem, rc, COL_BG);

    RECT title = { kPage, 20, rc.right - 120, 52 };
    DrawTextIn(mem, title, L"IL2CPP Dumper", COL_TEXT, g.fontTitle, DT_LEFT | DT_SINGLELINE);
    RECT sub = { kPage, 56, rc.right - kPage, 72 };
    DrawTextIn(mem, sub, L"Offline metadata export  \u00B7  drop files or browse",
               COL_MUTED, g.fontLabel, DT_LEFT | DT_SINGLELINE);

    RECT ver = { kPage, 20, rc.right - kPage, 52 };
    std::wstring verText = L"v" DUMPER_VERSION_W;
    DrawTextIn(mem, ver, verText.c_str(), COL_MUTED, g.fontLabel, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);

    DrawHLine(mem, kPage, rc.right - kPage, 80, COL_LINE);

    DrawDropZone(mem, g.rcAsm, L"Assembly", L"GameAssembly.dll  \u00B7  UserAssembly.dll  \u00B7  game folder",
                 g.assembly, g.hover == ID_DROP_ASM || g.hover == ID_BTN_BROWSE_ASM);
    DrawDropZone(mem, g.rcMeta, L"Metadata", L"global-metadata.dat",
                 g.metadata, g.hover == ID_DROP_META || g.hover == ID_BTN_BROWSE_META);

    DrawGhostBtn(mem, g.rcBrowseAsm, L"Browse", g.hover == ID_BTN_BROWSE_ASM, !g.dumping);
    DrawGhostBtn(mem, g.rcBrowseMeta, L"Browse", g.hover == ID_BTN_BROWSE_META, !g.dumping);

    const bool canDump = !g.dumping && !g.assembly.empty() && !g.metadata.empty() && AnyEmitEnabled();
    DrawPrimaryBtn(mem, g.rcDump, g.dumping ? L"Dumping" : L"Start dump",
                  g.hover == ID_BTN_DUMP, canDump);
    DrawGhostBtn(mem, g.rcUpdate, g.updateBusy ? L"Checking" : L"Updates",
                 g.hover == ID_BTN_UPDATE, !g.updateBusy);
    DrawGhostBtn(mem, g.rcSetOut, L"Set folder", g.hover == ID_BTN_SET_OUT, !g.dumping);
    DrawGhostBtn(mem, g.rcOpenOut, L"Open", g.hover == ID_BTN_OPEN_OUT, true);

    {
        const bool hoverOut = g.hover == ID_OUT_PATH || g.hover == ID_BTN_SET_OUT;
        RoundFill(mem, g.rcOutPath, kRadiusControl, hoverOut ? COL_SURFACE2 : COL_SURFACE,
                  hoverOut ? COL_BORDER_H : COL_BORDER);
        RECT label = { g.rcOutPath.left + 16, g.rcOutPath.top, g.rcOutPath.left + 80, g.rcOutPath.bottom };
        DrawTextIn(mem, label, L"Output", COL_MUTED, g.fontLabel, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        RECT pathRc = { g.rcOutPath.left + 80, g.rcOutPath.top, g.rcOutPath.right - 16, g.rcOutPath.bottom };
        const std::wstring outText = g.output.empty() ? DesktopGameDumpW() : g.output;
        DrawTextIn(mem, pathRc, outText.c_str(), COL_TEXT, g.fontUi,
                   DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_PATH_ELLIPSIS);
    }

    for (int i = 0; i < kOptCount; ++i) {
        const bool on = g.cfg.*(kOpts[i].flag);
        DrawChip(mem, g.rcOpt[i], kOpts[i].label, on, g.hover == kOpts[i].id);
    }

    RoundFill(mem, g.rcLogFrame, kRadiusPanel, COL_SURFACE, COL_BORDER);
    RECT logLabel = { g.rcLogFrame.left + 16, g.rcLogFrame.top + 12,
                      g.rcCopyLog.left - 12, g.rcLogFrame.top + 32 };
    DrawTextIn(mem, logLabel, L"Console", COL_MUTED, g.fontLabel, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    DrawGhostBtn(mem, g.rcCopyLog, L"Copy", g.hover == ID_BTN_COPY_LOG, true);
    DrawGhostBtn(mem, g.rcClearLog, L"Clear", g.hover == ID_BTN_CLEAR_LOG, true);

    if (g.focusVisible) {
        if (const RECT* fr = RectForId(g.focusId)) DrawFocusRing(mem, *fr);
    }

    BitBlt(hdc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}
std::wstring ShowAndGetPath(IFileOpenDialog* dlg, HWND owner) {
    std::wstring result;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                result = path;
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dlg->Release();
    return result;
}

std::wstring OpenFileDialog(HWND owner, bool assemblySlot) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }

    DWORD options = 0;
    dlg->GetOptions(&options);
    dlg->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_FILEMUSTEXIST);

    if (assemblySlot) {
        dlg->SetTitle(L"Select GameAssembly.dll or UserAssembly.dll");
        COMDLG_FILTERSPEC filters[] = {
            { L"DLL files", L"*.dll" },
            { L"GameAssembly", L"GameAssembly.dll;UserAssembly.dll" },
            { L"All files", L"*.*" },
        };
        dlg->SetFileTypes(ARRAYSIZE(filters), filters);
        dlg->SetFileTypeIndex(1);
        dlg->SetDefaultExtension(L"dll");
    } else {
        dlg->SetTitle(L"Select global-metadata.dat");
        COMDLG_FILTERSPEC filters[] = {
            { L"DAT files", L"*.dat" },
            { L"Metadata", L"global-metadata.dat" },
            { L"All files", L"*.*" },
        };
        dlg->SetFileTypes(ARRAYSIZE(filters), filters);
        dlg->SetFileTypeIndex(1);
        dlg->SetDefaultExtension(L"dat");
    }

    return ShowAndGetPath(dlg, owner);
}


std::wstring OpenFolderDialog(HWND owner, const wchar_t* title = L"Select game folder") {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&dlg))) || !dlg) {
        return {};
    }

    DWORD options = 0;
    dlg->GetOptions(&options);
    dlg->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(title ? title : L"Select folder");

    return ShowAndGetPath(dlg, owner);
}


void AssignDroppedPath(const fs::path& path, bool preferAsmSlot) {
    std::error_code ec;
    if (fs::is_directory(path, ec)) {
        fs::path a, m;
        if (FindInFolder(path, a, m)) {
            if (!a.empty()) g.assembly = a.wstring();
            if (!m.empty()) g.metadata = m.wstring();
            AppendLog(L"[+] resolved from folder: " + path.wstring());
            MaybeWarnArch();
            SaveSettings();
        } else {
            AppendLog(L"[!] could not find assembly/metadata in folder");
        }
        return;
    }
    if (!fs::is_regular_file(path, ec)) return;

    auto name = path.filename().wstring();
    for (auto& c : name) c = (wchar_t)towlower(c);

    if (IsMetadataFileW(path) || name == L"global-metadata.dat") {
        g.metadata = path.wstring();
        AppendLog(L"[+] metadata: " + path.wstring());
        SaveSettings();
        return;
    }
    bool looksDll = false;
    if (name.size() >= 4) {
        auto ext = name.substr(name.size() - 4);
        looksDll = (ext == L".dll");
    }
    if (name == L"gameassembly.dll" || name == L"userassembly.dll" || looksDll) {
        g.assembly = path.wstring();
        AppendLog(L"[+] assembly: " + path.wstring());
        MaybeWarnArch();
        SaveSettings();
        return;
    }
    if (preferAsmSlot || g.assembly.empty()) {
        g.assembly = path.wstring();
        AppendLog(L"[+] assembly: " + path.wstring());
        MaybeWarnArch();
    } else {
        g.metadata = path.wstring();
        AppendLog(L"[+] metadata: " + path.wstring());
    }
    SaveSettings();
}

void PickOutputFolder() {
    auto f = OpenFolderDialog(g.hwnd, L"Select dump output folder");
    if (f.empty()) return;
    g.output = f;
    AppendLog(L"[+] output folder (dumps go in a dated subfolder): " + g.output);
    SaveSettings();
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void StartDump() {
    if (g.dumping || !UiAlive()) return;
    if (g.assembly.empty() || g.metadata.empty()) {
        AppendLog(L"[!] drop both GameAssembly.dll and global-metadata.dat first");
        return;
    }
    if (!AnyEmitEnabled()) {
        AppendLog(L"[!] enable at least one output format chip");
        return;
    }
    g.dumping = true;
    InvalidateRect(g.hwnd, nullptr, FALSE);

    std::wstring asmPath = g.assembly;
    std::wstring metaPath = g.metadata;
    std::wstring outBase = g.output.empty() ? DesktopGameDumpW() : g.output;
    g.output = outBase;
    DumpConfig cfg = g.cfg;
    SaveSettings();

    std::thread([asmPath, metaPath, outBase, cfg]() {
        const std::string asmUtf = WideToUtf8(asmPath);
        const std::string game = dump_util::GameNameFromAssemblyPath(asmUtf);
        const std::string dest = dump_util::MakeStampedDumpDir(WideToUtf8(outBase), game);
        g.lastDump = Utf8ToWide(dest);

        AppendLog(L"[*] game     : " + Utf8ToWide(game));
        AppendLog(L"[*] assembly : " + asmPath);
        AppendLog(L"[*] metadata : " + metaPath);
        AppendLog(L"[*] output   : " + Utf8ToWide(dest));
        AppendLog(std::wstring(L"[*] unity/system images: ") +
                  (cfg.include_unity_engine ? L"included" : L"excluded"));
        MaybeWarnArch();

        if (cfg.emit_diff) {
            dump_util::SeedPreviousIndex(WideToUtf8(outBase), game, dest,
                                         [](const std::string& m) { AppendLogUtf8(m); });
        }

        const bool ok = GameDumper::DumpFromFiles(
            asmUtf, WideToUtf8(metaPath), dest, cfg,
            [](const std::string& msg) { AppendLogUtf8(msg); },
            true);

        if (ok) AppendLog(L"[+] done — Open to view " + Utf8ToWide(dest));
        else AppendLog(L"[!] dump failed");

        g.dumping = false;
        PostUi(MSG_REFRESH);
    }).detach();
}

void StartUpdateCheck(bool offerDownload) {
    if (g.updateBusy || !UiAlive()) return;
    g.updateBusy = true;
    InvalidateRect(g.hwnd, nullptr, FALSE);
    AppendLog(L"[*] checking GitHub releases...");

    std::thread([offerDownload]() {
        UpdateInfo info = CheckForUpdate();
        if (!UiAlive()) {
            g.updateBusy = false;
            return;
        }
        g.lastUpdate = info;
        g.updateBusy = false;

        if (!info.ok) {
            AppendLog(L"[!] update check failed: " + Utf8ToWide(info.error));
        } else if (!info.update_available) {
            AppendLog(L"[+] up to date (v" + Utf8ToWide(info.current_version) +
                      L", latest " + Utf8ToWide(info.latest_tag) + L")");
        } else {
            AppendLog(L"[*] update available: " + Utf8ToWide(info.latest_tag) +
                      L"  (you have v" + Utf8ToWide(info.current_version) + L")");
            if (offerDownload) PostUi(MSG_OFFER_UPDATE);
        }
        PostUi(MSG_REFRESH);
    }).detach();
}

void OfferUpdateDialog() {
    const UpdateInfo& info = g.lastUpdate;
    if (!info.update_available || !UiAlive()) return;

    std::wstring msg = L"A new update is available. Would you like to update?\n\n"
                       L"Current:  v" + Utf8ToWide(info.current_version) + L"\n"
                       L"Latest:   " + Utf8ToWide(info.latest_tag) + L"\n\n"
                       L"Yes = download and replace this exe (app will restart)\n"
                       L"No  = open the releases page";

    int r = MessageBoxW(g.hwnd, msg.c_str(), L"Update available", MB_YESNO | MB_ICONINFORMATION);
    if (r != IDYES) {
        if (r == IDNO)
            ShellExecuteW(g.hwnd, L"open", Utf8ToWide(info.html_url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (info.asset_url.empty()) {
        ShellExecuteW(g.hwnd, L"open", Utf8ToWide(info.html_url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        AppendLog(L"[!] no downloadable asset found - opened releases page");
        return;
    }

    g.updateBusy = true;
    InvalidateRect(g.hwnd, nullptr, FALSE);
    AppendLog(L"[*] downloading " + Utf8ToWide(info.asset_name.empty() ? info.asset_url : info.asset_name) + L"...");

    std::string url = info.asset_url;
    std::string assetName = info.asset_name.empty() ? "dumper-update.zip" : info.asset_name;
    std::thread([url, assetName]() {
        wchar_t tempDir[MAX_PATH]{};
        GetTempPathW(MAX_PATH, tempDir);
        fs::path zipPath = fs::path(tempDir) / assetName;
        auto err = DownloadUpdateAsset(url, zipPath.string(), [](int pct) {
            static int last = -1;
            if (pct != last && pct % 10 == 0) {
                last = pct;
                AppendLog(L"[*] download " + std::to_wstring(pct) + L"%");
            }
        });
        if (!err.empty()) {
            AppendLog(L"[!] download failed: " + Utf8ToWide(err));
            g.updateBusy = false;
            PostUi(MSG_REFRESH);
            return;
        }
        AppendLog(L"[+] downloaded to " + zipPath.wstring());

        fs::path extractDir = fs::path(tempDir) / L"il2cpp-dumper-update";
        std::error_code ec;
        fs::remove_all(extractDir, ec);
        fs::create_directories(extractDir, ec);
        std::wstring ps =
            L"powershell -NoProfile -Command \"Expand-Archive -Force -Path " +
            PsSingleQuoted(zipPath.wstring()) + L" -DestinationPath " +
            PsSingleQuoted(extractDir.wstring()) + L"\"";
        STARTUPINFOW si{ sizeof(si) };
        PROCESS_INFORMATION pi{};
        std::vector<wchar_t> cmd(ps.begin(), ps.end());
        cmd.push_back(0);
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE,
                           CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 120000);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }

        // Prefer arch-tagged names (dumper-x64.exe / dumper-x86.exe), then legacy dumper.exe.
        fs::path found;
        auto lowerName = [](std::wstring n) {
            for (auto& c : n) c = (wchar_t)towlower(c);
            return n;
        };
#if defined(_WIN64)
        const wchar_t* preferred[] = {
            L"dumper-x64.exe", L"dumper.exe", L"il2cppdumper.exe", L"il2cppdumper-static.exe"
        };
#else
        const wchar_t* preferred[] = {
            L"dumper-x86.exe", L"dumper.exe", L"il2cppdumper.exe", L"il2cppdumper-static.exe"
        };
#endif
        for (const wchar_t* want : preferred) {
            for (auto& ent : fs::recursive_directory_iterator(extractDir, ec)) {
                if (ec) break;
                if (!ent.is_regular_file(ec)) continue;
                if (lowerName(ent.path().filename().wstring()) == want) {
                    found = ent.path();
                    break;
                }
            }
            if (!found.empty()) break;
        }
        if (found.empty()) {
            for (auto& ent : fs::recursive_directory_iterator(extractDir, ec)) {
                if (ec) break;
                if (!ent.is_regular_file(ec)) continue;
                auto ext = ent.path().extension().wstring();
                for (auto& c : ext) c = (wchar_t)towlower(c);
                if (ext == L".exe") { found = ent.path(); break; }
            }
        }

        if (found.empty()) {
            AppendLog(L"[!] dumper.exe not found in zip - opening folder");
            ShellExecuteW(nullptr, L"open", extractDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            g.updateBusy = false;
            PostUi(MSG_REFRESH);
            return;
        }

        std::string replaceErr;
        if (!LaunchSelfReplace(found.string(), replaceErr)) {
            AppendLog(L"[!] self-replace failed: " + Utf8ToWide(replaceErr));
            g.updateBusy = false;
            PostUi(MSG_REFRESH);
            return;
        }
        AppendLog(L"[+] updater scheduled - closing");
        // Hard-exit so the running image unlocks and the bat can replace it.
        Sleep(200);
        ExitProcess(0);
    }).detach();
}

// ---- keyboard focus -------------------------------------------------------

constexpr int kFocusFixed[] = {
    ID_BTN_BROWSE_ASM, ID_BTN_BROWSE_META, ID_BTN_DUMP, ID_BTN_UPDATE, ID_BTN_SET_OUT, ID_BTN_OPEN_OUT,
    ID_BTN_COPY_LOG, ID_BTN_CLEAR_LOG,
};
constexpr int kFocusCount = (int)(sizeof(kFocusFixed) / sizeof(kFocusFixed[0])) + kOptCount;

int FocusIdAt(int index) {
    constexpr int fixed = (int)(sizeof(kFocusFixed) / sizeof(kFocusFixed[0]));
    return index < fixed ? kFocusFixed[index] : kOpts[index - fixed].id;
}

int FocusIndexOf(int id) {
    for (int i = 0; i < kFocusCount; ++i) if (FocusIdAt(i) == id) return i;
    return -1;
}

const RECT* RectForId(int id) {
    switch (id) {
    case ID_BTN_BROWSE_ASM: return &g.rcBrowseAsm;
    case ID_BTN_BROWSE_META: return &g.rcBrowseMeta;
    case ID_BTN_DUMP: return &g.rcDump;
    case ID_BTN_UPDATE: return &g.rcUpdate;
    case ID_BTN_SET_OUT: return &g.rcSetOut;
    case ID_BTN_OPEN_OUT: return &g.rcOpenOut;
    case ID_BTN_COPY_LOG: return &g.rcCopyLog;
    case ID_BTN_CLEAR_LOG: return &g.rcClearLog;
    }
    for (int i = 0; i < kOptCount; ++i) if (kOpts[i].id == id) return &g.rcOpt[i];
    return nullptr;
}

// Tab / Shift+Tab / arrows. Wraps around.
void MoveFocus(int step) {
    int idx = FocusIndexOf(g.focusId);
    if (idx < 0) idx = step > 0 ? -1 : 0;
    idx = (idx + step + kFocusCount) % kFocusCount;
    g.focusId = FocusIdAt(idx);
    g.focusVisible = true;
    InvalidateRect(g.hwnd, nullptr, FALSE);
}

void DrawFocusRing(HDC hdc, const RECT& r) {
    HPEN pen = CreatePen(PS_SOLID, 2, COL_FOCUS);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    HGDIOBJ oldBr = SelectObject(hdc, GetStockObject(NULL_BRUSH));
    const int out = 3;
    const int d = (kRadiusControl + out) * 2;
    RoundRect(hdc, r.left - out, r.top - out, r.right + out, r.bottom + out, d, d);
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(pen);
}

// Shared by mouse clicks and Space/Enter.
void Activate(HWND hwnd, int id) {
    const bool locked = g.dumping.load();
    switch (id) {
    case ID_BTN_DUMP: StartDump(); break;
    case ID_BTN_UPDATE: StartUpdateCheck(true); break;
    case ID_BTN_SET_OUT:
    case ID_OUT_PATH:
        if (!locked) PickOutputFolder();
        break;
    case ID_BTN_COPY_LOG:
        CopyLogToClipboard();
        break;
    case ID_BTN_CLEAR_LOG:
        ClearLog();
        break;
    case ID_BTN_OPEN_OUT: {
        std::wstring open = !g.lastDump.empty() ? g.lastDump
                           : (g.output.empty() ? DesktopGameDumpW() : g.output);
        std::error_code ec;
        fs::create_directories(open, ec);
        ShellExecuteW(hwnd, L"open", open.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    case ID_BTN_BROWSE_ASM:
    case ID_BTN_BROWSE_META: {
        if (locked) break;
        const bool asmSlot = id == ID_BTN_BROWSE_ASM;
        const bool folder = (GetKeyState(VK_SHIFT) & 0x8000) != 0;   // Shift = pick a game folder
        auto f = folder ? OpenFolderDialog(hwnd, L"Select game folder") : OpenFileDialog(hwnd, asmSlot);
        if (!f.empty()) AssignDroppedPath(f, asmSlot);
        InvalidateRect(hwnd, nullptr, FALSE);
        break;
    }
    default:
        if (bool* flag = OptFlag(id)) {
            *flag = !*flag;
            // Keep at least one emit format on (Unity/System is not an emit).
            if (!IsFilterOnlyOpt(id) && !AnyEmitEnabled()) {
                *flag = true;
                AppendLog(L"[!] keep at least one output format enabled");
            }
            SaveSettings();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;
    }
}
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE: {
        g.hwnd = hwnd;
        g.brLog = CreateSolidBrush(COL_SURFACE);
        // Negative height = character height in pixels. Two weights only.
        g.fontTitle = MakeFont(24, FW_NORMAL, L"Segoe UI");
        g.fontUi = MakeFont(15, FW_NORMAL, L"Segoe UI");
        g.fontBtn = MakeFont(14, FW_MEDIUM, L"Segoe UI");
        g.fontLabel = MakeFont(12, FW_NORMAL, L"Segoe UI");
        g.fontMono = MakeFont(13, FW_NORMAL, L"Consolas", true);
        BOOL dark = TRUE;
        DwmSetWindowAttribute(hwnd, 20, &dark, sizeof(dark));
        COLORREF caption = COL_BG;
        DwmSetWindowAttribute(hwnd, 35, &caption, sizeof(caption)); // DWMWA_CAPTION_COLOR
        COLORREF border = COL_LINE;
        DwmSetWindowAttribute(hwnd, 34, &border, sizeof(border));   // DWMWA_BORDER_COLOR

        g.logEdit = CreateWindowExW(0, L"EDIT", L"",
                                    WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL | ES_READONLY,
                                    0, 0, 0, 0, hwnd, (HMENU)ID_LOG, GetModuleHandleW(nullptr), nullptr);
        SendMessageW(g.logEdit, WM_SETFONT, (WPARAM)g.fontMono, TRUE);

        DragAcceptFiles(hwnd, TRUE);
        g.output = DesktopGameDumpW();
        LoadSettings();
        AppendLog(L"Drop GameAssembly.dll and global-metadata.dat, then Start dump.");
        AppendLog(L"Use Set folder to pick the output. Each dump gets a dated game subfolder.");
        AppendLog(L"Default output: " + g.output);
        if (!g.assembly.empty()) {
            AppendLog(L"[*] restored assembly: " + g.assembly);
            MaybeWarnArch();
        }
        if (!g.metadata.empty()) AppendLog(L"[*] restored metadata: " + g.metadata);
        StartUpdateCheck(true);
        return 0;
    }
    case WM_SIZE:
        Layout(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        Paint(hwnd);
        return 0;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: {
        HDC hdc = (HDC)wParam;
        SetTextColor(hdc, COL_TEXT);
        SetBkColor(hdc, COL_SURFACE);
        return (LRESULT)g.brLog;
    }
    case WM_MOUSEMOVE: {
        int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
        int h = HitTest(x, y);
        if (h != g.hover) {
            g.hover = h;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g.hover) {
            g.hover = 0;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        g.focusVisible = false;
        SetFocus(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        const int id = HitTest(GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
        if (id) {
            g.focusId = FocusIndexOf(id) >= 0 ? id : g.focusId;
            Activate(hwnd, id);
        }
        return 0;
    }
    case WM_KEYDOWN: {
        // Tab / arrows move the ring; Space or Enter activates it.
        const bool repeat = (lParam & 0x40000000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        switch (wParam) {
        case VK_TAB: MoveFocus(shift ? -1 : 1); return 0;
        case VK_RIGHT: case VK_DOWN: MoveFocus(1); return 0;
        case VK_LEFT: case VK_UP: MoveFocus(-1); return 0;
        case VK_SPACE:
        case VK_RETURN:
            if (!repeat && g.focusVisible && g.focusId) Activate(hwnd, g.focusId);
            return 0;
        case VK_ESCAPE:
            g.focusVisible = false;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        break;
    }
    case WM_GETDLGCODE:
        return DLGC_WANTALLKEYS;
    case WM_DROPFILES: {
        HDROP drop = (HDROP)wParam;
        POINT pt{};
        DragQueryPoint(drop, &pt);
        bool preferAsm = PtIn(g.rcAsm, pt.x, pt.y) || !PtIn(g.rcMeta, pt.x, pt.y);
        const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < n; ++i) {
            wchar_t path[MAX_PATH]{};
            DragQueryFileW(drop, i, path, MAX_PATH);
            AssignDroppedPath(path, preferAsm && i == 0);
        }
        DragFinish(drop);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case MSG_FLUSH_LOG:
        FlushLogToEdit();
        return 0;
    case MSG_REFRESH:
        InvalidateRect(hwnd, nullptr, FALSE);
        FlushLogToEdit();
        return 0;
    case MSG_OFFER_UPDATE:
        OfferUpdateDialog();
        return 0;
    case WM_DESTROY:
        SaveSettings();
        g.alive = false;
        g.hwnd = nullptr;
        g.logEdit = nullptr;
        if (g.fontTitle) DeleteObject(g.fontTitle);
        if (g.fontUi) DeleteObject(g.fontUi);
        if (g.fontBtn) DeleteObject(g.fontBtn);
        if (g.fontLabel) DeleteObject(g.fontLabel);
        if (g.fontMono) DeleteObject(g.fontMono);
        if (g.brLog) DeleteObject(g.brLog);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace

int RunGui(HINSTANCE instance) {
    const HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    WNDCLASSEXW wc{ sizeof(wc) };
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(COL_BG);
    wc.lpszClassName = L"IL2CPPDumperGui";
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    RegisterClassExW(&wc);

    const int width = 920;
    const int height = 820;
    HWND hwnd = CreateWindowExW(
        WS_EX_ACCEPTFILES,
        wc.lpszClassName,
        L"IL2CPP Dumper",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_THICKFRAME,
        CW_USEDEFAULT, CW_USEDEFAULT, width, height,
        nullptr, nullptr, instance, nullptr);

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    SetFocus(hwnd);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        // The read-only console would swallow Tab; hand it back to the window.
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && msg.hwnd == g.logEdit) {
            SetFocus(g.hwnd);
            SendMessageW(g.hwnd, WM_KEYDOWN, VK_TAB, 0);
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (SUCCEEDED(comHr)) CoUninitialize();
    return (int)msg.wParam;
}
