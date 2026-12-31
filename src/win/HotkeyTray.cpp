#include "win/HotkeyTray.h"

#include <shellapi.h>
#include <algorithm>
#include <utility>

namespace dbl::win {

namespace {

constexpr wchar_t kHostClassName[] = L"DeskBoxLite_HostWndClass";
constexpr UINT_PTR kTimerRightClickRecovery = 9201;
constexpr uint64_t kTrayMenuCloseDedupMs = 200;

std::wstring FormatHotkeyRegistrationError(const HotkeyConfig& hk, DWORD err) {
    const std::wstring keyText = FormatHotkeyText(hk);
    if (err == ERROR_HOTKEY_ALREADY_REGISTERED) {
        return L"全局快捷键「" + keyText + L"」已被其他程序占用。";
    }
    return L"注册全局快捷键「" + keyText + L"」失败（错误码 " + std::to_wstring(err) + L"）。";
}

} // namespace

HotkeyTray::HotkeyTray() = default;

HotkeyTray::~HotkeyTray() {
    Destroy();
}

void HotkeyTray::CopyWideTruncated(wchar_t* dest, size_t destCount, const std::wstring& src) {
    if (!dest || destCount == 0) {
        return;
    }
    const size_t copyLen = std::min(src.size(), destCount - 1);
    if (copyLen > 0) {
        src.copy(dest, copyLen);
    }
    dest[copyLen] = L'\0';
}

bool HotkeyTray::Create(HINSTANCE hInstance,
                        HICON trayIcon,
                        const std::wstring& tooltip,
                        Callbacks callbacks) {
    Destroy();

    hInstance_ = hInstance ? hInstance : GetModuleHandleW(nullptr);
    callbacks_ = std::move(callbacks);
    tooltip_ = tooltip;

    if (trayIcon) {
        trayIcon_ = trayIcon;
        ownsIcon_ = false;
    } else {
        trayIcon_ = LoadIconW(nullptr, IDI_APPLICATION);
        ownsIcon_ = false;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &HotkeyTray::WndProcStatic;
    wc.hInstance = hInstance_;
    wc.lpszClassName = kHostClassName;

    if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }

    // Use a hidden top-level WS_POPUP (NOT HWND_MESSAGE) so we receive TaskbarCreated broadcasts.
    hwnd_ = CreateWindowExW(WS_EX_TOOLWINDOW,
                            kHostClassName,
                            L"DeskBoxLiteHost",
                            WS_POPUP,
                            0, 0, 0, 0,
                            nullptr,
                            nullptr,
                            hInstance_,
                            this);
    if (!hwnd_) {
        return false;
    }

    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
    AddTrayIcon();
    return true;
}

void HotkeyTray::Destroy() {
    UnregisterHotkey();
    RemoveTrayIcon();

    if (hwnd_) {
        HWND h = hwnd_;
        hwnd_ = nullptr;
        if (IsWindow(h)) {
            KillTimer(h, kTimerRightClickRecovery);
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            DestroyWindow(h);
        }
    }

    if (ownsIcon_ && trayIcon_) {
        DestroyIcon(trayIcon_);
    }
    trayIcon_ = nullptr;
    ownsIcon_ = false;
    callbacks_ = {};
    onTrayRightClickCancel_ = {};
}

bool HotkeyTray::AddTrayIcon() {
    if (!hwnd_) {
        return false;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_APP_TRAY_CALLBACK;
    nid.hIcon = trayIcon_;
    CopyWideTruncated(nid.szTip, sizeof(nid.szTip) / sizeof(nid.szTip[0]), tooltip_);

    trayAdded_ = (Shell_NotifyIconW(NIM_ADD, &nid) != FALSE);
    return trayAdded_;
}

void HotkeyTray::RemoveTrayIcon() {
    if (!trayAdded_ || !hwnd_) {
        trayAdded_ = false;
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    trayAdded_ = false;
}

bool HotkeyTray::SetHotkey(const HotkeyConfig& hk, std::wstring* outError) {
    if (outError) {
        outError->clear();
    }
    if (hk.vk == 0) {
        UnregisterHotkey();
        currentHotkey_ = hk;
        return true;
    }
    if (!hwnd_) {
        if (outError) {
            *outError = L"宿主窗口尚未初始化。";
        }
        return false;
    }

    const HotkeyConfig prevHotkey = currentHotkey_;
    const bool wasRegistered = hotkeyRegistered_;
    UnregisterHotkey();

    const UINT mods = hk.modifiers | MOD_NOREPEAT;
    if (RegisterHotKey(hwnd_, kHotkeyId, mods, hk.vk)) {
        hotkeyRegistered_ = true;
        currentHotkey_ = hk;
        return true;
    }

    const DWORD err = GetLastError();
    // Atomic rollback: restore previous registered hotkey and keep currentHotkey_ consistent.
    if (wasRegistered && prevHotkey.vk != 0) {
        const UINT prevMods = prevHotkey.modifiers | MOD_NOREPEAT;
        if (RegisterHotKey(hwnd_, kHotkeyId, prevMods, prevHotkey.vk)) {
            hotkeyRegistered_ = true;
        }
        currentHotkey_ = prevHotkey;
    }
    if (outError) {
        *outError = FormatHotkeyRegistrationError(hk, err);
    }
    return false;
}

void HotkeyTray::UnregisterHotkey() {
    if (hotkeyRegistered_ && hwnd_ && IsWindow(hwnd_)) {
        UnregisterHotKey(hwnd_, kHotkeyId);
    }
    hotkeyRegistered_ = false;
}

bool HotkeyTray::IsHotkeyRegistered() const {
    return hotkeyRegistered_;
}

HotkeyConfig HotkeyTray::GetHotkey() const {
    return currentHotkey_;
}

void HotkeyTray::UpdateTooltip(const std::wstring& tooltip) {
    tooltip_ = tooltip;
    if (!trayAdded_ || !hwnd_) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_TIP;
    CopyWideTruncated(nid.szTip, sizeof(nid.szTip) / sizeof(nid.szTip[0]), tooltip_);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void HotkeyTray::SetIcon(HICON icon, bool takeOwnership) {
    if (!icon) return;
    HICON oldIcon = trayIcon_;
    bool destroyOld = ownsIcon_;

    trayIcon_ = icon;
    ownsIcon_ = takeOwnership;

    if (trayAdded_ && hwnd_) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = hwnd_;
        nid.uID = kTrayIconId;
        nid.uFlags = NIF_ICON;
        nid.hIcon = trayIcon_;
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }

    if (destroyOld && oldIcon && oldIcon != icon) {
        DestroyIcon(oldIcon);
    }
}

void HotkeyTray::ShowBalloon(const std::wstring& title, const std::wstring& message, bool isWarning) {
    if (!trayAdded_ || !hwnd_) {
        return;
    }
    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd_;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = isWarning ? NIIF_WARNING : NIIF_INFO;
    CopyWideTruncated(nid.szInfoTitle, sizeof(nid.szInfoTitle) / sizeof(nid.szInfoTitle[0]), title);
    CopyWideTruncated(nid.szInfo, sizeof(nid.szInfo) / sizeof(nid.szInfo[0]), message);
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void HotkeyTray::SetOnTrayRightClickCancel(std::function<void()> cb) {
    onTrayRightClickCancel_ = std::move(cb);
}

HWND HotkeyTray::GetHostHwnd() const {
    return hwnd_;
}

LRESULT CALLBACK HotkeyTray::WndProcStatic(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    HotkeyTray* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = static_cast<HotkeyTray*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) {
            self->hwnd_ = hwnd;
        }
    } else {
        self = reinterpret_cast<HotkeyTray*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->WndProc(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT HotkeyTray::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (taskbarCreatedMsg_ != 0 && msg == taskbarCreatedMsg_) {
        AddTrayIcon();
        return 0;
    }

    switch (msg) {
        case WM_HOTKEY:
            if (static_cast<int>(wp) == kHotkeyId) {
                if (callbacks_.onHotkey) {
                    callbacks_.onHotkey();
                } else if (callbacks_.onToggleBoxes) {
                    callbacks_.onToggleBoxes();
                }
                return 0;
            }
            break;

        case WM_TIMER:
            if (static_cast<UINT_PTR>(wp) == kTimerRightClickRecovery) {
                if (contextMenuInFlight_ || (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0) {
                    return 0;
                }
                KillTimer(hwnd, kTimerRightClickRecovery);
                rightButtonDown_ = false;
                if (onTrayRightClickCancel_) {
                    onTrayRightClickCancel_();
                }
                return 0;
            }
            if (callbacks_.onTimer) {
                callbacks_.onTimer(static_cast<UINT_PTR>(wp));
                return 0;
            }
            break;

        case WM_APP_TRAY_CALLBACK: {
            const UINT event = LOWORD(lp);
            const uint64_t now = GetTickCount64();

            if (event == WM_LBUTTONDBLCLK || event == WM_RBUTTONDBLCLK) {
                // Ignore double-clicks so rapid clicks do not triple-toggle or double-open menus.
                return 0;
            }
            if (event == WM_RBUTTONDOWN) {
                rightButtonDown_ = true;
                lastRightClickMs_ = now;
                SetTimer(hwnd, kTimerRightClickRecovery, 450, nullptr);
                if (callbacks_.onTrayRightClickStart) {
                    callbacks_.onTrayRightClickStart();
                }
                return 0;
            }
            if (event == WM_LBUTTONUP || event == NIN_SELECT || event == NIN_KEYSELECT) {
                const bool rbtnPhysDown = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
                if (!rbtnPhysDown) {
                    rightButtonDown_ = false;
                }
                // Never toggle boxes during/immediately after a right-click or context menu dismissal.
                if (rightButtonDown_ || rbtnPhysDown || contextMenuInFlight_ ||
                    (lastRightClickMs_ != 0 && (now - lastRightClickMs_) < kTrayMenuCloseDedupMs) ||
                    (lastMenuCloseMs_ != 0 && (now - lastMenuCloseMs_) < kTrayMenuCloseDedupMs)) {
                    return 0;
                }
                if (callbacks_.onToggleBoxes) {
                    callbacks_.onToggleBoxes();
                }
                return 0;
            }
            if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
                KillTimer(hwnd, kTimerRightClickRecovery);
                rightButtonDown_ = false;
                lastRightClickMs_ = now;
                if (contextMenuInFlight_) {
                    return 0;
                }
                // Deduplicate trailing WM_CONTEXTMENU emitted right after WM_RBUTTONUP closes the menu.
                if (event == WM_CONTEXTMENU && lastMenuCloseMs_ != 0 && (now - lastMenuCloseMs_) < 150) {
                    return 0;
                }
                POINT pt{};
                GetCursorPos(&pt);
                SetForegroundWindow(hwnd);
                contextMenuInFlight_ = true;
                if (callbacks_.onTrayContextMenu) {
                    callbacks_.onTrayContextMenu(pt);
                }
                contextMenuInFlight_ = false;
                lastMenuCloseMs_ = GetTickCount64();
                PostMessageW(hwnd, WM_NULL, 0, 0);
                return 0;
            }
            return 0;
        }

        case WM_APP_SINGLE_INSTANCE_WAKE:
            if (callbacks_.onSingleInstanceWake) {
                callbacks_.onSingleInstanceWake();
                return 0;
            }
            break;

        case WM_SETTINGCHANGE:
            if (callbacks_.onSystemThemeChanged &&
                (lp == 0 || _wcsicmp(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0)) {
                callbacks_.onSystemThemeChanged();
            }
            break;

        case WM_DESTROY:
            KillTimer(hwnd, kTimerRightClickRecovery);
            UnregisterHotkey();
            RemoveTrayIcon();
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            hwnd_ = nullptr;
            return 0;

        default:
            // Only forward application-defined WM_APP..0xBFFF messages; let 0xC000..0xFFFF reach DefWindowProcW.
            if (msg >= WM_APP && msg <= 0xBFFF && callbacks_.onCustomMessage) {
                callbacks_.onCustomMessage(msg, wp, lp);
                return 0;
            }
            break;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace dbl::win
