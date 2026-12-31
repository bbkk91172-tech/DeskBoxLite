#include "core/Types.h"

#include <objbase.h>
#include <psapi.h>
#include <dwmapi.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <mutex>
#include <sstream>

namespace dbl {

namespace {
std::mutex g_dataDirMutex;
std::wstring g_dataDirOverride;
std::atomic<uint64_t> g_idCounter{1};
} // namespace

std::wstring GetExeDirectory() {
    std::wstring path(MAX_PATH, L'\0');
    DWORD len = 0;
    for (;;) {
        len = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (len == 0) {
            return L".";
        }
        if (len < path.size()) {
            path.resize(len);
            break;
        }
        if (path.size() >= 32768) {
            path.resize(len);
            break;
        }
        path.resize(path.size() * 2);
    }
    const size_t pos = path.find_last_of(L"\\/");
    if (pos == std::wstring::npos) {
        return L".";
    }
    return path.substr(0, pos);
}

void SetDataDirectoryOverride(const std::wstring& dir) {
    std::lock_guard<std::mutex> lock(g_dataDirMutex);
    g_dataDirOverride = dir;
}

std::wstring GetDataDirectory() {
    {
        std::lock_guard<std::mutex> lock(g_dataDirMutex);
        if (!g_dataDirOverride.empty()) {
            return g_dataDirOverride;
        }
    }
    std::wstring exeDir = GetExeDirectory();
    if (!exeDir.empty() && exeDir.back() != L'\\' && exeDir.back() != L'/') {
        exeDir.push_back(L'\\');
    }
    exeDir += L"data";
    return exeDir;
}

std::wstring GetEffectiveStorageRoot(const AppSettings& s) {
    if (!s.storageRoot.empty()) {
        return s.storageRoot;
    }
    std::wstring dataDir = GetDataDirectory();
    if (!dataDir.empty() && dataDir.back() != L'\\' && dataDir.back() != L'/') {
        dataDir.push_back(L'\\');
    }
    dataDir += L"storage";
    return dataDir;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) {
        return {};
    }
    const int needed = WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) {
        return {};
    }
    std::string out(static_cast<size_t>(needed), '\0');
    const int written = WideCharToMultiByte(
        CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), needed, nullptr, nullptr);
    if (written <= 0) {
        return {};
    }
    out.resize(static_cast<size_t>(written));
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int needed = MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    const int written = MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    if (written <= 0) {
        return {};
    }
    out.resize(static_cast<size_t>(written));
    return out;
}

static std::wstring VkToDisplayName(UINT vk) {
    if (vk == 0) {
        return L"";
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return L"F" + std::to_wstring(vk - VK_F1 + 1);
    }
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        return std::wstring(1, static_cast<wchar_t>(vk));
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        return L"Num " + std::to_wstring(vk - VK_NUMPAD0);
    }
    switch (vk) {
        case VK_SPACE: return L"Space";
        case VK_TAB: return L"Tab";
        case VK_RETURN: return L"Enter";
        case VK_ESCAPE: return L"Esc";
        case VK_BACK: return L"Backspace";
        case VK_DELETE: return L"Delete";
        case VK_INSERT: return L"Insert";
        case VK_HOME: return L"Home";
        case VK_END: return L"End";
        case VK_PRIOR: return L"PageUp";
        case VK_NEXT: return L"PageDown";
        case VK_LEFT: return L"Left";
        case VK_RIGHT: return L"Right";
        case VK_UP: return L"Up";
        case VK_DOWN: return L"Down";
        case VK_OEM_3: return L"`";
        case VK_OEM_MINUS: return L"-";
        case VK_OEM_PLUS: return L"=";
        case VK_OEM_4: return L"[";
        case VK_OEM_6: return L"]";
        case VK_OEM_5: return L"\\";
        case VK_OEM_1: return L";";
        case VK_OEM_7: return L"'";
        case VK_OEM_COMMA: return L",";
        case VK_OEM_PERIOD: return L".";
        case VK_OEM_2: return L"/";
        default: break;
    }

    const UINT scanCode = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    if (scanCode != 0) {
        LONG lParam = static_cast<LONG>(scanCode << 16);
        wchar_t keyName[64] = {};
        const int len = GetKeyNameTextW(lParam, keyName, 64);
        if (len > 0) {
            return std::wstring(keyName, static_cast<size_t>(len));
        }
    }
    wchar_t hexBuf[16] = {};
    wsprintfW(hexBuf, L"VK_%02X", vk);
    return hexBuf;
}

std::wstring FormatHotkeyText(const HotkeyConfig& hk) {
    if (hk.vk == 0) {
        return L"None";
    }
    std::wstring result;
    auto append = [&](const wchar_t* part) {
        if (!result.empty()) {
            result += L" + ";
        }
        result += part;
    };
    if (hk.modifiers & MOD_CONTROL) append(L"Ctrl");
    if (hk.modifiers & MOD_ALT) append(L"Alt");
    if (hk.modifiers & MOD_SHIFT) append(L"Shift");
    if (hk.modifiers & MOD_WIN) append(L"Win");

    const std::wstring key = VkToDisplayName(hk.vk);
    if (!key.empty()) {
        if (!result.empty()) {
            result += L" + ";
        }
        result += key;
    }
    return result;
}

