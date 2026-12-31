#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <uxtheme.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <string>

namespace {

constexpr int kResAppIcon = 101;
constexpr int kResExePayload = 201;
constexpr int kResIcoPayload = 202;

constexpr wchar_t kAppName[] = L"DeskBoxLite";
constexpr wchar_t kAppVersion[] = L"1.0.0";
constexpr wchar_t kPublisher[] = L"DeskBoxLite";
constexpr wchar_t kUninstallRegKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\DeskBoxLite";
constexpr wchar_t kRunRegKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

constexpr float kWinW = 540.0f;
constexpr float kWinH = 384.0f;
constexpr float kTitleBarH = 38.0f;

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_COLOR_NONE
#define DWMWA_COLOR_NONE 0xFFFFFFFEu
#endif

template <typename T>
inline void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

enum class HitTarget {
    None = 0,
    CaptionMin,
    CaptionClose,
    PathBox,
    BtnBrowse,
    OptDesktop,
    OptStartMenu,
    OptAutoStart,
    OptLaunch,
    BtnInstall,
    BtnCancel,
};

struct SetupApp {
    HINSTANCE hInst = nullptr;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    bool isDark = true;
    uint32_t accentRgb = 0x0078D4u;

    // Install options & progress state
    std::wstring installDir;
    bool optDesktop = true;
    bool optStartMenu = true;
    bool optAutoStart = false;
    bool optLaunch = true;
    bool installing = false;
    bool installed = false;
    bool failed = false;
    int progressPct = 0; // 0..100
    std::wstring statusText = L"准备就绪 · 升级安装会自动保留现有 data 配置与收纳盒数据";

    // Interaction state
    HitTarget hovered = HitTarget::None;
    HitTarget pressed = HitTarget::None;
    bool trackingLeave = false;

    // Inline path edit overlay (only active while user edits path directly)
    HWND pathEdit = nullptr;
    HFONT pathFont = nullptr;
    HBRUSH pathBrush = nullptr;

    // Graphics resources
    HICON appIcon = nullptr;
    ID2D1Factory* d2dFactory = nullptr;
    IDWriteFactory* dwFactory = nullptr;
    ID2D1DCRenderTarget* rt = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;
    HDC memDc = nullptr;
    HBITMAP memBmp = nullptr;
    HBITMAP memOldBmp = nullptr;
    int memW = 0;
    int memH = 0;

    IDWriteTextFormat* fmtCaption = nullptr;
    IDWriteTextFormat* fmtTitle = nullptr;
    IDWriteTextFormat* fmtSub = nullptr;
    IDWriteTextFormat* fmtLabel = nullptr;
    IDWriteTextFormat* fmtBody = nullptr;
    IDWriteTextFormat* fmtBodyCenter = nullptr;
    IDWriteTextFormat* fmtPath = nullptr;
    IDWriteTextFormat* fmtSmall = nullptr;

    // Cached layout rects (DIP)
    D2D1_RECT_F rcMin{};
    D2D1_RECT_F rcClose{};
    D2D1_RECT_F rcPathBox{};
    D2D1_RECT_F rcBrowse{};
    D2D1_RECT_F rcOpt[4]{};
    D2D1_RECT_F rcProgress{};
    D2D1_RECT_F rcInstall{};
    D2D1_RECT_F rcCancel{};
};

SetupApp g;

int ToPx(float dip) {
    return MulDiv(static_cast<int>(std::lround(dip * 10.0f)), static_cast<int>(g.dpi), 960);
}

float ToDip(int px) {
    return static_cast<float>(px) * 96.0f / static_cast<float>(g.dpi > 0 ? g.dpi : 96);
}

bool PtIn(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

D2D1_COLOR_F RgbF(uint32_t rgb, float a = 1.0f) {
    return D2D1::ColorF(
        static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(rgb & 0xFFu) / 255.0f,
        a);
}

D2D1_COLOR_F AccentF(float a = 1.0f, float lighten = 0.0f) {
    float r = static_cast<float>((g.accentRgb >> 16) & 0xFFu) / 255.0f;
    float gr = static_cast<float>((g.accentRgb >> 8) & 0xFFu) / 255.0f;
    float b = static_cast<float>(g.accentRgb & 0xFFu) / 255.0f;
    if (lighten > 0.0f) {
        r = r + (1.0f - r) * lighten;
        gr = gr + (1.0f - gr) * lighten;
        b = b + (1.0f - b) * lighten;
    } else if (lighten < 0.0f) {
        const float k = 1.0f + lighten;
        r *= k;
        gr *= k;
        b *= k;
    }
    return D2D1::ColorF(std::clamp(r, 0.0f, 1.0f), std::clamp(gr, 0.0f, 1.0f), std::clamp(b, 0.0f, 1.0f), a);
}

bool IsSystemDark() {
    DWORD val = 1;
    DWORD size = sizeof(val);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme",
            RRF_RT_REG_DWORD,
            nullptr,
            &val,
            &size) == ERROR_SUCCESS) {
        return val == 0;
    }
    return false;
}

uint32_t ReadSystemAccentRgb() {
    DWORD abgr = 0;
    DWORD size = sizeof(abgr);
    if (RegGetValueW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\DWM",
            L"AccentColor",
            RRF_RT_REG_DWORD,
            nullptr,
            &abgr,
            &size) == ERROR_SUCCESS) {
        const uint32_t r = abgr & 0xFFu;
        const uint32_t gr = (abgr >> 8) & 0xFFu;
        const uint32_t b = (abgr >> 16) & 0xFFu;
        const uint32_t rgb = (r << 16) | (gr << 8) | b;
        if (rgb != 0) return rgb;
    }
    return 0x0078D4u;
}

void ApplyAppDarkTheme(bool isDark) {
    HMODULE ux = LoadLibraryW(L"uxtheme.dll");
    if (!ux) return;
    using SetPreferredAppModeFn = int(WINAPI*)(int);
    using FlushMenuThemesFn = void(WINAPI*)();
    auto setPref = reinterpret_cast<SetPreferredAppModeFn>(
        reinterpret_cast<void*>(GetProcAddress(ux, MAKEINTRESOURCEA(135))));
    auto flushMenus = reinterpret_cast<FlushMenuThemesFn>(
        reinterpret_cast<void*>(GetProcAddress(ux, MAKEINTRESOURCEA(136))));
    if (setPref) setPref(isDark ? 2 : 3);
    if (flushMenus) flushMenus();
}

std::wstring GetSelfExePath() {
    std::wstring buf(MAX_PATH, L'\0');
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return L"";
        if (n < buf.size() - 1) {
            buf.resize(n);
            return buf;
        }
        buf.resize(buf.size() * 2);
    }
}

std::wstring GetDirectoryOf(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return L"";
    return path.substr(0, pos);
}

std::wstring GetFileNameOf(const std::wstring& path) {
    size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) return path;
    return path.substr(pos + 1);
}

std::wstring JoinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (a.back() == L'\\' || a.back() == L'/') return a + b;
    return a + L"\\" + b;
}

std::wstring GetKnownFolderPathStr(REFKNOWNFOLDERID id) {
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &raw)) && raw) {
        std::wstring out = raw;
        CoTaskMemFree(raw);
        return out;
    }
    return L"";
}

std::wstring GetDefaultInstallDir() {
    std::wstring local = GetKnownFolderPathStr(FOLDERID_LocalAppData);
    if (!local.empty()) {
        return JoinPath(local, L"Programs\\DeskBoxLite");
    }
    return L"C:\\DeskBoxLite";
}

