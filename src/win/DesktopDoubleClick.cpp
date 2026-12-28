#include "win/DesktopDoubleClick.h"

#include <oleacc.h>

#include <algorithm>
#include <cstdlib>
#include <cwchar>

#include "core/Types.h"

namespace dbl::win {

namespace {

#ifndef LLMHF_LOWER_IL_INJECTED
#define LLMHF_LOWER_IL_INJECTED 0x00000002
#endif

UINT QueryDpiAtPoint(POINT pt) {
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static const auto getDpiForMon = []() -> GetDpiForMonitorFn {
        HMODULE shcore = LoadLibraryW(L"shcore.dll");
        return shcore ? reinterpret_cast<GetDpiForMonitorFn>(
            reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor"))) : nullptr;
    }();
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    UINT dpiX = 96;
    UINT dpiY = 96;
    if (getDpiForMon && mon && SUCCEEDED(getDpiForMon(mon, 0, &dpiX, &dpiY)) && dpiX > 0) {
        return dpiX;
    }
    return 96;
}

void QueryDoubleClickMetrics(const POINT* screenPt, uint32_t& outInterval, int& outW, int& outH) {
    outInterval = std::max<uint32_t>(1, GetDoubleClickTime());
    const int baseW = std::max(4, GetSystemMetrics(SM_CXDOUBLECLK));
    const int baseH = std::max(4, GetSystemMetrics(SM_CYDOUBLECLK));
    if (screenPt) {
        const UINT monDpi = QueryDpiAtPoint(*screenPt);
        // Scale from system metric baseline (assumed at system DPI) to the clicked monitor's DPI.
        UINT sysDpi = 96;
        using GetDpiForSystemFn = UINT(WINAPI*)();
        static const auto getDpiForSys = []() -> GetDpiForSystemFn {
            HMODULE user32 = GetModuleHandleW(L"user32.dll");
            return user32 ? reinterpret_cast<GetDpiForSystemFn>(
                reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForSystem"))) : nullptr;
        }();
        if (getDpiForSys) {
            const UINT d = getDpiForSys();
            if (d > 0) sysDpi = d;
        }
        outW = std::max(4, MulDiv(baseW, static_cast<int>(monDpi), static_cast<int>(sysDpi)));
        outH = std::max(4, MulDiv(baseH, static_cast<int>(monDpi), static_cast<int>(sysDpi)));
    } else {
        outW = baseW;
        outH = baseH;
    }
}

bool ClassNameEquals(HWND hwnd, const wchar_t* expected) {
    if (!hwnd || !expected) return false;
    wchar_t cls[128]{};
    return GetClassNameW(hwnd, cls, 128) > 0 && std::wcscmp(cls, expected) == 0;
}

bool IsSamePidAsShell(HWND hwnd) {
    if (!hwnd) return false;
    HWND shellWnd = GetShellWindow();
    if (!shellWnd) return true; // Keep working briefly while Explorer restarts.

    DWORD shellPid = 0;
    DWORD targetPid = 0;
    GetWindowThreadProcessId(shellWnd, &shellPid);
    GetWindowThreadProcessId(hwnd, &targetPid);
    return shellPid == 0 || targetPid == 0 || shellPid == targetPid;
}

bool IsDesktopHostWindow(HWND hwnd) {
    if (!hwnd) return false;
    HWND root = GetAncestor(hwnd, GA_ROOT);
    return IsSamePidAsShell(root ? root : hwnd);
}

bool IsVerifiedDesktopShellWindow(HWND hwnd) {
    if (!hwnd) return false;
    HWND root = GetAncestor(hwnd, GA_ROOT);
    if (root) {
        if (ClassNameEquals(root, L"CabinetWClass") ||
            ClassNameEquals(root, L"ExploreWClass") ||
            ClassNameEquals(root, L"#32770")) {
            return false;
        }
    }

    for (HWND cur = hwnd; cur != nullptr; cur = GetParent(cur)) {
        if (ClassNameEquals(cur, L"SHELLDLL_DefView")) {
            continue;
        }
        if (ClassNameEquals(cur, L"Progman") || ClassNameEquals(cur, L"WorkerW")) {
            return IsDesktopHostWindow(cur);
        }
    }

    if (root && (ClassNameEquals(root, L"Progman") || ClassNameEquals(root, L"WorkerW"))) {
        return IsDesktopHostWindow(root);
    }
    return false;
}

bool IsRealDesktopBackgroundHost(HWND hwnd) {
    if (!IsDesktopHostWindow(hwnd) || !IsVerifiedDesktopShellWindow(hwnd)) {
        return false;
    }
    HWND shellWnd = GetShellWindow();
    if (shellWnd && (hwnd == shellWnd || GetAncestor(hwnd, GA_ROOT) == shellWnd)) {
        return true;
    }
    if (FindWindowExW(hwnd, nullptr, L"SHELLDLL_DefView", nullptr) != nullptr) {
        return true;
    }
    // Secondary-monitor desktop wallpaper WorkerW: top-level visible Explorer window spanning a monitor.
    if (ClassNameEquals(hwnd, L"WorkerW") && GetAncestor(hwnd, GA_ROOT) == hwnd &&
        IsWindowVisible(hwnd)) {
        RECT rc{};
        if (GetWindowRect(hwnd, &rc)) {
            const int w = rc.right - rc.left;
            const int h = rc.bottom - rc.top;
            HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (mon && GetMonitorInfoW(mon, &mi)) {
                const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
                const int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;
                if (w >= monW - 4 && h >= monH - 4) {
                    return true;
                }
            }
        }
    }
    return false;
}

bool IsBlankListViewPoint(HWND listView, POINT screenPt) {
    if (!listView || !IsWindow(listView)) return false;
    // Hidden SysListView32 means "Show desktop icons" is off: every point is blank desktop.
    if (!IsWindowVisible(listView)) {
        return true;
    }

    IAccessible* acc = nullptr;
    HRESULT hr = AccessibleObjectFromWindow(
        listView, OBJID_CLIENT, IID_IAccessible, reinterpret_cast<void**>(&acc));
    if (FAILED(hr) || !acc) {
        return false;
    }

    VARIANT varChild{};
    VariantInit(&varChild);
    hr = acc->accHitTest(screenPt.x, screenPt.y, &varChild);
    bool isBlank = false;
    if (hr == S_OK) {
        if (varChild.vt == VT_I4) {
            isBlank = (varChild.lVal == CHILDID_SELF);
        } else if (varChild.vt == VT_EMPTY) {
            isBlank = true;
        } else if (varChild.vt == VT_DISPATCH) {
            // Null dispatch indicates no child element hit; non-null indicates an icon/group child.
            isBlank = (varChild.pdispVal == nullptr);
        }
    }
    VariantClear(&varChild);
    acc->Release();
    return isBlank;
}

} // namespace

// ============================================================================
// DoubleClickStateMachine
// ============================================================================

DoubleClickStateMachine::DoubleClickStateMachine(uint32_t maxIntervalMs, int doubleClickW, int doubleClickH)
    : maxIntervalMs_(std::max<uint32_t>(1, maxIntervalMs)),
      maxDeltaX_(std::max(1, doubleClickW / 2)),
      maxDeltaY_(std::max(1, doubleClickH / 2)) {
}

bool DoubleClickStateMachine::Process(int screenX, int screenY, uint32_t eventTimeMs, bool isDesktopBlank) {
    if (!isDesktopBlank) {
        Reset();
        return false;
    }

    if (hasFirstClick_) {
        const uint32_t elapsed = static_cast<uint32_t>(eventTimeMs - firstTimeMs_);
        if (elapsed <= maxIntervalMs_ &&
            std::abs(screenX - firstX_) <= maxDeltaX_ &&
            std::abs(screenY - firstY_) <= maxDeltaY_) {
            Reset();
            return true;
        }
    }

    hasFirstClick_ = true;
    firstX_ = screenX;
    firstY_ = screenY;
    firstTimeMs_ = eventTimeMs;
    return false;
}

void DoubleClickStateMachine::UpdateMetrics(uint32_t maxIntervalMs, int doubleClickW, int doubleClickH) {
    maxIntervalMs_ = std::max<uint32_t>(1, maxIntervalMs);
    maxDeltaX_ = std::max(1, doubleClickW / 2);
    maxDeltaY_ = std::max(1, doubleClickH / 2);
}

void DoubleClickStateMachine::Reset() {
    hasFirstClick_ = false;
    firstX_ = 0;
    firstY_ = 0;
    firstTimeMs_ = 0;
}

// ============================================================================
// IsBlankDesktopPoint
// ============================================================================

bool IsBlankDesktopPoint(POINT screenPt) {
    HWND pointWnd = WindowFromPoint(screenPt);
    if (!pointWnd) return false;

    HWND listView = nullptr;
    bool walkedFromChildOfListView = false;

    for (HWND cur = pointWnd; cur != nullptr; cur = GetParent(cur)) {
        if (ClassNameEquals(cur, L"SysListView32")) {
            listView = cur;
            walkedFromChildOfListView = (cur != pointWnd);
            break;
        }
        if (ClassNameEquals(cur, L"SHELLDLL_DefView")) {
            listView = FindWindowExW(cur, nullptr, L"SysListView32", nullptr);
            break;
        }
        if (ClassNameEquals(cur, L"Progman") || ClassNameEquals(cur, L"WorkerW")) {
            if (!IsRealDesktopBackgroundHost(cur)) {
                return false;
            }
            HWND defView = FindWindowExW(cur, nullptr, L"SHELLDLL_DefView", nullptr);
            if (defView) {
                HWND lv = FindWindowExW(defView, nullptr, L"SysListView32", nullptr);
                if (lv) {
                    return IsBlankListViewPoint(lv, screenPt);
                }
            }
            return true;
        }
    }

    if (walkedFromChildOfListView) {
        // Inline desktop icon rename (Edit) or other child controls are never blank desktop clicks.
        return false;
    }

    return listView != nullptr &&
           IsSamePidAsShell(listView) &&
           IsVerifiedDesktopShellWindow(listView) &&
           IsBlankListViewPoint(listView, screenPt);
}

// ============================================================================
// DesktopDoubleClickWatcher
// ============================================================================

DesktopDoubleClickWatcher* DesktopDoubleClickWatcher::activeInstance_ = nullptr;

DesktopDoubleClickWatcher::DesktopDoubleClickWatcher()
    : stateMachine_(
          GetDoubleClickTime(),
          GetSystemMetrics(SM_CXDOUBLECLK),
          GetSystemMetrics(SM_CYDOUBLECLK)) {
}

DesktopDoubleClickWatcher::~DesktopDoubleClickWatcher() {
    Stop();
}

void DesktopDoubleClickWatcher::Initialize(HWND hostHwnd, std::function<void()> onDoubleClick) {
    hostHwnd_ = hostHwnd;
    onDoubleClick_ = std::move(onDoubleClick);
}

bool DesktopDoubleClickWatcher::SetEnabled(bool enabled) {
    if (!enabled) {
        Stop();
        return true;
    }
    if (hook_) {
        return true;
    }
    if (!hostHwnd_ || !IsWindow(hostHwnd_)) {
        return false;
    }

    stateMachine_ = DoubleClickStateMachine(
        GetDoubleClickTime(),
        GetSystemMetrics(SM_CXDOUBLECLK),
        GetSystemMetrics(SM_CYDOUBLECLK));
    activeInstance_ = this;
    hook_ = SetWindowsHookExW(WH_MOUSE_LL, &DesktopDoubleClickWatcher::LowLevelMouseProc,
                              GetModuleHandleW(nullptr), 0);
    if (!hook_) {
        activeInstance_ = nullptr;
        return false;
    }
    return true;
}

void DesktopDoubleClickWatcher::Stop() {
    if (hook_) {
        UnhookWindowsHookEx(hook_);
        hook_ = nullptr;
    }
    if (activeInstance_ == this) {
        activeInstance_ = nullptr;
    }
    stateMachine_.Reset();
}

void DesktopDoubleClickWatcher::UpdateMetrics(const POINT* atScreenPt) {
    uint32_t intervalMs = 500;
    int dblW = 4;
    int dblH = 4;
    QueryDoubleClickMetrics(atScreenPt, intervalMs, dblW, dblH);
    stateMachine_.UpdateMetrics(intervalMs, dblW, dblH);
}

void DesktopDoubleClickWatcher::HandleClickMessage(WPARAM wp, LPARAM lp) {
    if (!hook_) return;
    const int x = static_cast<int>(static_cast<short>(LOWORD(wp)));
    const int y = static_cast<int>(static_cast<short>(HIWORD(wp)));
    const uint32_t eventTimeMs = static_cast<uint32_t>(lp);
    const POINT pt{ x, y };
    UpdateMetrics(&pt);
    const bool isBlank = IsBlankDesktopPoint(pt);
    if (stateMachine_.Process(x, y, eventTimeMs, isBlank)) {
        if (onDoubleClick_) {
            onDoubleClick_();
        }
    }
}

LRESULT CALLBACK DesktopDoubleClickWatcher::LowLevelMouseProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode == HC_ACTION && wp == WM_LBUTTONDOWN) {
        DesktopDoubleClickWatcher* self = activeInstance_;
        const auto* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
        if (self && self->hostHwnd_ && info) {
            const bool isInjected = (info->flags & (LLMHF_INJECTED | LLMHF_LOWER_IL_INJECTED)) != 0;
            const bool allowClick = !isInjected || (GetSystemMetrics(SM_REMOTESESSION) != 0);
            if (allowClick) {
                const WPARAM packedPt = static_cast<WPARAM>(
                    MAKELPARAM(static_cast<short>(info->pt.x), static_cast<short>(info->pt.y)));
                PostMessageW(self->hostHwnd_, WM_APP_DESKTOP_CLICK,
                             packedPt, static_cast<LPARAM>(info->time));
            }
        }
    }
    return CallNextHookEx(nullptr, nCode, wp, lp);
}

} // namespace dbl::win