std::wstring GenerateBoxId() {
    GUID guid = {};
    if (SUCCEEDED(CoCreateGuid(&guid))) {
        wchar_t buf[64] = {};
        const int n = wsprintfW(
            buf,
            L"%08lX-%04X-%04X-%02X%02X-%02X%02X%02X%02X%02X%02X",
            guid.Data1,
            guid.Data2,
            guid.Data3,
            guid.Data4[0], guid.Data4[1],
            guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
        if (n > 0) {
            return std::wstring(buf, static_cast<size_t>(n));
        }
    }
    FILETIME ft = {};
    GetSystemTimeAsFileTime(&ft);
    const uint64_t ticks = (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    const uint64_t seq = g_idCounter.fetch_add(1, std::memory_order_relaxed);
    std::wstringstream ss;
    ss << L"box-" << std::hex << ticks << L"-" << GetCurrentProcessId() << L"-" << seq;
    return ss.str();
}

bool IsSystemDarkTheme() {
    DWORD value = 1; // 1 = light, 0 = dark
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &value,
        &size);
    if (status == ERROR_SUCCESS) {
        return value == 0;
    }
    return false;
}

bool IsTaskbarDarkTheme() {
    DWORD value = 1; // 1 = light taskbar, 0 = dark taskbar
    DWORD size = sizeof(value);
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"SystemUsesLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &value,
        &size);
    if (status == ERROR_SUCCESS) {
        return value == 0;
    }
    return IsSystemDarkTheme();
}

bool ResolveIsDark(ThemeMode mode) {
    switch (mode) {
        case ThemeMode::Light: return false;
        case ThemeMode::Dark: return true;
        case ThemeMode::System:
        default: return IsSystemDarkTheme();
    }
}

uint32_t ResolveSystemAccentRgb() {
    DWORD crColor = 0;
    BOOL opaque = TRUE;
    if (SUCCEEDED(DwmGetColorizationColor(&crColor, &opaque))) {
        return crColor & 0x00FFFFFFu;
    }

    DWORD color = 0;
    DWORD size = sizeof(color);
    if (RegGetValueW(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\DWM",
                     L"ColorizationColor",
                     RRF_RT_REG_DWORD,
                     nullptr,
                     &color,
                     &size) == ERROR_SUCCESS) {
        return color & 0x00FFFFFFu;
    }
    return 0x0078D4u;
}

uint32_t GetEffectiveAccentRgb(const AppSettings& s) {
    return s.accentColorMode == AccentColorMode::Custom
        ? (s.customAccentColor & 0xFFFFFFu)
        : ResolveSystemAccentRgb();
}

D2D1_COLOR_F MakeAccentColor(uint32_t rgb, float alpha, float lighten) {
    float r = static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f;
    float g = static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f;
    float b = static_cast<float>(rgb & 0xFFu) / 255.0f;
    const float t = std::clamp(lighten, 0.0f, 1.0f);
    r += (1.0f - r) * t;
    g += (1.0f - g) * t;
    b += (1.0f - b) * t;
    return D2D1::ColorF(r, g, b, alpha);
}

std::wstring FormatHexColor(uint32_t rgb) {
    wchar_t buf[16]{};
    swprintf_s(buf, L"#%06X", rgb & 0xFFFFFFu);
    return std::wstring(buf);
}

bool ParseHexColor(const std::wstring& text, uint32_t& outRgb) {
    std::wstring s = text;
    const size_t first = s.find_first_not_of(L" \t");
    const size_t last = s.find_last_not_of(L" \t");
    if (first == std::wstring::npos) return false;
    s = s.substr(first, last - first + 1);
    if (!s.empty() && s[0] == L'#') s = s.substr(1);
    if (s.size() != 6) return false;

    uint32_t v = 0;
    for (wchar_t c : s) {
        v <<= 4;
        if (c >= L'0' && c <= L'9') v |= static_cast<uint32_t>(c - L'0');
        else if (c >= L'a' && c <= L'f') v |= static_cast<uint32_t>(c - L'a' + 10);
        else if (c >= L'A' && c <= L'F') v |= static_cast<uint32_t>(c - L'A' + 10);
        else return false;
    }
    outRgb = v;
    return true;
}

bool IsValidGlobalHotkey(const HotkeyConfig& hk) {
    if (hk.vk == 0) return false;
    const bool isFunctionKey = (hk.vk >= VK_F1 && hk.vk <= VK_F24);
    return hk.modifiers != 0 || isFunctionKey;
}

double GetCurrentProcessMemoryMB() {
    PROCESS_MEMORY_COUNTERS_EX pmc = {};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(),
                             reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc),
                             sizeof(pmc))) {
        const SIZE_T bytes = (pmc.PrivateUsage > 0) ? pmc.PrivateUsage : pmc.WorkingSetSize;
        return static_cast<double>(bytes) / (1024.0 * 1024.0);
    }
    return 0.0;
}

} // namespace dbl