bool EnsureDirectoriesRecursive(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return true;
    }
    size_t sep = path.find_last_of(L"\\/");
    if (sep != std::wstring::npos && sep > 0 && !(sep == 2 && path[1] == L':')) {
        EnsureDirectoriesRecursive(path.substr(0, sep));
    }
    if (CreateDirectoryW(path.c_str(), nullptr)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

void RemoveDirectoryRecursive(const std::wstring& dir) {
    std::wstring pattern = JoinPath(dir, L"*");
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            std::wstring full = JoinPath(dir, name);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                RemoveDirectoryRecursive(full);
            } else {
                SetFileAttributesW(full.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(full.c_str());
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    RemoveDirectoryW(dir.c_str());
}

bool IsValidInstallDir(const std::wstring& dir) {
    if (dir.size() < 4) return false;
    // Must be an absolute drive path (e.g. C:\DeskBoxLite), never a relative path or bare drive root.
    if (!iswalpha(dir[0]) || dir[1] != L':' || (dir[2] != L'\\' && dir[2] != L'/')) return false;
    std::wstring trimmed = dir;
    while (trimmed.size() > 3 && (trimmed.back() == L'\\' || trimmed.back() == L'/')) {
        trimmed.pop_back();
    }
    return trimmed.size() > 3;
}

bool IsSafeDataRemovalDir(const std::wstring& installDir) {
    if (!IsValidInstallDir(installDir)) return false;
    const DWORD hasExe = GetFileAttributesW(JoinPath(installDir, L"DeskBoxLite.exe").c_str());
    const DWORD hasUninstall = GetFileAttributesW(JoinPath(installDir, L"Uninstall.exe").c_str());
    if (hasExe == INVALID_FILE_ATTRIBUTES && hasUninstall == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    const std::wstring desktop = GetKnownFolderPathStr(FOLDERID_Desktop);
    if (!desktop.empty() && _wcsicmp(installDir.c_str(), desktop.c_str()) == 0) return false;
    const std::wstring userProfile = GetKnownFolderPathStr(FOLDERID_Profile);
    if (!userProfile.empty() && _wcsicmp(installDir.c_str(), userProfile.c_str()) == 0) return false;
    const std::wstring downloads = GetKnownFolderPathStr(FOLDERID_Downloads);
    if (!downloads.empty() && _wcsicmp(installDir.c_str(), downloads.c_str()) == 0) return false;
    return true;
}

void TerminateRunningDeskBoxLite(const std::wstring& targetExePath) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    const DWORD selfPid = GetCurrentProcessId();
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == selfPid || _wcsicmp(pe.szExeFile, L"DeskBoxLite.exe") != 0) {
                continue;
            }
            HANDLE hProc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE | SYNCHRONIZE,
                                       FALSE, pe.th32ProcessID);
            if (!hProc) continue;
            bool match = targetExePath.empty();
            if (!match) {
                wchar_t procPath[MAX_PATH * 2]{};
                DWORD len = static_cast<DWORD>(sizeof(procPath) / sizeof(procPath[0]));
                if (QueryFullProcessImageNameW(hProc, 0, procPath, &len) &&
                    _wcsicmp(procPath, targetExePath.c_str()) == 0) {
                    match = true;
                }
            }
            if (match) {
                // Request graceful shutdown first so config saves flush cleanly.
                struct CloseCtx { DWORD pid; };
                CloseCtx ctx{ pe.th32ProcessID };
                EnumWindows([](HWND h, LPARAM lp) -> BOOL {
                    DWORD wpid = 0;
                    GetWindowThreadProcessId(h, &wpid);
                    if (wpid == reinterpret_cast<CloseCtx*>(lp)->pid) {
                        PostMessageW(h, WM_CLOSE, 0, 0);
                    }
                    return TRUE;
                }, reinterpret_cast<LPARAM>(&ctx));
                if (WaitForSingleObject(hProc, 2000) == WAIT_TIMEOUT) {
                    TerminateProcess(hProc, 0);
                    WaitForSingleObject(hProc, 1500);
                }
            }
            CloseHandle(hProc);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

bool ExtractResourceToFile(HINSTANCE hInst, int resId, const std::wstring& outPath, DWORD* outSize = nullptr) {
    HRSRC res = FindResourceW(hInst, MAKEINTRESOURCEW(resId), RT_RCDATA);
    if (!res) return false;
    DWORD size = SizeofResource(hInst, res);
    HGLOBAL loaded = LoadResource(hInst, res);
    if (!loaded || size == 0) return false;
    const void* data = LockResource(loaded);
    if (!data) return false;

    HANDLE hFile = CreateFileW(outPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    DWORD totalWritten = 0;
    const BYTE* ptr = static_cast<const BYTE*>(data);
    while (totalWritten < size) {
        DWORD chunk = std::min<DWORD>(size - totalWritten, 64 * 1024);
        DWORD written = 0;
        if (!WriteFile(hFile, ptr + totalWritten, chunk, &written, nullptr) || written != chunk) {
            CloseHandle(hFile);
            DeleteFileW(outPath.c_str());
            return false;
        }
        totalWritten += written;
    }
    FlushFileBuffers(hFile);
    CloseHandle(hFile);
    if (outSize) *outSize = size;
    return true;
}

bool CreateShortcut(const std::wstring& lnkPath,
                    const std::wstring& targetPath,
                    const std::wstring& args,
                    const std::wstring& workDir,
                    const std::wstring& iconPath,
                    const std::wstring& description) {
    IShellLinkW* link = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IShellLinkW, reinterpret_cast<void**>(&link));
    if (FAILED(hr) || !link) return false;

    link->SetPath(targetPath.c_str());
    if (!args.empty()) link->SetArguments(args.c_str());
    if (!workDir.empty()) link->SetWorkingDirectory(workDir.c_str());
    if (!iconPath.empty()) link->SetIconLocation(iconPath.c_str(), 0);
    if (!description.empty()) link->SetDescription(description.c_str());

    IPersistFile* pf = nullptr;
    hr = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&pf));
    bool ok = false;
    if (SUCCEEDED(hr) && pf) {
        ok = SUCCEEDED(pf->Save(lnkPath.c_str(), TRUE));
        pf->Release();
    }
    link->Release();
    return ok;
}

bool SetRegString(HKEY root, const wchar_t* subKey, const wchar_t* valueName, const std::wstring& val) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(root, subKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    const DWORD bytes = static_cast<DWORD>((val.size() + 1) * sizeof(wchar_t));
    LONG res = RegSetValueExW(hKey, valueName, 0, REG_SZ,
                              reinterpret_cast<const BYTE*>(val.c_str()), bytes);
    RegCloseKey(hKey);
    return res == ERROR_SUCCESS;
}

bool SetRegDword(HKEY root, const wchar_t* subKey, const wchar_t* valueName, DWORD val) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(root, subKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &hKey, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LONG res = RegSetValueExW(hKey, valueName, 0, REG_DWORD,
                              reinterpret_cast<const BYTE*>(&val), sizeof(val));
    RegCloseKey(hKey);
    return res == ERROR_SUCCESS;
}

std::wstring ReadRegString(HKEY root, const wchar_t* subKey, const wchar_t* valueName) {
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegGetValueW(root, subKey, valueName, RRF_RT_REG_SZ, &type, nullptr, &bytes) != ERROR_SUCCESS || bytes == 0) {
        return L"";
    }
    std::wstring buf(bytes / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, subKey, valueName, RRF_RT_REG_SZ, &type, buf.data(), &bytes) != ERROR_SUCCESS) {
        return L"";
    }
    buf.resize(wcslen(buf.c_str()));
    return buf;
}

void ClearDisabledStartupApprovedInReg() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run",
                      0, KEY_READ | KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return;
    }
    BYTE data[16] = {};
    DWORD type = 0;
    DWORD size = sizeof(data);
    if (RegQueryValueExW(hKey, kAppName, nullptr, &type, data, &size) == ERROR_SUCCESS &&
        type == REG_BINARY && size >= 1 && (data[0] & 0x01) != 0) {
        BYTE enabledData[12] = {};
        enabledData[0] = 0x02;
        RegSetValueExW(hKey, kAppName, 0, REG_BINARY, enabledData, sizeof(enabledData));
    }
    RegCloseKey(hKey);
}

