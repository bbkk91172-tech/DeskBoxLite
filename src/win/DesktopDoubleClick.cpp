#include "win/DesktopDoubleClick.h"

#include <oleacc.h>

#include <algorithm>
#include <cstdlib>
#include <cwchar>

#include "core/Types.h"

namespace dbl::win {

namespace {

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
    const bool isBlank = (hr == S_OK && varChild.vt == VT_I4 && varChild.lVal == CHILDID_SELF);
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
            return IsDesktopHostWindow(cur);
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

void DesktopDoubleClickWatcher::HandleClickMessage(WPARAM wp, LPARAM lp) {
    if (!hook_) return;
    const int x = static_cast<int>(static_cast<short>(LOWORD(wp)));
    const int y = static_cast<int>(static_cast<short>(HIWORD(wp)));
    const uint32_t eventTimeMs = static_cast<uint32_t>(lp);
    const POINT pt{ x, y };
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
        if (self && self->hostHwnd_ && info && (info->flags & LLMHF_INJECTED) == 0) {
            const WPARAM packedPt = static_cast<WPARAM>(
                MAKELPARAM(static_cast<short>(info->pt.x), static_cast<short>(info->pt.y)));
            PostMessageW(self->hostHwnd_, WM_APP_DESKTOP_CLICK,
                         packedPt, static_cast<LPARAM>(info->time));
        }
    }
    return CallNextHookEx(nullptr, nCode, wp, lp);
}

} // namespace dbl::win