void RemoveAutoStartKey() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunRegKey, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, kAppName);
        RegCloseKey(hKey);
    }
    HKEY hApproved = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run",
                      0, KEY_SET_VALUE, &hApproved) == ERROR_SUCCESS) {
        RegDeleteValueW(hApproved, kAppName);
        RegCloseKey(hApproved);
    }
}

bool HasExistingAutoStart() {
    return !ReadRegString(HKEY_CURRENT_USER, kRunRegKey, kAppName).empty();
}

void SetAutoStartEnabled(const std::wstring& exePath, bool enabled) {
    if (!enabled) {
        RemoveAutoStartKey();
        return;
    }
    std::wstring cmd = L"\"" + exePath + L"\" --startup";
    SetRegString(HKEY_CURRENT_USER, kRunRegKey, kAppName, cmd);
    ClearDisabledStartupApprovedInReg();
}

void RegisterUninstallEntry(const std::wstring& installDir,
                            const std::wstring& exePath,
                            const std::wstring& uninstallPath,
                            DWORD exeSizeBytes) {
    SetRegString(HKEY_CURRENT_USER, kUninstallRegKey, L"DisplayName", kAppName);
    SetRegString(HKEY_CURRENT_USER, kUninstallRegKey, L"DisplayVersion", kAppVersion);
    SetRegString(HKEY_CURRENT_USER, kUninstallRegKey, L"Publisher", kPublisher);
    SetRegString(HKEY_CURRENT_USER, kUninstallRegKey, L"InstallLocation", installDir);
    SetRegString(HKEY_CURRENT_USER, kUninstallRegKey, L"DisplayIcon", exePath + L",0");
    SetRegString(HKEY_CURRENT_USER, kUninstallRegKey, L"UninstallString", L"\"" + uninstallPath + L"\" --uninstall");
    SetRegDword(HKEY_CURRENT_USER, kUninstallRegKey, L"NoModify", 1);
    SetRegDword(HKEY_CURRENT_USER, kUninstallRegKey, L"NoRepair", 1);
    SetRegDword(HKEY_CURRENT_USER, kUninstallRegKey, L"EstimatedSize",
                std::max<DWORD>(1, (exeSizeBytes * 2 + 1023) / 1024));
}

bool PickInstallFolder(HWND owner, std::wstring& ioPath) {
    IFileOpenDialog* dlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IFileOpenDialog, reinterpret_cast<void**>(&dlg));
    if (FAILED(hr) || !dlg) return false;

    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"选择 DeskBoxLite 安装文件夹");

    IShellItem* initial = nullptr;
    if (!ioPath.empty() && SUCCEEDED(SHCreateItemFromParsingName(ioPath.c_str(), nullptr, IID_IShellItem,
                                                                 reinterpret_cast<void**>(&initial)))) {
        dlg->SetFolder(initial);
        initial->Release();
    }

    bool ok = false;
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItem* result = nullptr;
        if (SUCCEEDED(dlg->GetResult(&result)) && result) {
            PWSTR psz = nullptr;
            if (SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &psz)) && psz) {
                std::wstring chosen = psz;
                CoTaskMemFree(psz);
                if (!chosen.empty()) {
                    std::wstring leaf = GetFileNameOf(chosen);
                    if (_wcsicmp(leaf.c_str(), L"DeskBoxLite") != 0) {
                        chosen = JoinPath(chosen, L"DeskBoxLite");
                    }
                    ioPath = chosen;
                    ok = true;
                }
            }
            result->Release();
        }
    }
    dlg->Release();
    return ok;
}

void ScheduleSelfDeleteAndRemoveDir(const std::wstring& selfPath, const std::wstring& installDir) {
    const std::wstring expectedSelf = JoinPath(installDir, L"Uninstall.exe");
    if (_wcsicmp(selfPath.c_str(), expectedSelf.c_str()) != 0) {
        // Never self-delete a downloaded Setup.exe living outside the install directory.
        return;
    }
    wchar_t tempDir[MAX_PATH]{};
    GetTempPathW(MAX_PATH, tempDir);
    std::wstring cmd = L"/c for /l %i in (1,1,15) do (del /f /q \"" + selfPath +
                       L"\" >nul 2>nul & if not exist \"" + selfPath +
                       L"\" (rmdir \"" + installDir +
                       L"\" >nul 2>nul & exit /b 0) & ping -n 2 127.0.0.1 >nul)";
    ShellExecuteW(nullptr, L"open", L"cmd.exe", cmd.c_str(),
                  (tempDir[0] != L'\0') ? tempDir : nullptr, SW_HIDE);
}

int RunUninstallMode() {
    std::wstring selfPath = GetSelfExePath();
    std::wstring installDir = ReadRegString(HKEY_CURRENT_USER, kUninstallRegKey, L"InstallLocation");
    if (installDir.empty() && _wcsicmp(GetFileNameOf(selfPath).c_str(), L"Uninstall.exe") == 0) {
        installDir = GetDirectoryOf(selfPath);
    }

    int confirm = MessageBoxW(
        nullptr,
        L"确定要卸载 DeskBoxLite 吗？\n\n（接下来可选择是否保留个人配置与收纳盒数据。）",
        L"卸载 DeskBoxLite",
        MB_YESNO | MB_ICONQUESTION);
    if (confirm != IDYES) {
        return 0;
    }

    int delDataAns = MessageBoxW(
        nullptr,
        L"是否同时删除个人配置与收纳盒数据（data 文件夹）？\n\n"
        L"• 选择「否」：保留配置与收纳文件，下次重装可直接使用。\n"
        L"• 选择「是」：删除安装目录下的程序与 data 文件夹。",
        L"卸载 DeskBoxLite",
        MB_YESNO | MB_DEFBUTTON2 | MB_ICONQUESTION);
    const bool removeData = (delDataAns == IDYES);

    TerminateRunningDeskBoxLite(installDir.empty() ? L"" : JoinPath(installDir, L"DeskBoxLite.exe"));
    RemoveAutoStartKey();

    std::wstring desktop = GetKnownFolderPathStr(FOLDERID_Desktop);
    if (!desktop.empty()) {
        DeleteFileW(JoinPath(desktop, L"DeskBoxLite.lnk").c_str());
    }
    std::wstring programs = GetKnownFolderPathStr(FOLDERID_Programs);
    if (!programs.empty()) {
        RemoveDirectoryRecursive(JoinPath(programs, L"DeskBoxLite"));
    }

    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallRegKey);

    const bool safeDir = !installDir.empty() && IsSafeDataRemovalDir(installDir);
    if (safeDir) {
        if (removeData) {
            RemoveDirectoryRecursive(JoinPath(installDir, L"data"));
        }
        DeleteFileW(JoinPath(installDir, L"DeskBoxLite.exe").c_str());
        DeleteFileW(JoinPath(installDir, L"app.ico").c_str());
    }

    MessageBoxW(nullptr,
                removeData ? L"DeskBoxLite 及数据已卸载完成。" : L"DeskBoxLite 已卸载完成（已保留 data 配置与文件）。",
                L"卸载 DeskBoxLite",
                MB_OK | MB_ICONINFORMATION);

    if (safeDir) {
        ScheduleSelfDeleteAndRemoveDir(selfPath, installDir);
    }
    return 0;
}

// ============================================================================
// Direct2D / DirectWrite Setup & Fluent Rendering
// ============================================================================

IDWriteTextFormat* MakeFmt(float sizeDip, DWRITE_FONT_WEIGHT weight,
                           DWRITE_TEXT_ALIGNMENT hAlign,
                           DWRITE_PARAGRAPH_ALIGNMENT vAlign,
                           bool ellipsis = true) {
    if (!g.dwFactory) return nullptr;
    IDWriteTextFormat* fmt = nullptr;
    if (FAILED(g.dwFactory->CreateTextFormat(
            L"Microsoft YaHei UI", nullptr, weight,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            sizeDip, L"zh-CN", &fmt)) || !fmt) {
        return nullptr;
    }
    fmt->SetTextAlignment(hAlign);
    fmt->SetParagraphAlignment(vAlign);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    if (ellipsis) {
        DWRITE_TRIMMING trim{};
        trim.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
        IDWriteInlineObject* ell = nullptr;
        if (SUCCEEDED(g.dwFactory->CreateEllipsisTrimmingSign(fmt, &ell)) && ell) {
            fmt->SetTrimming(&trim, ell);
            ell->Release();
        }
    }
    return fmt;
}

bool InitGraphics() {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g.d2dFactory)) || !g.d2dFactory) {
        return false;
    }
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&g.dwFactory))) || !g.dwFactory) {
        return false;
    }

    g.fmtCaption = MakeFmt(12.0f, DWRITE_FONT_WEIGHT_NORMAL,
                           DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    g.fmtTitle = MakeFmt(21.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    g.fmtSub = MakeFmt(12.0f, DWRITE_FONT_WEIGHT_NORMAL,
                       DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    g.fmtLabel = MakeFmt(12.5f, DWRITE_FONT_WEIGHT_MEDIUM,
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    g.fmtBody = MakeFmt(13.0f, DWRITE_FONT_WEIGHT_NORMAL,
                        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    g.fmtBodyCenter = MakeFmt(13.0f, DWRITE_FONT_WEIGHT_MEDIUM,
                              DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    g.fmtPath = MakeFmt(12.5f, DWRITE_FONT_WEIGHT_NORMAL,
                        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    g.fmtSmall = MakeFmt(11.5f, DWRITE_FONT_WEIGHT_NORMAL,
                         DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    return g.fmtTitle && g.fmtBody && g.fmtBodyCenter;
}

void DiscardRenderTarget() {
    SafeRelease(g.brush);
    SafeRelease(g.rt);
    if (g.memDc) {
        if (g.memOldBmp) {
            SelectObject(g.memDc, g.memOldBmp);
            g.memOldBmp = nullptr;
        }
        if (g.memBmp) {
            DeleteObject(g.memBmp);
            g.memBmp = nullptr;
        }
        DeleteDC(g.memDc);
        g.memDc = nullptr;
    }
    g.memW = 0;
    g.memH = 0;
}

void ShutdownGraphics() {
    DiscardRenderTarget();
    SafeRelease(g.fmtCaption);
    SafeRelease(g.fmtTitle);
    SafeRelease(g.fmtSub);
    SafeRelease(g.fmtLabel);
    SafeRelease(g.fmtBody);
    SafeRelease(g.fmtBodyCenter);
    SafeRelease(g.fmtPath);
    SafeRelease(g.fmtSmall);
    SafeRelease(g.dwFactory);
    SafeRelease(g.d2dFactory);
}

bool EnsureRenderTarget(int w, int h) {
    if (!g.hwnd || !g.d2dFactory || w <= 0 || h <= 0) return false;
    if (!g.rt) {
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(g.dpi), static_cast<float>(g.dpi),
            D2D1_RENDER_TARGET_USAGE_NONE, D2D1_FEATURE_LEVEL_DEFAULT);
        if (FAILED(g.d2dFactory->CreateDCRenderTarget(&props, &g.rt)) || !g.rt) {
            return false;
        }
        g.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    }
    if (!g.brush) {
        if (FAILED(g.rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &g.brush)) || !g.brush) {
            DiscardRenderTarget();
            return false;
        }
    }
    if (!g.memDc) {
        HDC sdc = GetDC(g.hwnd);
        g.memDc = CreateCompatibleDC(sdc);
        ReleaseDC(g.hwnd, sdc);
        if (!g.memDc) return false;
    }
    if (!g.memBmp || g.memW != w || g.memH != h) {
        if (g.memOldBmp) {
            SelectObject(g.memDc, g.memOldBmp);
            g.memOldBmp = nullptr;
        }
        if (g.memBmp) {
            DeleteObject(g.memBmp);
            g.memBmp = nullptr;
        }
        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = w;
        bmi.bmiHeader.biHeight = -h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        g.memBmp = CreateDIBSection(g.memDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!g.memBmp) return false;
        g.memOldBmp = static_cast<HBITMAP>(SelectObject(g.memDc, g.memBmp));
        g.memW = w;
        g.memH = h;
    }
    return true;
}

void ComputeLayout() {
    g.rcClose = D2D1::RectF(kWinW - 44.0f, 0.0f, kWinW, kTitleBarH);
    g.rcMin = D2D1::RectF(kWinW - 88.0f, 0.0f, kWinW - 44.0f, kTitleBarH);

    // Path input card area (y=130..202)
    g.rcPathBox = D2D1::RectF(36.0f, 158.0f, kWinW - 126.0f, 192.0f);
    g.rcBrowse = D2D1::RectF(kWinW - 118.0f, 158.0f, kWinW - 36.0f, 192.0f);

    // Options card 2x2 grid (y=214..294)
    const float col1L = 36.0f, col1R = 266.0f;
    const float col2L = 278.0f, col2R = kWinW - 36.0f;
    g.rcOpt[0] = D2D1::RectF(col1L, 224.0f, col1R, 254.0f);
    g.rcOpt[1] = D2D1::RectF(col2L, 224.0f, col2R, 254.0f);
    g.rcOpt[2] = D2D1::RectF(col1L, 258.0f, col1R, 288.0f);
    g.rcOpt[3] = D2D1::RectF(col2L, 258.0f, col2R, 288.0f);

    // Progress bar (y=306..312)
    g.rcProgress = D2D1::RectF(24.0f, 304.0f, kWinW - 24.0f, 309.0f);

    // Bottom action buttons (y=334..368)
    g.rcCancel = D2D1::RectF(kWinW - 112.0f, 334.0f, kWinW - 24.0f, 368.0f);
    g.rcInstall = D2D1::RectF(kWinW - 228.0f, 334.0f, kWinW - 122.0f, 368.0f);
}

void FillRound(const D2D1_RECT_F& r, float rad, const D2D1_COLOR_F& col) {
    g.brush->SetColor(col);
    g.rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g.brush);
}

void StrokeRound(const D2D1_RECT_F& r, float rad, const D2D1_COLOR_F& col, float w = 1.0f) {
    g.brush->SetColor(col);
    g.rt->DrawRoundedRectangle(D2D1::RoundedRect(r, rad, rad), g.brush, w);
}

void DrawTxt(const std::wstring& text, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, const D2D1_COLOR_F& col) {
    if (!fmt || text.empty()) return;
    g.brush->SetColor(col);
    g.rt->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), fmt, r, g.brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void DrawCheckboxRow(const D2D1_RECT_F& r, const std::wstring& label, bool checked,
                     bool hovered, bool pressed, bool enabled) {
    const bool dark = g.isDark;
    if (enabled && (hovered || pressed)) {
        FillRound(r, 6.0f, dark
            ? D2D1::ColorF(1, 1, 1, pressed ? 0.05f : 0.08f)
            : D2D1::ColorF(0, 0, 0, pressed ? 0.03f : 0.05f));
    }

    const float cy = (r.top + r.bottom) * 0.5f;
    const D2D1_RECT_F box = D2D1::RectF(r.left + 6.0f, cy - 9.0f, r.left + 24.0f, cy + 9.0f);
    const float alpha = enabled ? 1.0f : 0.45f;

    if (checked) {
        FillRound(box, 4.0f, AccentF(alpha, hovered && enabled ? 0.08f : 0.0f));
        // Crisp white checkmark
        g.brush->SetColor(D2D1::ColorF(1, 1, 1, alpha));
        g.rt->DrawLine(D2D1::Point2F(box.left + 4.2f, cy + 0.2f), D2D1::Point2F(box.left + 7.6f, cy + 3.6f), g.brush, 1.8f);
        g.rt->DrawLine(D2D1::Point2F(box.left + 7.6f, cy + 3.6f), D2D1::Point2F(box.left + 13.8f, cy - 3.6f), g.brush, 1.8f);
    } else {
        FillRound(box, 4.0f, dark
            ? D2D1::ColorF(1, 1, 1, hovered && enabled ? 0.09f : 0.05f)
            : D2D1::ColorF(0, 0, 0, hovered && enabled ? 0.05f : 0.02f));
        StrokeRound(box, 4.0f, dark
            ? D2D1::ColorF(1, 1, 1, 0.32f * alpha)
            : D2D1::ColorF(0, 0, 0, 0.32f * alpha), 1.2f);
    }

    const D2D1_RECT_F txtRc = D2D1::RectF(box.right + 10.0f, r.top, r.right - 4.0f, r.bottom);
    DrawTxt(label, g.fmtBody, txtRc, dark
        ? D2D1::ColorF(0.95f, 0.95f, 0.97f, alpha)
        : D2D1::ColorF(0.10f, 0.10f, 0.12f, alpha));
}

void DrawAppMark(const D2D1_RECT_F& r) {
    // Frameless three-layer dark obsidian & translucent smoked frosted-glass cards (matches app.ico)
    const float w = r.right - r.left;
    const float h = r.bottom - r.top;
    const float cw = w * 0.56f;
    const float ch = h * 0.52f;
    const float skew = h * 0.16f;

    struct CardDef {
        float dx, dy;
        D2D1_COLOR_F fill;
        D2D1_COLOR_F stroke;
    };
    const CardDef cards[3] = {
        { 0.04f, 0.04f, D2D1::ColorF(0x181B21, 1.00f), D2D1::ColorF(0x525864, 0.70f) },
        { 0.21f, 0.16f, D2D1::ColorF(0x282C34, 1.00f), D2D1::ColorF(0x787F8D, 0.78f) },
        { 0.38f, 0.28f, D2D1::ColorF(0x88909E, 0.44f), D2D1::ColorF(0xDFE4EE, 0.88f) },
    };

    for (const auto& c : cards) {
        const float lx = r.left + w * c.dx;
        const float ty = r.top + h * c.dy;
        ID2D1PathGeometry* geom = nullptr;
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(g.d2dFactory->CreatePathGeometry(&geom)) && geom &&
            SUCCEEDED(geom->Open(&sink)) && sink) {
            sink->BeginFigure(D2D1::Point2F(lx, ty + skew), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(lx + cw, ty));
            sink->AddLine(D2D1::Point2F(lx + cw, ty + ch));
            sink->AddLine(D2D1::Point2F(lx, ty + ch + skew));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            g.brush->SetColor(c.fill);
            g.rt->FillGeometry(geom, g.brush);
            g.brush->SetColor(c.stroke);
            g.rt->DrawGeometry(geom, g.brush, 1.15f);
        }
        SafeRelease(sink);
        SafeRelease(geom);
    }
}

void Render(HDC targetHdc) {
    RECT cr{};
    if (!g.hwnd || !GetClientRect(g.hwnd, &cr)) return;
    int w = cr.right - cr.left;
    int h = cr.bottom - cr.top;
    if (w <= 0 || h <= 0) return;

    ComputeLayout();
    if (!EnsureRenderTarget(w, h)) return;

    RECT bindRc{ 0, 0, w, h };
    if (FAILED(g.rt->BindDC(g.memDc, &bindRc))) {
        DiscardRenderTarget();
        return;
    }
    g.rt->SetDpi(static_cast<float>(g.dpi), static_cast<float>(g.dpi));

    const bool dark = g.isDark;
    const D2D1_COLOR_F bg = dark ? RgbF(0x1B1C22) : RgbF(0xF5F6FA);
    const D2D1_COLOR_F card = dark ? RgbF(0x25262E) : RgbF(0xFFFFFF);
    const D2D1_COLOR_F cardStroke = dark ? D2D1::ColorF(1, 1, 1, 0.07f) : D2D1::ColorF(0, 0, 0, 0.07f);
    const D2D1_COLOR_F txtPri = dark ? RgbF(0xF4F4F8) : RgbF(0x18181D);
    const D2D1_COLOR_F txtSec = dark ? D2D1::ColorF(1, 1, 1, 0.62f) : D2D1::ColorF(0, 0, 0, 0.56f);

    g.rt->BeginDraw();
    g.rt->Clear(bg);

    // Subtle top accent gradient glow in header region
    ID2D1GradientStopCollection* stops = nullptr;
    ID2D1LinearGradientBrush* hdrGrad = nullptr;
    D2D1_GRADIENT_STOP gs[2] = {
        { 0.0f, AccentF(dark ? 0.18f : 0.11f) },
        { 1.0f, AccentF(0.0f) }
    };
    if (SUCCEEDED(g.rt->CreateGradientStopCollection(gs, 2, &stops)) && stops) {
        g.rt->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 128.0f)),
            stops, &hdrGrad);
        SafeRelease(stops);
    }
    if (hdrGrad) {
        g.rt->FillRectangle(D2D1::RectF(0, 0, kWinW, 128.0f), hdrGrad);
        SafeRelease(hdrGrad);
    }

    // Custom titlebar caption
    DrawTxt(L"DeskBoxLite 安装向导", g.fmtCaption,
            D2D1::RectF(16.0f, 0.0f, kWinW - 100.0f, kTitleBarH), txtSec);

    // Caption buttons (Min / Close)
    for (int i = 0; i < 2; ++i) {
        const bool isClose = (i == 1);
        const D2D1_RECT_F br = isClose ? g.rcClose : g.rcMin;
        const HitTarget ht = isClose ? HitTarget::CaptionClose : HitTarget::CaptionMin;
        const bool hov = (g.hovered == ht);
        const bool prs = (g.pressed == ht);
        if (hov || prs) {
            if (isClose) {
                g.brush->SetColor(prs ? RgbF(0xA82316) : RgbF(0xC42B1C));
            } else {
                g.brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, prs ? 0.06f : 0.10f)
                                       : D2D1::ColorF(0, 0, 0, prs ? 0.04f : 0.06f));
            }
            g.rt->FillRectangle(br, g.brush);
        }
        const float cx = (br.left + br.right) * 0.5f;
        const float cy = (br.top + br.bottom) * 0.5f;
        g.brush->SetColor((isClose && (hov || prs)) ? D2D1::ColorF(1, 1, 1, 1) : txtPri);
        if (!isClose) {
            g.rt->FillRectangle(D2D1::RectF(cx - 5.0f, cy - 0.5f, cx + 5.0f, cy + 0.5f), g.brush);
        } else {
            g.rt->DrawLine(D2D1::Point2F(cx - 4.5f, cy - 4.5f), D2D1::Point2F(cx + 4.5f, cy + 4.5f), g.brush, 1.2f);
            g.rt->DrawLine(D2D1::Point2F(cx - 4.5f, cy + 4.5f), D2D1::Point2F(cx + 4.5f, cy - 4.5f), g.brush, 1.2f);
        }
    }

    // Header icon + title + subtitle
    DrawAppMark(D2D1::RectF(26.0f, 52.0f, 78.0f, 104.0f));
    DrawTxt(L"安装 DeskBoxLite", g.fmtTitle,
            D2D1::RectF(94.0f, 50.0f, kWinW - 26.0f, 80.0f), txtPri);
    const std::wstring subTitle = std::wstring(L"版本 ") + kAppVersion + L"  ·  轻量原生桌面收纳盒（C++20 / 极低内存）";
    DrawTxt(subTitle.c_str(), g.fmtSub,
            D2D1::RectF(94.0f, 80.0f, kWinW - 26.0f, 104.0f), txtSec);

    // Card 1: Install Location
    const D2D1_RECT_F card1 = D2D1::RectF(24.0f, 124.0f, kWinW - 24.0f, 204.0f);
    FillRound(card1, 8.0f, card);
    StrokeRound(card1, 8.0f, cardStroke, 1.0f);
    DrawTxt(L"安装位置", g.fmtLabel, D2D1::RectF(36.0f, 132.0f, 200.0f, 154.0f), txtPri);

    // Rounded path input pill
    const bool pathFocused = (g.pathEdit != nullptr);
    const D2D1_COLOR_F inputBg = dark ? RgbF(0x1D1E25) : RgbF(0xF7F8FB);
    FillRound(g.rcPathBox, 6.0f, inputBg);
    StrokeRound(g.rcPathBox, 6.0f,
                pathFocused ? AccentF(0.95f)
                            : (g.hovered == HitTarget::PathBox && !g.installing && !g.installed
                                   ? (dark ? D2D1::ColorF(1, 1, 1, 0.24f) : D2D1::ColorF(0, 0, 0, 0.22f))
                                   : (dark ? D2D1::ColorF(1, 1, 1, 0.12f) : D2D1::ColorF(0, 0, 0, 0.12f))),
                pathFocused ? 1.4f : 1.0f);
    if (!pathFocused) {
        DrawTxt(g.installDir, g.fmtPath,
                D2D1::RectF(g.rcPathBox.left + 10.0f, g.rcPathBox.top, g.rcPathBox.right - 10.0f, g.rcPathBox.bottom),
                (g.installing || g.installed) ? txtSec : txtPri);
    }

    // Browse button
    const bool browseEnabled = !g.installing && !g.installed;
    const bool browseHov = browseEnabled && (g.hovered == HitTarget::BtnBrowse);
    const bool browsePrs = browseEnabled && (g.pressed == HitTarget::BtnBrowse);
    FillRound(g.rcBrowse, 6.0f, dark
        ? D2D1::ColorF(1, 1, 1, browsePrs ? 0.05f : (browseHov ? 0.12f : 0.08f))
        : D2D1::ColorF(0, 0, 0, browsePrs ? 0.08f : (browseHov ? 0.06f : 0.04f)));
    StrokeRound(g.rcBrowse, 6.0f, cardStroke, 1.0f);
    DrawTxt(L"浏览...", g.fmtBodyCenter, g.rcBrowse, browseEnabled ? txtPri : txtSec);

    // Card 2: Options
    const D2D1_RECT_F card2 = D2D1::RectF(24.0f, 214.0f, kWinW - 24.0f, 294.0f);
    FillRound(card2, 8.0f, card);
    StrokeRound(card2, 8.0f, cardStroke, 1.0f);

    const bool optsEnabled = !g.installing && !g.installed;
    DrawCheckboxRow(g.rcOpt[0], L"创建桌面快捷方式", g.optDesktop,
                    g.hovered == HitTarget::OptDesktop, g.pressed == HitTarget::OptDesktop, optsEnabled);
    DrawCheckboxRow(g.rcOpt[1], L"创建开始菜单快捷方式", g.optStartMenu,
                    g.hovered == HitTarget::OptStartMenu, g.pressed == HitTarget::OptStartMenu, optsEnabled);
    DrawCheckboxRow(g.rcOpt[2], L"开机自动启动（静默）", g.optAutoStart,
                    g.hovered == HitTarget::OptAutoStart, g.pressed == HitTarget::OptAutoStart, optsEnabled);
    DrawCheckboxRow(g.rcOpt[3], L"安装完成后立即启动", g.optLaunch,
                    g.hovered == HitTarget::OptLaunch, g.pressed == HitTarget::OptLaunch, optsEnabled);

    // Progress bar (sleek 5px rounded pill)
    FillRound(g.rcProgress, 2.5f, dark ? D2D1::ColorF(1, 1, 1, 0.10f) : D2D1::ColorF(0, 0, 0, 0.08f));
    if (g.progressPct > 0) {
        const float frac = std::clamp(static_cast<float>(g.progressPct) / 100.0f, 0.0f, 1.0f);
        const float fillW = std::max(6.0f, (g.rcProgress.right - g.rcProgress.left) * frac);
        const D2D1_RECT_F fillRc = D2D1::RectF(g.rcProgress.left, g.rcProgress.top,
                                               g.rcProgress.left + fillW, g.rcProgress.bottom);
        FillRound(fillRc, 2.5f, g.failed ? RgbF(0xD83B01) : AccentF(1.0f, 0.05f));
    }

    // Status text
    DrawTxt(g.statusText, g.fmtSmall,
            D2D1::RectF(24.0f, 312.0f, kWinW - 24.0f, 330.0f),
            g.failed ? RgbF(0xF1707B) : (g.installed ? AccentF(1.0f, dark ? 0.35f : -0.10f) : txtSec));

    // Bottom buttons: Primary Accent Install / Finish + Secondary Cancel
    const bool instEnabled = !g.installing;
    const bool instHov = instEnabled && (g.hovered == HitTarget::BtnInstall);
    const bool instPrs = instEnabled && (g.pressed == HitTarget::BtnInstall);
    FillRound(g.rcInstall, 6.0f, instEnabled
        ? AccentF(1.0f, instPrs ? -0.12f : (instHov ? 0.10f : 0.0f))
        : AccentF(0.45f));
    DrawTxt(g.installed ? L"完成" : (g.installing ? L"安装中..." : L"立即安装"),
            g.fmtBodyCenter, g.rcInstall, D2D1::ColorF(1, 1, 1, instEnabled ? 1.0f : 0.72f));

    const bool cancelEnabled = !g.installing;
    const bool cancelHov = cancelEnabled && (g.hovered == HitTarget::BtnCancel);
    const bool cancelPrs = cancelEnabled && (g.pressed == HitTarget::BtnCancel);
    FillRound(g.rcCancel, 6.0f, dark
        ? D2D1::ColorF(1, 1, 1, cancelPrs ? 0.04f : (cancelHov ? 0.11f : 0.07f))
        : D2D1::ColorF(0, 0, 0, cancelPrs ? 0.08f : (cancelHov ? 0.06f : 0.04f)));
    StrokeRound(g.rcCancel, 6.0f, cardStroke, 1.0f);
    DrawTxt(g.installed ? L"关闭" : L"取消", g.fmtBodyCenter, g.rcCancel, cancelEnabled ? txtPri : txtSec);

    // Outer hairline border + subtle top highlight
    g.brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.14f) : D2D1::ColorF(0, 0, 0, 0.10f));
    g.rt->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, kWinW - 0.5f, kWinH - 0.5f), 8.0f, 8.0f),
                               g.brush, 1.0f);
    g.brush->SetColor(dark ? D2D1::ColorF(1, 1, 1, 0.10f) : D2D1::ColorF(1, 1, 1, 0.65f));
    g.rt->DrawLine(D2D1::Point2F(10.0f, 1.5f), D2D1::Point2F(kWinW - 10.0f, 1.5f), g.brush, 1.0f);

    if (g.rt->EndDraw() == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
        DiscardRenderTarget();
        return;
    }
    if (targetHdc && g.memDc) {
        BitBlt(targetHdc, 0, 0, w, h, g.memDc, 0, 0, SRCCOPY);
    }
}

void RepaintNow() {
    if (!g.hwnd) return;
    InvalidateRect(g.hwnd, nullptr, FALSE);
    UpdateWindow(g.hwnd);
}

void ClosePathEdit(bool commit) {
    if (!g.pathEdit) return;
    HWND h = g.pathEdit;
    g.pathEdit = nullptr;
    if (commit) {
        int len = GetWindowTextLengthW(h);
        std::wstring s(static_cast<size_t>(std::max(0, len)) + 1, L'\0');
        GetWindowTextW(h, s.data(), static_cast<int>(s.size()));
        s.resize(wcslen(s.c_str()));
        while (!s.empty() && (s.back() == L' ' || s.back() == L'\\' || s.back() == L'/')) {
            if (s.size() == 3 && s[1] == L':') break;
            s.pop_back();
        }
        if (!s.empty()) g.installDir = s;
    }
    DestroyWindow(h);
    if (g.pathFont) { DeleteObject(g.pathFont); g.pathFont = nullptr; }
    if (g.pathBrush) { DeleteObject(g.pathBrush); g.pathBrush = nullptr; }
    RepaintNow();
}

LRESULT CALLBACK PathEditSubclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_KEYDOWN) {
        if (wp == VK_RETURN) { ClosePathEdit(true); return 0; }
        if (wp == VK_ESCAPE) { ClosePathEdit(false); return 0; }
    } else if (msg == WM_KILLFOCUS) {
        ClosePathEdit(true);
        return 0;
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, &PathEditSubclass, 1);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void OpenPathEdit() {
    if (g.installing || g.installed || g.pathEdit) return;
    g.pathBrush = CreateSolidBrush(g.isDark ? RGB(29, 30, 37) : RGB(247, 248, 251));
    g.pathEdit = CreateWindowExW(
        0, L"EDIT", g.installDir.c_str(),
        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
        ToPx(g.rcPathBox.left + 8.0f),
        ToPx(g.rcPathBox.top + 8.0f),
        ToPx(g.rcPathBox.right - g.rcPathBox.left - 16.0f),
        ToPx(g.rcPathBox.bottom - g.rcPathBox.top - 16.0f),
        g.hwnd, nullptr, g.hInst, nullptr);
    if (!g.pathEdit) {
        if (g.pathBrush) { DeleteObject(g.pathBrush); g.pathBrush = nullptr; }
        return;
    }
    g.pathFont = CreateFontW(-ToPx(12.5f), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    if (g.pathFont) SendMessageW(g.pathEdit, WM_SETFONT, reinterpret_cast<WPARAM>(g.pathFont), TRUE);
    SetWindowSubclass(g.pathEdit, &PathEditSubclass, 1, 0);
    SetFocus(g.pathEdit);
    SendMessageW(g.pathEdit, EM_SETSEL, 0, -1);
    RepaintNow();
}

HitTarget HitTest(float x, float y) {
    if (PtIn(g.rcClose, x, y)) return HitTarget::CaptionClose;
    if (PtIn(g.rcMin, x, y)) return HitTarget::CaptionMin;
    if (PtIn(g.rcPathBox, x, y)) return HitTarget::PathBox;
    if (PtIn(g.rcBrowse, x, y)) return HitTarget::BtnBrowse;
    if (PtIn(g.rcOpt[0], x, y)) return HitTarget::OptDesktop;
    if (PtIn(g.rcOpt[1], x, y)) return HitTarget::OptStartMenu;
    if (PtIn(g.rcOpt[2], x, y)) return HitTarget::OptAutoStart;
    if (PtIn(g.rcOpt[3], x, y)) return HitTarget::OptLaunch;
    if (PtIn(g.rcInstall, x, y)) return HitTarget::BtnInstall;
    if (PtIn(g.rcCancel, x, y)) return HitTarget::BtnCancel;
    return HitTarget::None;
}

void RunInstallAction() {
    ClosePathEdit(true);
    if (g.installed) {
        DestroyWindow(g.hwnd);
        return;
    }
    if (g.installing) return;
    if (g.installDir.empty()) {
        g.failed = true;
        g.statusText = L"请选择有效的安装目录";
        RepaintNow();
        return;
    }

    if (!IsValidInstallDir(g.installDir)) {
        g.failed = true;
        g.statusText = L"请输入有效的完整安装路径（如 C:\\Users\\...\\DeskBoxLite）";
        RepaintNow();
        return;
    }

    g.installing = true;
    g.failed = false;
    g.progressPct = 12;
    g.statusText = L"正在关闭运行中的 DeskBoxLite...";
    RepaintNow();
    TerminateRunningDeskBoxLite(JoinPath(g.installDir, L"DeskBoxLite.exe"));

    g.progressPct = 28;
    g.statusText = L"正在创建安装目录...";
    RepaintNow();
    if (!EnsureDirectoriesRecursive(g.installDir)) {
        g.installing = false;
        g.failed = true;
        g.progressPct = 0;
        g.statusText = L"无法创建安装目录，请换一个有写入权限的路径";
        RepaintNow();
        return;
    }

    const std::wstring exePath = JoinPath(g.installDir, L"DeskBoxLite.exe");
    const std::wstring icoPath = JoinPath(g.installDir, L"app.ico");
    const std::wstring uninstallPath = JoinPath(g.installDir, L"Uninstall.exe");

    g.progressPct = 52;
    g.statusText = L"正在释放主程序文件...";
    RepaintNow();
    DWORD exeSize = 0;
    if (!ExtractResourceToFile(g.hInst, kResExePayload, exePath, &exeSize)) {
        g.installing = false;
        g.failed = true;
        g.progressPct = 0;
        g.statusText = L"无法写入 DeskBoxLite.exe，请确认未被占用";
        RepaintNow();
        return;
    }
    ExtractResourceToFile(g.hInst, kResIcoPayload, icoPath);

    g.progressPct = 72;
    g.statusText = L"正在生成卸载程序...";
    RepaintNow();
    const std::wstring selfPath = GetSelfExePath();
    if (!selfPath.empty() && _wcsicmp(selfPath.c_str(), uninstallPath.c_str()) != 0) {
        CopyFileW(selfPath.c_str(), uninstallPath.c_str(), FALSE);
    }

    g.progressPct = 88;
    g.statusText = L"正在创建快捷方式与系统注册项...";
    RepaintNow();
    if (g.optDesktop) {
        std::wstring desktop = GetKnownFolderPathStr(FOLDERID_Desktop);
        if (!desktop.empty()) {
            CreateShortcut(JoinPath(desktop, L"DeskBoxLite.lnk"), exePath, L"", g.installDir, icoPath,
                           L"DeskBoxLite 轻量桌面收纳盒");
        }
    }
    if (g.optStartMenu) {
        std::wstring programs = GetKnownFolderPathStr(FOLDERID_Programs);
        if (!programs.empty()) {
            std::wstring smDir = JoinPath(programs, L"DeskBoxLite");
            EnsureDirectoriesRecursive(smDir);
            CreateShortcut(JoinPath(smDir, L"DeskBoxLite.lnk"), exePath, L"", g.installDir, icoPath,
                           L"启动 DeskBoxLite");
            CreateShortcut(JoinPath(smDir, L"DeskBoxLite 设置.lnk"), exePath, L"--open-settings", g.installDir, icoPath,
                           L"打开 DeskBoxLite 设置窗口");
            CreateShortcut(JoinPath(smDir, L"卸载 DeskBoxLite.lnk"), uninstallPath, L"--uninstall", g.installDir, icoPath,
                           L"卸载 DeskBoxLite");
        }
    }

    SetAutoStartEnabled(exePath, g.optAutoStart);
    RegisterUninstallEntry(g.installDir, exePath, uninstallPath, exeSize);

    g.installing = false;
    g.installed = true;
    g.progressPct = 100;
    g.statusText = L"安装完成！可随时在「系统设置 → 应用」中卸载";
    RepaintNow();

    if (g.optLaunch) {
        ShellExecuteW(nullptr, L"open", exePath.c_str(), nullptr, g.installDir.c_str(), SW_SHOWNORMAL);
        DestroyWindow(g.hwnd);
    }
}

void HandleClick(HitTarget ht) {
    switch (ht) {
        case HitTarget::CaptionMin:
            ShowWindow(g.hwnd, SW_MINIMIZE);
            break;
        case HitTarget::CaptionClose:
        case HitTarget::BtnCancel:
            if (!g.installing) DestroyWindow(g.hwnd);
            break;
        case HitTarget::PathBox:
            OpenPathEdit();
            break;
        case HitTarget::BtnBrowse:
            if (!g.installing && !g.installed) {
                ClosePathEdit(true);
                if (PickInstallFolder(g.hwnd, g.installDir)) {
                    g.failed = false;
                    RepaintNow();
                }
            }
            break;
        case HitTarget::OptDesktop:
            if (!g.installing && !g.installed) { g.optDesktop = !g.optDesktop; RepaintNow(); }
            break;
        case HitTarget::OptStartMenu:
            if (!g.installing && !g.installed) { g.optStartMenu = !g.optStartMenu; RepaintNow(); }
            break;
        case HitTarget::OptAutoStart:
            if (!g.installing && !g.installed) { g.optAutoStart = !g.optAutoStart; RepaintNow(); }
            break;
        case HitTarget::OptLaunch:
            if (!g.installing && !g.installed) { g.optLaunch = !g.optLaunch; RepaintNow(); }
            break;
        case HitTarget::BtnInstall:
            RunInstallAction();
            break;
        default:
            break;
    }
}

LRESULT CALLBACK SetupWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g.hwnd = hwnd;
            g.dpi = GetDpiForWindow(hwnd);
            if (g.dpi == 0) g.dpi = 96;
            BOOL darkVal = g.isDark ? TRUE : FALSE;
            DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkVal, sizeof(darkVal));
            int corner = 2; // DWMWCP_ROUND
            DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corner, sizeof(corner));
            COLORREF borderNone = static_cast<COLORREF>(DWMWA_COLOR_NONE);
            DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &borderNone, sizeof(borderNone));
            ComputeLayout();
            return 0;
        }

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            Render(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_CTLCOLOREDIT: {
            if (g.pathEdit && reinterpret_cast<HWND>(lp) == g.pathEdit) {
                HDC hdc = reinterpret_cast<HDC>(wp);
                SetBkColor(hdc, g.isDark ? RGB(29, 30, 37) : RGB(247, 248, 251));
                SetTextColor(hdc, g.isDark ? RGB(244, 244, 248) : RGB(24, 24, 29));
                return reinterpret_cast<LRESULT>(g.pathBrush ? g.pathBrush : GetStockObject(NULL_BRUSH));
            }
            break;
        }

        case WM_NCHITTEST: {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ScreenToClient(hwnd, &pt);
            const float x = ToDip(pt.x);
            const float y = ToDip(pt.y);
            if (y < kTitleBarH && !PtIn(g.rcMin, x, y) && !PtIn(g.rcClose, x, y)) {
                return HTCAPTION;
            }
            if (y >= kTitleBarH && y < 120.0f) {
                return HTCAPTION;
            }
            return HTCLIENT;
        }

        case WM_MOUSEMOVE: {
            if (!g.trackingLeave) {
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
                g.trackingLeave = true;
            }
            const float x = ToDip(GET_X_LPARAM(lp));
            const float y = ToDip(GET_Y_LPARAM(lp));
            const HitTarget ht = HitTest(x, y);
            if (ht != g.hovered) {
                g.hovered = ht;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            SetCursor(LoadCursorW(nullptr, ht == HitTarget::PathBox ? IDC_IBEAM :
                (ht != HitTarget::None ? IDC_HAND : IDC_ARROW)));
            return 0;
        }

        case WM_MOUSELEAVE:
            g.trackingLeave = false;
            if (g.hovered != HitTarget::None) {
                g.hovered = HitTarget::None;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONDOWN: {
            const float x = ToDip(GET_X_LPARAM(lp));
            const float y = ToDip(GET_Y_LPARAM(lp));
            g.pressed = HitTest(x, y);
            if (g.pathEdit && g.pressed != HitTarget::PathBox) {
                ClosePathEdit(true);
            }
            SetCapture(hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_LBUTTONUP: {
            const float x = ToDip(GET_X_LPARAM(lp));
            const float y = ToDip(GET_Y_LPARAM(lp));
            const HitTarget released = HitTest(x, y);
            const HitTarget wasPressed = g.pressed;
            g.pressed = HitTarget::None;
            ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
            if (released != HitTarget::None && released == wasPressed) {
                HandleClick(released);
            }
            return 0;
        }

        case WM_KEYDOWN:
            if (wp == VK_RETURN && !g.pathEdit) {
                RunInstallAction();
                return 0;
            }
            if (wp == VK_ESCAPE && !g.pathEdit && !g.installing) {
                DestroyWindow(hwnd);
                return 0;
            }
            break;

        case WM_CLOSE:
            if (!g.installing) DestroyWindow(hwnd);
            return 0;

        case WM_DESTROY:
            ClosePathEdit(false);
            ShutdownGraphics();
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int) {
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    g.hInst = hInstance;
    g.isDark = IsSystemDark();
    g.accentRgb = ReadSystemAccentRgb();

    bool uninstallMode = false;
    bool verifyExtract = false;
    std::wstring verifyDir;
    bool previewMode = false;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            if (_wcsicmp(argv[i], L"--uninstall") == 0) {
                uninstallMode = true;
            } else if (_wcsicmp(argv[i], L"--verify-extract") == 0 && i + 1 < argc) {
                verifyExtract = true;
                verifyDir = argv[++i];
            } else if (_wcsicmp(argv[i], L"--force-dark") == 0) {
                g.isDark = true;
            } else if (_wcsicmp(argv[i], L"--force-light") == 0) {
                g.isDark = false;
            } else if (_wcsicmp(argv[i], L"--preview") == 0) {
                previewMode = true;
            }
        }
        LocalFree(argv);
    }
    (void)previewMode;

    ApplyAppDarkTheme(g.isDark);

    const std::wstring selfName = GetFileNameOf(GetSelfExePath());
    if (_wcsicmp(selfName.c_str(), L"Uninstall.exe") == 0) {
        uninstallMode = true;
    }

    int exitCode = 0;
    if (verifyExtract) {
        EnsureDirectoriesRecursive(verifyDir);
        bool okExe = ExtractResourceToFile(hInstance, kResExePayload, JoinPath(verifyDir, L"DeskBoxLite.exe"));
        bool okIco = ExtractResourceToFile(hInstance, kResIcoPayload, JoinPath(verifyDir, L"app.ico"));
        exitCode = (okExe && okIco) ? 0 : 1;
    } else if (uninstallMode) {
        exitCode = RunUninstallMode();
    } else {
        if (!InitGraphics()) {
            ShutdownGraphics();
            if (SUCCEEDED(coHr)) CoUninitialize();
            return 1;
        }

        std::wstring existing = ReadRegString(HKEY_CURRENT_USER, kUninstallRegKey, L"InstallLocation");
        g.installDir = existing.empty() ? GetDefaultInstallDir() : existing;
        g.optAutoStart = HasExistingAutoStart();
        g.appIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(kResAppIcon));

        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &SetupWndProc;
        wc.hInstance = hInstance;
        wc.hIcon = g.appIcon;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"DeskBoxLite_SetupWndClass";
        RegisterClassExW(&wc);

        UINT sysDpi = GetDpiForSystem();
        if (sysDpi == 0) sysDpi = 96;
        g.dpi = sysDpi;

        const int winW = ToPx(kWinW);
        const int winH = ToPx(kWinH);

        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const int x = work.left + (work.right - work.left - winW) / 2;
        const int y = work.top + (work.bottom - work.top - winH) / 2;

        HWND hwnd = CreateWindowExW(
            0,
            wc.lpszClassName,
            L"DeskBoxLite 安装向导",
            WS_POPUP | WS_MINIMIZEBOX | WS_SYSMENU,
            x, y, winW, winH,
            nullptr, nullptr, hInstance, nullptr);
        if (!hwnd) {
            ShutdownGraphics();
            if (SUCCEEDED(coHr)) CoUninitialize();
            return 1;
        }

        ShowWindow(hwnd, SW_SHOW);
        UpdateWindow(hwnd);

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        exitCode = static_cast<int>(msg.wParam);
    }

    if (SUCCEEDED(coHr)) CoUninitialize();
    return exitCode;
}
