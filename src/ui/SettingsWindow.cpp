#include "ui/SettingsWindow.h"
#include "ui/BoxWindow.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>

#include "core/AutoStart.h"
#include "fs/FileOperations.h"
#include "win/Backdrop.h"

namespace dbl::ui {

namespace {

bool IsModifierVk(WPARAM vk) {
    return vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU ||
           vk == VK_LWIN || vk == VK_RWIN ||
           vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_LMENU || vk == VK_RMENU;
}

UINT CurrentModifiers() {
    UINT mods = 0;
    if (GetKeyState(VK_CONTROL) & 0x8000) mods |= MOD_CONTROL;
    if (GetKeyState(VK_MENU) & 0x8000) mods |= MOD_ALT;
    if (GetKeyState(VK_SHIFT) & 0x8000) mods |= MOD_SHIFT;
    if ((GetKeyState(VK_LWIN) & 0x8000) || (GetKeyState(VK_RWIN) & 0x8000)) mods |= MOD_WIN;
    return mods;
}

UINT ModsFromHookMask(UINT mask) {
    UINT mods = 0;
    if (mask & 0x03u) mods |= MOD_CONTROL;
    if (mask & 0x0Cu) mods |= MOD_ALT;
    if (mask & 0x30u) mods |= MOD_SHIFT;
    if (mask & 0xC0u) mods |= MOD_WIN;
    return mods;
}

UINT HookBitForModifierVk(UINT vk) {
    switch (vk) {
        case VK_LCONTROL:
        case VK_CONTROL:  return 0x01u;
        case VK_RCONTROL: return 0x02u;
        case VK_LMENU:
        case VK_MENU:     return 0x04u;
        case VK_RMENU:    return 0x08u;
        case VK_LSHIFT:
        case VK_SHIFT:    return 0x10u;
        case VK_RSHIFT:   return 0x20u;
        case VK_LWIN:     return 0x40u;
        case VK_RWIN:     return 0x80u;
        default:          return 0u;
    }
}

UINT SeedHookModsMask() {
    auto keyDown = [](int v) -> bool {
        return (GetAsyncKeyState(v) & 0x8000) != 0;
    };
    UINT mask = 0;
    if (keyDown(VK_LCONTROL)) mask |= 0x01u;
    if (keyDown(VK_RCONTROL)) mask |= 0x02u;
    if (keyDown(VK_LMENU))    mask |= 0x04u;
    if (keyDown(VK_RMENU))    mask |= 0x08u;
    if (keyDown(VK_LSHIFT))   mask |= 0x10u;
    if (keyDown(VK_RSHIFT))   mask |= 0x20u;
    if (keyDown(VK_LWIN))     mask |= 0x40u;
    if (keyDown(VK_RWIN))     mask |= 0x80u;
    return mask;
}

std::wstring FormatModifierPrefix(UINT mods) {
    std::wstring s;
    auto add = [&](const wchar_t* name) {
        if (!s.empty()) s += L" + ";
        s += name;
    };
    if (mods & MOD_CONTROL) add(L"Ctrl");
    if (mods & MOD_ALT) add(L"Alt");
    if (mods & MOD_SHIFT) add(L"Shift");
    if (mods & MOD_WIN) add(L"Win");
    return s;
}

WPARAM ResolveProcessKeyVk(HWND hwnd, LPARAM lp) {
    UINT scanCode = static_cast<UINT>((lp >> 16) & 0xFF);
    if ((lp & (1L << 24)) != 0) {
        scanCode |= 0xE000u;
    }
    if (scanCode != 0) {
        UINT mapped = MapVirtualKeyW(scanCode, MAPVK_VSC_TO_VK_EX);
        if (mapped == 0) {
            mapped = MapVirtualKeyW(scanCode & 0xFFu, MAPVK_VSC_TO_VK);
        }
        if (mapped != 0 && mapped != VK_PROCESSKEY) {
            return static_cast<WPARAM>(mapped);
        }
    }
    if (HMODULE imm = GetModuleHandleW(L"imm32.dll")) {
        using ImmGetVirtualKeyFn = UINT(WINAPI*)(HWND);
        FARPROC raw = GetProcAddress(imm, "ImmGetVirtualKey");
        if (raw) {
            ImmGetVirtualKeyFn fn = nullptr;
            static_assert(sizeof(fn) == sizeof(raw), "function pointer size mismatch");
            std::memcpy(&fn, &raw, sizeof(fn));
            const UINT ivk = fn(hwnd);
            if (ivk != 0 && ivk != VK_PROCESSKEY) {
                return static_cast<WPARAM>(ivk);
            }
        }
    }
    return VK_PROCESSKEY;
}

bool IsSystemSensitiveHotkey(const HotkeyConfig& hk) {
    if (hk.vk == VK_SPACE && hk.modifiers == MOD_ALT) return true;
    if (hk.vk == VK_TAB && hk.modifiers == MOD_ALT) return true;
    if (hk.vk == VK_F4 && hk.modifiers == MOD_ALT) return true;
    if ((hk.vk == 'D' || hk.vk == 'E' || hk.vk == 'L' || hk.vk == 'R') && hk.modifiers == MOD_WIN) return true;
    return false;
}

bool IsHookPassthroughSystemCombo(UINT vk, UINT mods) {
    if (vk == VK_DELETE && (mods & MOD_CONTROL) && (mods & MOD_ALT)) return true;
    if (vk == VK_TAB && (mods & MOD_ALT)) return true;
    if (vk == VK_F4 && (mods & MOD_ALT)) return true;
    if ((vk == 'L' || vk == 'D') && (mods & MOD_WIN)) return true;
    if (vk == VK_ESCAPE && (mods & MOD_CONTROL) && (mods & MOD_SHIFT)) return true;
    return false;
}

std::wstring HotkeyLabel(const HotkeyConfig& hk) {
    return hk.vk == 0 ? L"未设置" : FormatHotkeyText(hk);
}

int ParseInitialPageFromCommandLine(int pageCount) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return -1;
    int result = -1;
    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        if (arg == L"--settings-page" && i + 1 < argc) {
            result = _wtoi(argv[i + 1]);
            break;
        }
        constexpr const wchar_t* kPrefix = L"--settings-page=";
        if (arg.rfind(kPrefix, 0) == 0) {
            result = _wtoi(arg.c_str() + wcslen(kPrefix));
            break;
        }
    }
    LocalFree(argv);
    if (result < 0 || result >= pageCount) return -1;
    return result;
}

const uint32_t kPresetAccents[6] = {
    0x0078D4u, 0xEF6950u, 0x2D7D46u, 0x8764B8u, 0xD83B01u, 0x038387u
};

constexpr int kSnapSpacingOptions[5] = {0, 5, 8, 12, 16};

int SnapSpacingToOptionIndex(int spacing) {
    int bestIdx = 1; // 5 px default
    const int d0 = spacing - kSnapSpacingOptions[bestIdx];
    int bestDist = d0 < 0 ? -d0 : d0;
    for (int i = 0; i < 5; ++i) {
        const int d = spacing - kSnapSpacingOptions[i];
        const int dist = d < 0 ? -d : d;
        if (dist < bestDist) {
            bestDist = dist;
            bestIdx = i;
        }
    }
    return bestIdx;
}

} // namespace

HHOOK SettingsWindow::hotkeyHook_ = nullptr;
HWND SettingsWindow::recordingHwnd_ = nullptr;
SettingsWindow* SettingsWindow::recordingOwner_ = nullptr;
UINT SettingsWindow::hookHeldModsMask_ = 0;

SettingsWindow::SettingsWindow(const AppSettings& settings, SharedD2D* d2d, SettingsWindowCallbacks callbacks)
    : settings_(settings),
      d2d_(d2d),
      callbacks_(std::move(callbacks)),
      customHue_(RgbToHue(settings.customAccentColor)),
      lastSystemDark_(IsSystemDarkTheme()),
      lastSystemAccent_(ResolveSystemAccentRgb()) {
    if (callbacks_.onGetBoxes) {
        boxes_ = callbacks_.onGetBoxes();
    }
}

SettingsWindow::~SettingsWindow() {
    Close();
    UninstallHotkeyHook();
    DiscardRenderTarget();
    ReleaseTextFormats();
    if (memDc_) {
        if (memOldBmp_) {
            SelectObject(memDc_, memOldBmp_);
            memOldBmp_ = nullptr;
        }
        DeleteDC(memDc_);
        memDc_ = nullptr;
    }
}

bool SettingsWindow::RegisterWindowClass(HINSTANCE hInstance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &SettingsWindow::WndProcStatic;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(101));
    wc.hIconSm = LoadIconW(hInstance, MAKEINTRESOURCEW(101));
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kWindowClassName;
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    return true;
}

bool SettingsWindow::CreateAndShow(HINSTANCE hInstance, HWND ownerHwnd) {
    if (IsOpen()) {
        BringToFront();
        return true;
    }

    hInstance_ = hInstance;
    if (!RegisterWindowClass(hInstance)) {
        return false;
    }

    const int cliPage = ParseInitialPageFromCommandLine(static_cast<int>(NavPage::Count));
    if (cliPage >= 0) {
        page_ = static_cast<NavPage>(cliPage);
    }

    UINT sysDpi = GetDpiForSystem();
    dpi_ = sysDpi > 0 ? sysDpi : 96;

    int w = S(kDefaultWindowWDip);
    int h = S(kDefaultWindowHDip);

    POINT cursorPt{};
    GetCursorPos(&cursorPt);
    HMONITOR mon = MonitorFromPoint(cursorPt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT work{};
    if (GetMonitorInfoW(mon, &mi)) {
        work = mi.rcWork;
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    }
    w = std::min(w, static_cast<int>(work.right - work.left) - 24);
    h = std::min(h, static_cast<int>(work.bottom - work.top) - 24);
    int x = work.left + (work.right - work.left - w) / 2;
    int y = work.top + (work.bottom - work.top - h) / 2;

    hwnd_ = CreateWindowExW(
        0,
        kWindowClassName,
        L"DeskBoxLite 设置",
        WS_POPUP | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        x, y, w, h,
        ownerHwnd,
        nullptr,
        hInstance,
        this);
    if (!hwnd_) {
        return false;
    }

    dpi_ = GetDpiForWindow(hwnd_);
    if (dpi_ == 0) dpi_ = 96;

    // Recompute size and center using the target monitor's real DPI before showing.
    HMONITOR winMon = MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST);
    MONITORINFO winMi{};
    winMi.cbSize = sizeof(winMi);
    RECT winWork = work;
    if (GetMonitorInfoW(winMon, &winMi)) {
        winWork = winMi.rcWork;
    }
    w = std::min(S(kDefaultWindowWDip), static_cast<int>(winWork.right - winWork.left) - 24);
    h = std::min(S(kDefaultWindowHDip), static_cast<int>(winWork.bottom - winWork.top) - 24);
    x = winWork.left + (winWork.right - winWork.left - w) / 2;
    y = winWork.top + (winWork.bottom - winWork.top - h) / 2;

    isDark_ = ResolveIsDark(settings_.themeMode);
    ApplyWindowStyleAndBackdrop();
    SetWindowPos(hwnd_, nullptr, x, y, w, h, SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
    EnsureTextFormats();
    UpdateMemoryText();
    RebuildRows();

    SetTimer(hwnd_, kTimerMemory, 2000, nullptr);

    InvalidateRect(hwnd_, nullptr, FALSE);
    ShowWindow(hwnd_, SW_SHOW);
    UpdateWindow(hwnd_);
    SetForegroundWindow(hwnd_);
    return true;
}

void SettingsWindow::Close() {
    UninstallHotkeyHook();
    if (hwnd_ && IsWindow(hwnd_)) {
        if (recordingHotkey_) {
            SetHotkeyRecording(false, true);
        }
        KillTimer(hwnd_, kTimerMemory);
        KillTimer(hwnd_, kTimerAnim);
        HWND h = hwnd_;
        DestroyWindow(h);
    }
}

void SettingsWindow::BringToFront() {
    if (IsOpen()) {
        if (IsIconic(hwnd_)) {
            ShowWindow(hwnd_, SW_RESTORE);
        }
        SetForegroundWindow(hwnd_);
    }
}

void SettingsWindow::SyncSettings(const AppSettings& settings) {
    const uint32_t prevAccent = settings_.customAccentColor;
    settings_ = settings;
    if (draggingHue_ < 0 && settings_.customAccentColor != prevAccent) {
        customHue_ = RgbToHue(settings_.customAccentColor);
    }
    settings_.autoStart = AutoStart::IsEnabled();
    if (IsOpen()) {
        ApplySelfAppearance();
        UpdateMemoryText();
        RebuildRows();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::SyncBoxes(const std::vector<BoxSummary>& boxes) {
    boxes_ = boxes;
    if (IsOpen() && page_ == NavPage::Files) {
        RebuildRows(false);
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::ApplyWindowStyleAndBackdrop() {
    if (!hwnd_) return;
    isDark_ = ResolveIsDark(settings_.themeMode);
    dbl::win::ApplyWindowBackdrop(
        hwnd_, settings_.material, CornerStyle::Round,
        isDark_, true, settings_.backgroundOpacity,
        settings_.material != BackdropMaterial::Solid,
        GetEffectiveAccentRgb(settings_));
}

void SettingsWindow::ApplySelfAppearance() {
    ApplyWindowStyleAndBackdrop();
    layoutDirty_ = true;
}

void SettingsWindow::HandleDpiChanged(HWND hwnd, UINT newDpi, RECT* suggestedRect) {
    if (newDpi > 0) dpi_ = newDpi;
    if (suggestedRect) {
        SetWindowPos(hwnd, nullptr, suggestedRect->left, suggestedRect->top,
                     suggestedRect->right - suggestedRect->left,
                     suggestedRect->bottom - suggestedRect->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
    DiscardRenderTarget();
    layoutDirty_ = true;
    InvalidateRect(hwnd, nullptr, FALSE);
}

void SettingsWindow::InvalidateDipRect(const D2D1_RECT_F& r) {
    if (!hwnd_) return;
    RECT px{};
    px.left = static_cast<LONG>(std::floor(r.left * static_cast<float>(dpi_) / 96.0f)) - 2;
    px.top = static_cast<LONG>(std::floor(r.top * static_cast<float>(dpi_) / 96.0f)) - 2;
    px.right = static_cast<LONG>(std::ceil(r.right * static_cast<float>(dpi_) / 96.0f)) + 2;
    px.bottom = static_cast<LONG>(std::ceil(r.bottom * static_cast<float>(dpi_) / 96.0f)) + 2;
    InvalidateRect(hwnd_, &px, FALSE);
}

// ============================================================================
// WndProc
// ============================================================================

LRESULT CALLBACK SettingsWindow::WndProcStatic(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    SettingsWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }
    if (self) return self->WndProc(hwnd, msg, wp, lp);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_NCCALCSIZE:
            if (wp) {
                if (IsZoomed(hwnd)) {
                    auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(lp);
                    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                    MONITORINFO mi{};
                    mi.cbSize = sizeof(mi);
                    if (GetMonitorInfoW(mon, &mi)) {
                        params->rgrc[0] = mi.rcWork;
                    }
                }
            }
            return 0;

        case WM_NCACTIVATE:
            if (!IsIconic(hwnd)) {
                InvalidateRect(hwnd, nullptr, FALSE);
                return TRUE;
            }
            break;

        case WM_NCPAINT:
            return 0;

        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            Render(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
            Render(reinterpret_cast<HDC>(wp));
            return 0;

        case WM_SIZE:
            if (wp != SIZE_MINIMIZED) {
                layoutDirty_ = true;
                CloseDropdown();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = S(kMinWindowWDip);
            mmi->ptMinTrackSize.y = S(kMinWindowHDip);
            HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfoW(mon, &mi)) {
                mmi->ptMaxPosition.x = mi.rcWork.left - mi.rcMonitor.left;
                mmi->ptMaxPosition.y = mi.rcWork.top - mi.rcMonitor.top;
                mmi->ptMaxSize.x = mi.rcWork.right - mi.rcWork.left;
                mmi->ptMaxSize.y = mi.rcWork.bottom - mi.rcWork.top;
            }
            return 0;
        }

        case WM_NCHITTEST: {
            if (dialogOpen_) {
                return HTCLIENT;
            }

            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            RECT rc{};
            GetWindowRect(hwnd, &rc);

            POINT clientPt = pt;
            ScreenToClient(hwnd, &clientPt);
            RECT cr{};
            GetClientRect(hwnd, &cr);
            const float cw = ToDip(cr.right - cr.left);
            const float dipX = ToDip(clientPt.x);
            const float dipY = ToDip(clientPt.y);
            const float captionLeft = cw - 3.0f * kCaptionBtnW;
            const bool onCaptionBtns = (dipY >= 0.0f && dipY < kTitleBarH && dipX >= captionLeft);

            if (onCaptionBtns) {
                return HTCLIENT;
            }

            if (!IsZoomed(hwnd)) {
                const int border = S(6.0f);
                const int topBorder = S(3.0f);
                const bool left = pt.x < rc.left + border;
                const bool right = pt.x >= rc.right - border;
                const bool top = (pt.y < rc.top + topBorder) && (dipX < captionLeft);
                const bool bottom = pt.y >= rc.bottom - border;
                if (top && left) return HTTOPLEFT;
                if (top && right) return HTTOPRIGHT;
                if (bottom && left) return HTBOTTOMLEFT;
                if (bottom && right) return HTBOTTOMRIGHT;
                if (left) return HTLEFT;
                if (right) return HTRIGHT;
                if (top) return HTTOP;
                if (bottom) return HTBOTTOM;
            }

            if (dipY >= 0.0f && dipY < kTitleBarH && dipX < captionLeft) {
                return HTCAPTION;
            }
            return HTCLIENT;
        }

        case WM_MOUSEMOVE:
            OnMouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;

        case WM_NCMOUSEMOVE: {
            TRACKMOUSEEVENT tme{};
            tme.cbSize = sizeof(tme);
            tme.dwFlags = TME_LEAVE | TME_NONCLIENT;
            tme.hwndTrack = hwnd;
            TrackMouseEvent(&tme);

            POINT clientPt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &clientPt);
            OnMouseMove(clientPt.x, clientPt.y);
            return 0;
        }

        case WM_MOUSELEAVE:
        case WM_NCMOUSELEAVE:
            OnMouseLeave();
            return 0;

        case WM_NCLBUTTONDOWN:
        case WM_NCRBUTTONDOWN:
            if (dropdownOpen_) {
                CloseDropdown();
            }
            break;

        case WM_ENTERSIZEMOVE:
            if (recordingHotkey_) {
                SetHotkeyRecording(false, true);
                RebuildRows();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            if (dropdownOpen_) {
                CloseDropdown();
            }
            break;

        case WM_LBUTTONDOWN:
            SetFocus(hwnd_);
            OnLButtonDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), wp);
            return 0;

        case WM_LBUTTONUP:
            OnLButtonUp(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;

        case WM_MOUSEWHEEL: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wp), pt.x, pt.y);
            return 0;
        }

        case kMsgRecordedKey: {
            if (!recordingHotkey_) return 0;
            const WPARAM vk = wp;
            const bool isUp = (lp & 1) != 0;
            const UINT mods = static_cast<UINT>((lp >> 8) & 0xFFFFu);
            if (isUp) {
                if (IsModifierVk(vk) && mods != recordingLiveMods_) {
                    recordingLiveMods_ = mods;
                    RebuildRows();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            if (IsModifierVk(vk)) {
                if (mods != recordingLiveMods_) {
                    recordingLiveMods_ = mods;
                    RebuildRows();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
                return 0;
            }
            HandleHotkeyKey(vk, mods);
            return 0;
        }

        case WM_KEYDOWN: {
            if (recordingHotkey_) {
                const WPARAM resolvedVk = (wp == VK_PROCESSKEY) ? ResolveProcessKeyVk(hwnd, lp) : wp;
                const UINT mods = CurrentModifiers();
                if (IsModifierVk(resolvedVk)) {
                    if (mods != recordingLiveMods_) {
                        recordingLiveMods_ = mods;
                        RebuildRows();
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                    return 0;
                }
                OnKeyDown(resolvedVk, false, mods);
                return 0;
            }
            OnKeyDown(wp, false, CurrentModifiers());
            return 0;
        }

        case WM_SYSKEYDOWN: {
            if (recordingHotkey_) {
                const WPARAM resolvedVk = (wp == VK_PROCESSKEY) ? ResolveProcessKeyVk(hwnd, lp) : wp;
                UINT mods = CurrentModifiers();
                if ((lp & (1L << 29)) != 0) mods |= MOD_ALT;
                if (IsModifierVk(resolvedVk)) {
                    if (mods != recordingLiveMods_) {
                        recordingLiveMods_ = mods;
                        RebuildRows();
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                    return 0;
                }
                OnKeyDown(resolvedVk, true, mods);
                return 0;
            }
            if (wp == VK_F4) {
                if (dialogOpen_) {
                    CloseDialog();
                    return 0;
                }
                break;
            }
            OnKeyDown(wp, true, CurrentModifiers());
            return 0;
        }

        case WM_KEYUP:
        case WM_SYSKEYUP:
            if (recordingHotkey_) {
                if (IsModifierVk(wp)) {
                    UINT mods = CurrentModifiers();
                    if (wp == VK_MENU || wp == VK_LMENU || wp == VK_RMENU) mods &= ~MOD_ALT;
                    if (mods != recordingLiveMods_) {
                        recordingLiveMods_ = mods;
                        RebuildRows();
                        InvalidateRect(hwnd, nullptr, FALSE);
                    }
                }
                return 0;
            }
            break;

        case WM_CHAR:
        case WM_SYSCHAR:
            if (recordingHotkey_) {
                return 0;
            }
            break;

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                bool needRebuild = false;
                if (recordingHotkey_) {
                    SetHotkeyRecording(false, true);
                    needRebuild = true;
                }
                if (dropdownOpen_) {
                    CloseDropdown();
                }
                if (needRebuild) {
                    RebuildRows();
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            break;

        case WM_KILLFOCUS: {
            bool needRebuild = false;
            if (recordingHotkey_) {
                SetHotkeyRecording(false, true);
                needRebuild = true;
            }
            if (dropdownOpen_) {
                CloseDropdown();
            }
            if (needRebuild) {
                RebuildRows();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_CAPTURECHANGED: {
            const bool endedDrag = draggingSlider_ || draggingHue_ >= 0;
            if (endedDrag) {
                NotifySettingsChanged();
            }
            draggingSlider_ = false;
            draggingSliderId_ = ItemId::None;
            draggingHue_ = -1;
            lastDragBackdropMs_ = 0;
            draggingScrollbar_ = false;
            pressedRowIndex_ = -1;
            pressedSlot_ = 0;
            pressedSwatchIndex_ = -2;
            pressedCaptionBtn_ = 0;
            pressedNav_ = -1;
            hamburgerPressed_ = false;
            dialogPressedBtn_ = 0;
            if (endedDrag) {
                ApplySelfAppearance();
                UpdateMemoryText();
                RebuildRows();
            } else {
                layoutDirty_ = true;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }

        case WM_TIMER:
            if (wp == kTimerMemory) {
                if (UpdateMemoryText()) {
                    RECT cr{};
                    GetClientRect(hwnd, &cr);
                    const float ch = ToDip(cr.bottom - cr.top);
                    if (navExpanded_) {
                        InvalidateDipRect(MemoryFooterRect(ch));
                    }
                    if (page_ == NavPage::General) {
                        for (auto& r : rows_) {
                            if (r.id == ItemId::MemoryUsage) {
                                r.valueText = memoryValueText_;
                                InvalidateDipRect(r.cardRect);
                                break;
                            }
                        }
                    }
                }
                return 0;
            }
            if (wp == kTimerAnim) {
                StepAnimations();
                return 0;
            }
            break;

        case WM_SETTINGCHANGE: {
            const bool sysDark = IsSystemDarkTheme();
            const uint32_t sysAccent = ResolveSystemAccentRgb();
            const bool themeChanged = (sysDark != lastSystemDark_);
            const bool accentChanged = (sysAccent != lastSystemAccent_);
            lastSystemDark_ = sysDark;
            lastSystemAccent_ = sysAccent;
            if (!themeChanged && !accentChanged) {
                return 0;
            }
            const bool usesSysTheme = (settings_.themeMode == ThemeMode::System);
            const bool usesSysAccent = (settings_.accentColorMode == AccentColorMode::System);
            if ((themeChanged && usesSysTheme) || (accentChanged && usesSysAccent)) {
                ApplySelfAppearance();
                RebuildRows();
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }

        case WM_DPICHANGED:
            HandleDpiChanged(hwnd, HIWORD(wp), reinterpret_cast<RECT*>(lp));
            return 0;

        case WM_CLOSE:
            Close();
            return 0;

        case WM_DESTROY:
            CloseDialog();
            CloseDropdown();
            KillTimer(hwnd, kTimerMemory);
            KillTimer(hwnd, kTimerAnim);
            UninstallHotkeyHook();
            if (recordingHotkey_) {
                recordingHotkey_ = false;
                recordingLiveMods_ = 0;
                if (callbacks_.onHotkeyRecordingChanged) callbacks_.onHotkeyRecordingChanged(false);
            }
            DiscardRenderTarget();
            ReleaseTextFormats();
            hwnd_ = nullptr;
            if (!closedNotified_) {
                closedNotified_ = true;
                if (callbacks_.onClosed) callbacks_.onClosed();
            }
            return 0;

        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ============================================================================
// View Model (Streamlined 4 Pages)
// ============================================================================

void SettingsWindow::BuildRowsForPage(NavPage page, std::vector<RowModel>& out) {
    auto sec = [&](const wchar_t* title) {
        RowModel r;
        r.kind = RowKind::SectionHeader;
        r.title = title;
        r.height = 28.0f;
        out.push_back(std::move(r));
    };
    auto add = [&](ItemId id) { out.push_back(MakeRow(id)); };

    switch (page) {
        case NavPage::General:
            sec(L"启动与托盘");
            add(ItemId::AutoStart);
            add(ItemId::AutoStartSilent);
            add(ItemId::TrayIconStyle);
            sec(L"运行状态与维护");
            add(ItemId::MemoryUsage);
            add(ItemId::PerformanceMode);
            add(ItemId::MaintenanceActions);
            break;

        case NavPage::Appearance:
            sec(L"主题与材质");
            add(ItemId::ThemeMode);
            add(ItemId::Material);
            add(ItemId::Opacity);
            sec(L"强调色与边框");
            add(ItemId::AccentColorMode);
            if (settings_.accentColorMode == AccentColorMode::Custom) {
                add(ItemId::AccentSwatches);
            }
            add(ItemId::CornerStyle);
            add(ItemId::ShowBorder);
            add(ItemId::ShowHeaderActions);
            break;

        case NavPage::Interaction:
            sec(L"呼出与窗口层级");
            add(ItemId::Hotkey);
            add(ItemId::DesktopDoubleClick);
            add(ItemId::LayerMode);
            add(ItemId::DynamicZOrder);
            sec(L"弹出与隐藏动画");
            add(ItemId::AnimEffect);
            add(ItemId::SlideDirection);
            add(ItemId::AnimSpeed);
            add(ItemId::PreviewAnimation);
            sec(L"窗口吸附");
            add(ItemId::SnapEnabled);
            add(ItemId::SnapSpacing);
            break;

        case NavPage::Files:
            sec(L"收纳目录");
            add(ItemId::StorageRoot);
            add(ItemId::CreateOrMap);
            sec(L"收纳盒显示与隐藏");
            if (boxes_.empty()) {
                RowModel emptyRow;
                emptyRow.kind = RowKind::Metric;
                emptyRow.icon = IconKind::Folder;
                emptyRow.title = L"暂无收纳盒";
                emptyRow.desc = L"请在上方新建收纳盒或映射本地文件夹";
                emptyRow.valueText = L"0 个";
                emptyRow.enabled = false;
                out.push_back(std::move(emptyRow));
            } else {
                for (const auto& box : boxes_) {
                    RowModel r;
                    r.kind = RowKind::Toggle;
                    r.id = ItemId::BoxVisibilityItem;
                    r.boxId = box.id;
                    r.icon = IconKind::Folder;
                    r.title = box.title.empty() ? L"未命名收纳盒" : box.title;
                    r.desc = box.hidden
                        ? (L"已隐藏 · " + box.folderPath)
                        : box.folderPath;
                    r.toggleOn = !box.hidden;
                    r.enabled = true;
                    r.height = 60.0f;
                    out.push_back(std::move(r));
                }
            }
            sec(L"文件展示与拖拽");
            add(ItemId::ShowImageThumbnails);
            add(ItemId::ShowFileExtensions);
            add(ItemId::OpenOnSingleClick);
            add(ItemId::ItemSpacing);
            add(ItemId::DropAction);
            break;

        default:
            break;
    }
}

SettingsWindow::RowModel SettingsWindow::MakeRow(ItemId id) const {
    RowModel r;
    r.id = id;
    r.height = 60.0f;

    auto opts = [&](std::initializer_list<const wchar_t*> list) {
        for (const wchar_t* s : list) r.options.emplace_back(s);
    };

    switch (id) {
        case ItemId::AutoStart:
            r.kind = RowKind::Toggle;
            r.icon = IconKind::Flag;
            r.title = L"开机自动启动";
            r.desc = L"登录 Windows 后在后台自动启动 DeskBoxLite";
            r.toggleOn = AutoStart::IsEnabled();
            break;

        case ItemId::AutoStartSilent: {
            const bool autoOn = AutoStart::IsEnabled();
            r.kind = RowKind::Toggle;
            r.icon = IconKind::Moon;
            r.title = L"开机静默启动";
            r.desc = autoOn
                ? L"自启后保持收纳盒隐藏，可通过快捷键或托盘随时呼出"
                : L"请先开启“开机自动启动”后再配置此选项";
            r.toggleOn = settings_.autoStartSilent;
            r.enabled = autoOn;
            break;
        }

        case ItemId::TrayIconStyle:
            r.kind = RowKind::Dropdown;
            r.icon = IconKind::Tray;
            r.title = L"托盘图标样式";
            r.desc = L"选择任务栏通知区域图标风格（跟随系统会自动适配深浅任务栏反色）";
            opts({L"跟随系统", L"应用图标", L"浅色单色", L"深色单色"});
            r.selectedIndex = static_cast<int>(settings_.trayIconStyle);
            break;

        case ItemId::MemoryUsage:
            r.kind = RowKind::Metric;
            r.icon = IconKind::Memory;
            r.title = L"当前运行内存";
            r.desc = L"进程私有内存占用（含所有收纳盒与本设置窗口）";
            r.valueText = memoryValueText_;
            r.height = 64.0f;
            break;

        case ItemId::PerformanceMode:
            r.kind = RowKind::Dropdown;
            r.icon = IconKind::Speed;
            r.title = L"性能与内存模式";
            r.desc = L"缓存上限（图标/缩略图）：省资源 128/32 · 均衡 256/64 · 最佳 512/160";
            opts({L"省资源", L"均衡", L"最佳体验"});
            if (settings_.performanceMode == PerformanceMode::Balanced) r.selectedIndex = 1;
            else if (settings_.performanceMode == PerformanceMode::BestExperience) r.selectedIndex = 2;
            else r.selectedIndex = 0;
            break;

        case ItemId::MaintenanceActions:
            r.kind = RowKind::Buttons;
            r.icon = IconKind::Clean;
            r.title = L"维护与数据";
            r.desc = callbacks_.onGetCacheSummary ? callbacks_.onGetCacheSummary() : L"管理图标缓存、配置文件或恢复默认外观";
            r.btn1Text = L"释放缓存";
            r.btn2Text = L"打开数据目录";
            r.btn3Text = L"恢复默认";
            r.height = 64.0f;
            break;

        case ItemId::ThemeMode:
            r.kind = RowKind::Dropdown;
            r.icon = IconKind::Palette;
            r.title = L"应用主题";
            r.desc = L"切换设置窗口与收纳盒的深浅外观";
            opts({L"跟随系统", L"浅色", L"深色"});
            r.selectedIndex = static_cast<int>(settings_.themeMode);
            break;

        case ItemId::Material:
            r.kind = RowKind::Dropdown;
            r.icon = IconKind::Layers;
            r.title = L"窗口材质";
            r.desc = L"本设置窗口与桌面收纳盒实时同步预览材质效果";
            opts({L"云母 (Mica)", L"云母 Alt", L"亚克力 (Acrylic)", L"纯色"});
            r.selectedIndex = static_cast<int>(settings_.material);
            break;

        case ItemId::Opacity:
            r.kind = RowKind::Slider;
            r.icon = IconKind::Droplet;
            r.title = L"背景不透明度";
            r.desc = L"拖动实时调整收纳盒与本窗口的材质浓度";
            r.sliderMin = 30;
            r.sliderMax = 100;
            r.sliderValue = std::clamp(static_cast<int>(settings_.backgroundOpacity * 100.0f / 255.0f + 0.5f), 30, 100);
            r.valueText = std::to_wstring(r.sliderValue) + L"%";
            break;

        case ItemId::CornerStyle:
            r.kind = RowKind::Dropdown;
            r.icon = IconKind::Corner;
            r.title = L"格子圆角";
            r.desc = L"控制桌面收纳盒窗口的圆角弧度";
            opts({L"标准圆角", L"小圆角", L"直角"});
            r.selectedIndex = static_cast<int>(settings_.cornerStyle);
            break;

        case ItemId::ShowBorder:
            r.kind = RowKind::Toggle;
            r.icon = IconKind::Border;
            r.title = L"显示收纳盒边框";
            r.desc = L"在收纳盒边缘绘制细腻的高光描边";
            r.toggleOn = settings_.showBorder;
            break;

        case ItemId::ShowHeaderActions:
            r.kind = RowKind::Toggle;
            r.icon = IconKind::Border;
            r.title = L"悬停显示标题栏按钮";
            r.desc = L"鼠标移至收纳盒顶部时显示视图、排序与更多操作按钮";
            r.toggleOn = settings_.showHeaderActions;
            break;

        case ItemId::AccentColorMode:
            r.kind = RowKind::Dropdown;
            r.icon = IconKind::Palette;
            r.title = L"主题强调色";
            r.desc = settings_.accentColorMode == AccentColorMode::Custom
                ? (L"当前自定义色 " + FormatHexColor(settings_.customAccentColor))
                : (L"跟随 Windows 强调色 (" + FormatHexColor(ResolveSystemAccentRgb()) + L")");
            opts({L"跟随 Windows", L"自定义颜色"});
            r.selectedIndex = settings_.accentColorMode == AccentColorMode::Custom ? 1 : 0;
            break;

        case ItemId::AccentSwatches:
            r.kind = RowKind::Swatches;
            r.icon = IconKind::Droplet;
            r.title = L"自定义主题色";
            r.desc = L"点击色板或拖动色相条自定义";
            r.height = 62.0f;
            break;

        case ItemId::Hotkey:
            r.kind = RowKind::Hotkey;
            r.icon = IconKind::Keyboard;
            r.title = L"全局快捷键";
            if (recordingHotkey_) {
                r.btn1Text = recordingLiveMods_ != 0
                    ? (FormatModifierPrefix(recordingLiveMods_) + L" + …")
                    : L"按下组合键…";
                r.desc = !hotkeyStatusText_.empty()
                    ? hotkeyStatusText_
                    : L"按下组合键，或 F1–F24（Esc 取消）";
            } else if (!hotkeyStatusText_.empty()) {
                r.btn1Text = HotkeyLabel(settings_.hotkey);
                r.desc = hotkeyStatusText_;
            } else {
                r.btn1Text = HotkeyLabel(settings_.hotkey);
                r.desc = settings_.hotkey.vk == 0
                    ? L"尚未设置 · 点击右侧按钮开始录制"
                    : (L"当前: " + HotkeyLabel(settings_.hotkey) + L" · 点击右侧按键框更改");
            }
            r.btn2Text = L"清除";
            r.btn1Accent = recordingHotkey_;
            r.height = 64.0f;
            break;

        case ItemId::DesktopDoubleClick:
            r.kind = RowKind::Toggle;
            r.icon = IconKind::Sparkle;
            r.title = L"双击桌面空白处呼出/隐藏";
            r.desc = L"双击桌面空白区域切换显示或收起收纳盒（置顶态下可先退回桌面；双击图标不触发）";
            r.toggleOn = settings_.desktopDoubleClickEnabled;
            break;

        case ItemId::LayerMode:
            r.kind = RowKind::Dropdown;
            r.icon = IconKind::GridLayer;
            r.title = L"窗口层级模式";
            r.desc = settings_.layerMode == LayerMode::DynamicDesktop
                ? L"贴合桌面图标层，按 Win+D 也不会消失"
                : L"快捷键浮到前台，失焦后自动隐藏";
            opts({L"动态常驻桌面 (Win+D 不消失)", L"纯快捷呼出 (失焦自动隐藏)"});
            r.selectedIndex = settings_.layerMode == LayerMode::DynamicDesktop ? 0 : 1;
            break;

        case ItemId::DynamicZOrder: {
            const bool isDynamicDesktop = (settings_.layerMode == LayerMode::DynamicDesktop);
            r.kind = RowKind::Toggle;
            r.icon = IconKind::Layers;
            r.title = L"动态层级（点击置顶 / 失焦置底）";
            r.desc = isDynamicDesktop
                ? L"常驻桌面时，点击格子显示在软件之上，点击软件后格子回到软件之下"
                : L"仅在“动态常驻桌面”模式下生效";
            r.toggleOn = isDynamicDesktop ? settings_.dynamicZOrder : false;
            r.enabled = isDynamicDesktop;
            break;
        }

        case ItemId::AnimEffect:
            r.kind = RowKind::Dropdown;
            r.icon = IconKind::Sparkle;
            r.title = L"过渡效果";
            r.desc = L"控制收纳盒弹出与隐藏时的动画风格";
            opts({L"贴边滑出", L"轻滑淡入", L"纯净淡入", L"无动画"});
            r.selectedIndex = static_cast<int>(settings_.animEffect);
            break;

        case ItemId::SlideDirection:
            r.kind = RowKind::Dropdown;
            r.icon = IconKind::Direction;
            r.title = L"滑出方向";
            r.desc = L"仅在“贴边滑出”与“轻滑淡入”模式下生效";
            opts({L"右侧", L"左侧", L"顶部", L"底部", L"自动最近边"});
            r.selectedIndex = static_cast<int>(settings_.slideDirection);
            r.enabled = (settings_.animEffect == AnimationEffect::ScreenEdgeSlide ||
                         settings_.animEffect == AnimationEffect::SlideFade);
            break;

        case ItemId::AnimSpeed:
            r.kind = RowKind::Dropdown;
            r.icon = IconKind::Speed;
            r.title = L"动画速度";
            r.desc = L"调整弹出与隐藏动画的持续时长";
            opts({L"快速", L"标准", L"舒缓"});
            r.selectedIndex = static_cast<int>(settings_.animSpeed);
            r.enabled = settings_.animEffect != AnimationEffect::None;
            break;

        case ItemId::PreviewAnimation: {
            const bool hasAnim = (settings_.animEffect != AnimationEffect::None);
            r.kind = RowKind::Buttons;
            r.icon = IconKind::Play;
            r.title = L"预览动画";
            r.desc = hasAnim
                ? L"演示全部桌面收纳盒的弹出与隐藏效果"
                : L"当前为“无动画”，请先选择过渡效果后再预览";
            r.btn1Text = L"播放预览";
            r.btn1Accent = hasAnim;
            r.enabled = hasAnim;
            break;
        }

        case ItemId::SnapEnabled:
            r.kind = RowKind::Toggle;
            r.icon = IconKind::Magnet;
            r.title = L"边缘与格子吸附";
            r.desc = L"拖动或缩放收纳盒时自动吸附其他格子与屏幕边缘（按住 Alt 临时禁用）";
            r.toggleOn = settings_.snapEnabled;
            break;

        case ItemId::SnapSpacing:
            r.kind = RowKind::Dropdown;
            r.icon = IconKind::Direction;
            r.title = L"吸附间距";
            r.desc = L"设置格子之间以及贴靠屏幕边缘时保留的像素间隙";
            opts({L"0 px（紧贴）", L"5 px（默认）", L"8 px", L"12 px", L"16 px"});
            r.selectedIndex = SnapSpacingToOptionIndex(settings_.snapSpacing);
            r.enabled = settings_.snapEnabled;
            break;

        case ItemId::StorageRoot:
            r.kind = RowKind::Buttons;
            r.icon = IconKind::Folder;
            r.title = L"默认收纳根目录";
            r.desc = GetEffectiveStorageRoot(settings_);
            r.btn1Text = L"更改";
            r.btn1Accent = true;
            r.btn2Text = L"打开";
            r.height = 64.0f;
            break;

        case ItemId::CreateOrMap:
            r.kind = RowKind::Buttons;
            r.icon = IconKind::Plus;
            r.title = L"收纳盒管理";
            r.desc = L"新建托管收纳盒，或将本地已有文件夹映射到桌面";
            r.btn1Text = L"新建收纳盒";
            r.btn2Text = L"映射文件夹";
            break;

        case ItemId::ShowImageThumbnails:
            r.kind = RowKind::Toggle;
            r.icon = IconKind::Image;
            r.title = L"图片缩略图";
            r.desc = L"图片文件显示预览缩略图，关闭后仅显示系统图标";
            r.toggleOn = settings_.showImageThumbnails;
            break;

        case ItemId::ShowFileExtensions:
            r.kind = RowKind::Toggle;
            r.icon = IconKind::Tag;
            r.title = L"显示文件扩展名";
            r.desc = L"在收纳盒内显示 .txt、.png 等文件后缀";
            r.toggleOn = settings_.showFileExtensions;
            break;

        case ItemId::OpenOnSingleClick:
            r.kind = RowKind::Toggle;
            r.icon = IconKind::Play;
            r.title = L"单击打开文件";
            r.desc = L"开启后单击即可打开文件或文件夹（关闭时双击打开）";
            r.toggleOn = settings_.openOnSingleClick;
            break;

        case ItemId::ItemSpacing:
            r.kind = RowKind::Slider;
            r.icon = IconKind::GridLayer;
            r.title = L"文件显示间隔";
            r.desc = L"拖动实时调整网格与列表视图中相邻文件的间距";
            r.sliderMin = 0;
            r.sliderMax = 24;
            r.sliderValue = std::clamp(settings_.itemSpacing, 0, 24);
            r.valueText = std::to_wstring(r.sliderValue) + L" px";
            break;

        case ItemId::DropAction:
            r.kind = RowKind::Dropdown;
            r.icon = IconKind::CopyMove;
            r.title = L"拖入默认动作";
            r.desc = L"按住 Shift 移动、Ctrl 复制、Alt 创建快捷方式";
            opts({L"跟随 Windows 默认", L"复制原文件", L"移动原文件"});
            r.selectedIndex = static_cast<int>(settings_.dropAction);
            break;

        default:
            break;
    }

    if (!r.options.empty() && r.selectedIndex >= 0 &&
        r.selectedIndex < static_cast<int>(r.options.size())) {
        r.valueText = r.options[static_cast<size_t>(r.selectedIndex)];
    }
    return r;
}

void SettingsWindow::RebuildRows(bool resetScroll) {
    ItemId focusedId = ItemId::None;
    std::wstring focusedBoxId;
    if (!resetScroll && focusedRowIndex_ >= 0 &&
        focusedRowIndex_ < static_cast<int>(rows_.size())) {
        focusedId = rows_[static_cast<size_t>(focusedRowIndex_)].id;
        focusedBoxId = rows_[static_cast<size_t>(focusedRowIndex_)].boxId;
    }

    rows_.clear();
    if (callbacks_.onGetBoxes) {
        boxes_ = callbacks_.onGetBoxes();
    }
    BuildRowsForPage(page_, rows_);
    if (resetScroll) {
        scrollOffset_ = 0.0f;
        hotkeyStatusText_.clear();
        hotkeyError_ = false;
    }

    focusedRowIndex_ = -1;
    if (focusedId != ItemId::None) {
        for (size_t i = 0; i < rows_.size(); ++i) {
            if (rows_[i].id == focusedId && rows_[i].boxId == focusedBoxId && rows_[i].enabled) {
                focusedRowIndex_ = static_cast<int>(i);
                break;
            }
        }
    }

    CloseDropdown();
    layoutDirty_ = true;
}

void SettingsWindow::LayoutRows() {
    layoutDirty_ = false;
    if (!hwnd_) return;

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float clientW = ToDip(rc.right - rc.left);
    const float clientH = ToDip(rc.bottom - rc.top);
    const float navW = navExpanded_ ? kExpandedNavW : kCompactNavW;

    const float left = navW + 28.0f;
    const float right = std::max(left + 320.0f, clientW - 28.0f);
    const float cardW = right - left;

    float contentY = kContentTopInset;

    for (size_t i = 0; i < rows_.size(); ++i) {
        RowModel& r = rows_[i];
        if (r.kind == RowKind::SectionHeader) {
            if (i > 0) contentY += 12.0f;
            r.height = 26.0f;
        }

        const bool isStackedButtons = (r.kind == RowKind::Buttons && !r.btn3Text.empty() && cardW < 510.0f);
        const bool isStackedHotkey = (r.kind == RowKind::Hotkey && cardW < 500.0f);
        const bool isStackedSwatches = (r.kind == RowKind::Swatches && cardW < 530.0f);
        r.stacked = (isStackedButtons || isStackedHotkey || isStackedSwatches);
        const float rowH = r.stacked ? 98.0f : r.height;

        r.cardRect = D2D1::RectF(left, contentY - scrollOffset_, left + cardW, contentY - scrollOffset_ + rowH);
        r.ctrl1Rect = EmptyRect();
        r.ctrl2Rect = EmptyRect();
        r.ctrl3Rect = EmptyRect();
        r.trackRect = EmptyRect();
        for (int s = 0; s < 6; ++s) r.swatchRects[s] = EmptyRect();

        const float cardRight = r.cardRect.right;
        const float cy = r.stacked ? (r.cardRect.bottom - 24.0f) : ((r.cardRect.top + r.cardRect.bottom) * 0.5f);
        const float rRight = cardRight - 16.0f;

        if (r.kind == RowKind::Toggle) {
            r.ctrl1Rect = D2D1::RectF(rRight - 40.0f, cy - 10.0f, rRight, cy + 10.0f);
            r.trackRect = r.ctrl1Rect;
        } else if (r.kind == RowKind::Dropdown) {
            float w = 160.0f;
            for (const auto& opt : r.options) {
                w = std::max(w, MeasureTextWidth(opt, fmtControl_) + 44.0f);
            }
            w = std::clamp(w, 160.0f, 260.0f);
            r.ctrl1Rect = D2D1::RectF(rRight - w, cy - 16.0f, rRight, cy + 16.0f);
        } else if (r.kind == RowKind::Slider) {
            const float trackW = std::clamp(cardW * 0.28f, 108.0f, 168.0f);
            const float trackRight = rRight - 64.0f;
            r.trackRect = D2D1::RectF(trackRight - trackW, cy - 2.0f, trackRight, cy + 2.0f);
            r.ctrl1Rect = D2D1::RectF(trackRight - trackW - 12.0f, cy - 16.0f, trackRight + 12.0f, cy + 16.0f);
        } else if (r.kind == RowKind::Buttons) {
            std::wstring labels[3] = {r.btn1Text, r.btn2Text, r.btn3Text};
            float widths[3] = {0.0f, 0.0f, 0.0f};
            float totalW = 0.0f;
            int count = 0;
            for (int b = 0; b < 3; ++b) {
                if (!labels[b].empty()) {
                    widths[b] = std::max(60.0f, MeasureTextWidth(labels[b], fmtButton_) + 24.0f);
                    totalW += widths[b];
                    ++count;
                }
            }
            if (count > 1) totalW += (count - 1) * 8.0f;
            float bx = rRight - totalW;
            for (int b = 0; b < 3; ++b) {
                if (!labels[b].empty()) {
                    D2D1_RECT_F rect = D2D1::RectF(bx, cy - 15.0f, bx + widths[b], cy + 15.0f);
                    if (b == 0) r.ctrl1Rect = rect;
                    else if (b == 1) r.ctrl2Rect = rect;
                    else r.ctrl3Rect = rect;
                    bx += widths[b] + 8.0f;
                }
            }
        } else if (r.kind == RowKind::Hotkey) {
            const float clearW = 58.0f;
            r.ctrl2Rect = D2D1::RectF(rRight - clearW, cy - 15.0f, rRight, cy + 15.0f);
            const std::wstring label = r.btn1Text.empty() ? L"未设置" : r.btn1Text;
            float capW = recordingHotkey_
                ? std::clamp(MeasureTextWidth(label, fmtButton_) + 34.0f, 148.0f, 220.0f)
                : std::clamp(MeasureTextWidth(label, fmtButton_) + 34.0f, 88.0f, 220.0f);
            r.ctrl1Rect = D2D1::RectF(r.ctrl2Rect.left - 8.0f - capW, cy - 15.0f, r.ctrl2Rect.left - 8.0f, cy + 15.0f);
        } else if (r.kind == RowKind::Swatches) {
            const float hueW = 112.0f;
            r.trackRect = D2D1::RectF(rRight - hueW, cy - 7.0f, rRight, cy + 7.0f);
            float swRight = r.trackRect.left - 16.0f;
            for (int s = 5; s >= 0; --s) {
                r.swatchRects[s] = D2D1::RectF(swRight - 24.0f, cy - 12.0f, swRight, cy + 12.0f);
                swRight -= 30.0f;
            }
            r.ctrl1Rect = D2D1::RectF(r.swatchRects[0].left - 6.0f, cy - 18.0f, r.trackRect.right + 6.0f, cy + 18.0f);
        } else if (r.kind == RowKind::Metric) {
            r.ctrl1Rect = D2D1::RectF(rRight - 140.0f, cy - 18.0f, rRight, cy + 18.0f);
        }

        contentY += rowH + kCardGap;
    }

    const float totalH = (contentY - kContentTopInset) + 18.0f;
    const float viewportH = std::max(80.0f, clientH - kContentTopInset - 8.0f);
    maxScroll_ = std::max(0.0f, totalH - viewportH);
    hasScrollbar_ = maxScroll_ > 1.0f;

    if (scrollOffset_ > maxScroll_) {
        const float delta = scrollOffset_ - maxScroll_;
        scrollOffset_ = maxScroll_;
        for (auto& r : rows_) {
            r.cardRect.top += delta; r.cardRect.bottom += delta;
            r.ctrl1Rect.top += delta; r.ctrl1Rect.bottom += delta;
            r.ctrl2Rect.top += delta; r.ctrl2Rect.bottom += delta;
            r.ctrl3Rect.top += delta; r.ctrl3Rect.bottom += delta;
            r.trackRect.top += delta; r.trackRect.bottom += delta;
            for (int s = 0; s < 6; ++s) {
                r.swatchRects[s].top += delta;
                r.swatchRects[s].bottom += delta;
            }
        }
    } else if (scrollOffset_ < 0.0f) {
        scrollOffset_ = 0.0f;
    }

    const float trackRight = clientW - 4.0f;
    scrollbarTrackRect_ = D2D1::RectF(trackRight - 6.0f, kContentTopInset, trackRight, clientH - 8.0f);
    scrollbarThumbRect_ = EmptyRect();
    if (hasScrollbar_) {
        float trackH = scrollbarTrackRect_.bottom - scrollbarTrackRect_.top;
        float thumbH = std::max(32.0f, trackH * (viewportH / (viewportH + maxScroll_)));
        float ratio = maxScroll_ > 0.0f ? (scrollOffset_ / maxScroll_) : 0.0f;
        float tTop = scrollbarTrackRect_.top + ratio * (trackH - thumbH);
        scrollbarThumbRect_ = D2D1::RectF(trackRight - 6.0f, tTop, trackRight, tTop + thumbH);
    }

    if (dialogOpen_) {
        const float dw = std::min(500.0f, clientW - 64.0f);
        const float dh = 236.0f;
        const float dx = (clientW - dw) * 0.5f;
        const float dy = (clientH - dh) * 0.5f;
        dialogRect_ = D2D1::RectF(dx, dy, dx + dw, dy + dh);

        const float btnTop = dy + dh - 50.0f;
        const float btnBot = dy + dh - 16.0f;
        dialogBtnPrimary_ = D2D1::RectF(dx + dw - 16.0f - 96.0f, btnTop, dx + dw - 16.0f, btnBot);
        dialogBtnSecondary_ = D2D1::RectF(dialogBtnPrimary_.left - 8.0f - 84.0f, btnTop, dialogBtnPrimary_.left - 8.0f, btnBot);
    }
}

void SettingsWindow::EnsureLayout() {
    if (layoutDirty_ || dialogOpen_) {
        LayoutRows();
    }
}

bool SettingsWindow::UpdateMemoryText() {
    wchar_t buf[32]{};
    swprintf_s(buf, L"%.1f MB", GetCurrentProcessMemoryMB());
    if (memoryValueText_ == buf) {
        return false;
    }
    memoryValueText_ = buf;
    return true;
}

// ============================================================================
// Actions & State Transitions
// ============================================================================

void SettingsWindow::NotifySettingsChanged() {
    if (callbacks_.onSettingsChanged) {
        callbacks_.onSettingsChanged(settings_);
    }
}

LRESULT CALLBACK SettingsWindow::HotkeyHookProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode == HC_ACTION && recordingHwnd_ && IsWindow(recordingHwnd_) &&
        GetForegroundWindow() == recordingHwnd_) {
        const bool isDown = (wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN);
        const bool isUp = (wp == WM_KEYUP || wp == WM_SYSKEYUP);
        if (isDown || isUp) {
            const auto* ks = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
            const UINT vk = static_cast<UINT>(ks->vkCode);
            // Track modifier state inside the hook because returning 1 prevents OS key-state updates.
            const UINT bit = HookBitForModifierVk(vk);
            if (bit != 0) {
                if (isDown) {
                    hookHeldModsMask_ |= bit;
                } else {
                    hookHeldModsMask_ &= ~bit;
                }
            }
            const UINT mods = ModsFromHookMask(hookHeldModsMask_);

            // Never block Windows system shortcuts (Alt+Tab, Alt+F4, Win+L, Win+D, Ctrl+Shift+Esc, Ctrl+Alt+Del).
            if (isDown && IsHookPassthroughSystemCombo(vk, mods)) {
                if (!(vk == VK_DELETE && (mods & MOD_CONTROL) && (mods & MOD_ALT))) {
                    PostMessageW(recordingHwnd_, kMsgRecordedKey, static_cast<WPARAM>(VK_ESCAPE), 0);
                }
                return CallNextHookEx(hotkeyHook_, nCode, wp, lp);
            }

            // Allow LLKHF_INJECTED so both physical keyboards and SendInput work seamlessly.
            const LPARAM packed = static_cast<LPARAM>((isUp ? 1u : 0u) | (mods << 8));
            PostMessageW(recordingHwnd_, kMsgRecordedKey, static_cast<WPARAM>(vk), packed);
            return 1;
        }
    }
    return CallNextHookEx(hotkeyHook_, nCode, wp, lp);
}

void SettingsWindow::InstallHotkeyHook() {
    if (!hwnd_) return;
    if (hotkeyHook_) {
        UninstallHotkeyHook();
    }
    recordingOwner_ = this;
    recordingHwnd_ = hwnd_;
    hookHeldModsMask_ = SeedHookModsMask();
    hotkeyHook_ = SetWindowsHookExW(WH_KEYBOARD_LL, &SettingsWindow::HotkeyHookProc, hInstance_, 0);
    if (!hotkeyHook_) {
        recordingOwner_ = nullptr;
        recordingHwnd_ = nullptr;
        hookHeldModsMask_ = 0;
    }
}

void SettingsWindow::UninstallHotkeyHook() {
    if (recordingOwner_ == this || (recordingOwner_ == nullptr && hotkeyHook_ != nullptr)) {
        if (hotkeyHook_) {
            UnhookWindowsHookEx(hotkeyHook_);
            hotkeyHook_ = nullptr;
        }
        recordingHwnd_ = nullptr;
        recordingOwner_ = nullptr;
        hookHeldModsMask_ = 0;
    }
}

void SettingsWindow::SetHotkeyRecording(bool recording, bool restorePrevious) {
    if (recording) {
        if (recordingHotkey_) return;
        recordingHotkey_ = true;
        recordingLiveMods_ = 0;
        CloseDropdown();
        hotkeyError_ = false;
        hotkeyStatusText_.clear();
        if (hwnd_) {
            SetFocus(hwnd_);
        }
        InstallHotkeyHook();
        if (callbacks_.onHotkeyRecordingChanged) {
            callbacks_.onHotkeyRecordingChanged(true);
        }
    } else {
        const bool wasRecording = recordingHotkey_;
        recordingHotkey_ = false;
        recordingLiveMods_ = 0;
        UninstallHotkeyHook();
        if (wasRecording && restorePrevious && callbacks_.onHotkeyRecordingChanged) {
            callbacks_.onHotkeyRecordingChanged(false);
        }
    }
}

void SettingsWindow::OpenDropdownForRow(const RowModel& row) {
    if (dropdownOpen_ && dropdownItemId_ == row.id) {
        CloseDropdown();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (!row.enabled || row.options.empty()) return;

    if (recordingHotkey_) SetHotkeyRecording(false);

    dropdownOpen_ = true;
    dropdownItemId_ = row.id;
    dropdownAnchor_ = row.ctrl1Rect;
    dropdownOptions_ = row.options;
    dropdownHighlight_ = row.selectedIndex;
    dropdownHoverIndex_ = row.selectedIndex;

    const float itemH = 34.0f;
    const float h = static_cast<float>(dropdownOptions_.size()) * itemH + 10.0f;
    const float w = std::max(dropdownAnchor_.right - dropdownAnchor_.left, 180.0f);

    RECT rc{};
    GetClientRect(hwnd_, &rc);
    const float clientW = ToDip(rc.right - rc.left);
    const float clientH = ToDip(rc.bottom - rc.top);

    float x = dropdownAnchor_.left;
    if (x + w > clientW - 12.0f) x = std::max(12.0f, clientW - 12.0f - w);

    float y = dropdownAnchor_.bottom + 6.0f;
    if (y + h > clientH - 10.0f) {
        y = dropdownAnchor_.top - h - 6.0f;
    }
    const float minY = kContentTopInset;
    if (y < minY) y = minY;
    if (y + h > clientH - 10.0f && clientH - 10.0f - h >= minY) {
        y = clientH - 10.0f - h;
    }

    dropdownPopupRect_ = D2D1::RectF(x, y, x + w, y + h);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::CloseDropdown() {
    if (!dropdownOpen_) return;
    dropdownOpen_ = false;
    dropdownItemId_ = ItemId::None;
    dropdownHoverIndex_ = -1;
    dropdownOptions_.clear();
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::CommitDropdownSelection(int optionIndex) {
    if (!dropdownOpen_) return;
    const ItemId id = dropdownItemId_;
    const int n = static_cast<int>(dropdownOptions_.size());
    if (optionIndex < 0 || optionIndex >= n) return;

    switch (id) {
        case ItemId::ThemeMode:
            settings_.themeMode = static_cast<ThemeMode>(std::clamp(optionIndex, 0, 2));
            break;
        case ItemId::AccentColorMode:
            settings_.accentColorMode = optionIndex == 1 ? AccentColorMode::Custom : AccentColorMode::System;
            break;
        case ItemId::Material:
            settings_.material = static_cast<BackdropMaterial>(std::clamp(optionIndex, 0, 3));
            break;
        case ItemId::CornerStyle:
            settings_.cornerStyle = static_cast<CornerStyle>(std::clamp(optionIndex, 0, 2));
            break;
        case ItemId::LayerMode:
            settings_.layerMode = optionIndex == 0 ? LayerMode::DynamicDesktop : LayerMode::QuickReveal;
            break;
        case ItemId::AnimEffect:
            settings_.animEffect = static_cast<AnimationEffect>(std::clamp(optionIndex, 0, 3));
            break;
        case ItemId::SlideDirection:
            settings_.slideDirection = static_cast<SlideDirection>(std::clamp(optionIndex, 0, 4));
            break;
        case ItemId::AnimSpeed:
            settings_.animSpeed = static_cast<AnimationSpeed>(std::clamp(optionIndex, 0, 2));
            break;
        case ItemId::TrayIconStyle:
            settings_.trayIconStyle = static_cast<TrayIconStyle>(std::clamp(optionIndex, 0, 3));
            break;
        case ItemId::PerformanceMode:
            if (optionIndex == 1) settings_.performanceMode = PerformanceMode::Balanced;
            else if (optionIndex == 2) settings_.performanceMode = PerformanceMode::BestExperience;
            else settings_.performanceMode = PerformanceMode::ResourceSaver;
            break;
        case ItemId::DropAction:
            settings_.dropAction = static_cast<DropAction>(std::clamp(optionIndex, 0, 2));
            break;
        case ItemId::SnapSpacing:
            settings_.snapSpacing = kSnapSpacingOptions[std::clamp(optionIndex, 0, 4)];
            break;
        default:
            break;
    }

    CloseDropdown();
    NotifySettingsChanged();
    ApplySelfAppearance();
    RebuildRows();
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::HandleToggleClick(RowModel& row) {
    if (!row.enabled) return;
    const bool newVal = !row.toggleOn;

    switch (row.id) {
        case ItemId::AutoStart:
            settings_.autoStart = !AutoStart::IsEnabled();
            if (callbacks_.onAutoStartChanged) {
                callbacks_.onAutoStartChanged(settings_.autoStart, settings_.autoStartSilent);
            }
            settings_.autoStart = AutoStart::IsEnabled();
            break;
        case ItemId::AutoStartSilent:
            settings_.autoStartSilent = newVal;
            if (AutoStart::IsEnabled() && callbacks_.onAutoStartChanged) {
                callbacks_.onAutoStartChanged(true, settings_.autoStartSilent);
            }
            NotifySettingsChanged();
            break;
        case ItemId::ShowBorder:
            settings_.showBorder = newVal;
            NotifySettingsChanged();
            break;
        case ItemId::ShowHeaderActions:
            settings_.showHeaderActions = newVal;
            NotifySettingsChanged();
            break;
        case ItemId::ShowImageThumbnails:
            settings_.showImageThumbnails = newVal;
            NotifySettingsChanged();
            break;
        case ItemId::ShowFileExtensions:
            settings_.showFileExtensions = newVal;
            NotifySettingsChanged();
            break;
        case ItemId::OpenOnSingleClick:
            settings_.openOnSingleClick = newVal;
            NotifySettingsChanged();
            break;
        case ItemId::SnapEnabled:
            settings_.snapEnabled = newVal;
            NotifySettingsChanged();
            break;
        case ItemId::DynamicZOrder:
            settings_.dynamicZOrder = newVal;
            NotifySettingsChanged();
            break;
        case ItemId::DesktopDoubleClick:
            settings_.desktopDoubleClickEnabled = newVal;
            NotifySettingsChanged();
            break;
        case ItemId::BoxVisibilityItem:
            for (auto& box : boxes_) {
                if (box.id == row.boxId) {
                    box.hidden = !newVal;
                    break;
                }
            }
            if (callbacks_.onSetBoxHidden) {
                callbacks_.onSetBoxHidden(row.boxId, !newVal);
            }
            break;
        default:
            break;
    }

    const bool animTarget = (row.id == ItemId::AutoStart) ? settings_.autoStart : newVal;
    StartToggleAnim(row.id, animTarget, row.boxId);
    UpdateMemoryText();
    RebuildRows();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::HandleHotkeySlotClick(int slot) {
    if (slot == 1) {
        SetHotkeyRecording(!recordingHotkey_, true);
        RebuildRows();
        InvalidateRect(hwnd_, nullptr, FALSE);
    } else if (slot == 2) {
        if (settings_.hotkey.vk == 0) return;
        SetHotkeyRecording(false, false);
        std::wstring msg;
        bool ok = callbacks_.onHotkeyChanged ? callbacks_.onHotkeyChanged(HotkeyConfig{0, 0}, msg) : false;
        if (ok) {
            settings_.hotkey = HotkeyConfig{0, 0};
            hotkeyError_ = false;
            hotkeyStatusText_ = msg.empty() ? L"已清除快捷键" : msg;
        } else {
            hotkeyError_ = true;
            hotkeyStatusText_ = msg.empty() ? L"清除快捷键失败" : msg;
        }
        RebuildRows();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::HandleHotkeyKey(WPARAM vk, UINT mods) {
    if (vk == VK_ESCAPE) {
        SetHotkeyRecording(false, true);
        hotkeyError_ = false;
        hotkeyStatusText_.clear();
        RebuildRows();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
    if (IsModifierVk(vk)) return;

    if (vk == 0 || vk == VK_PROCESSKEY || vk == VK_PACKET) {
        hotkeyError_ = true;
        hotkeyStatusText_ = L"未能识别该按键（可尝试切换英文输入法后重试）";
        RebuildRows();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    if ((vk == VK_BACK || vk == VK_DELETE) && mods == 0) {
        SetHotkeyRecording(false, false);
        HotkeyConfig empty{0, 0};
        std::wstring msg;
        const bool ok = callbacks_.onHotkeyChanged ? callbacks_.onHotkeyChanged(empty, msg) : false;
        if (ok) {
            settings_.hotkey = empty;
            hotkeyError_ = false;
            hotkeyStatusText_ = msg.empty() ? L"已清除快捷键" : msg;
        } else {
            hotkeyError_ = true;
            hotkeyStatusText_ = msg.empty() ? L"清除快捷键失败" : msg;
        }
        RebuildRows();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    HotkeyConfig candidate{mods, static_cast<UINT>(vk)};
    if (!IsValidGlobalHotkey(candidate)) {
        hotkeyError_ = true;
        hotkeyStatusText_ = L"需搭配 Ctrl/Alt/Shift/Win，或单独按 F1–F24";
        RebuildRows();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    // Unhook FIRST without restoring old hotkey; AppController::onHotkeyChanged owns restore on conflict.
    SetHotkeyRecording(false, false);
    std::wstring msg;
    bool ok = callbacks_.onHotkeyChanged ? callbacks_.onHotkeyChanged(candidate, msg) : false;
    if (ok) {
        settings_.hotkey = candidate;
        hotkeyError_ = false;
        hotkeyStatusText_ = msg.empty() ? (L"快捷键已生效：" + FormatHotkeyText(candidate)) : msg;
        if (IsSystemSensitiveHotkey(candidate)) {
            hotkeyStatusText_ += L"（提示：与系统快捷键重叠，可能影响系统原功能）";
        }
    } else {
        hotkeyError_ = true;
        hotkeyStatusText_ = msg.empty() ? L"此快捷键已被 Windows 或其他程序占用，请更换" : msg;
    }
    RebuildRows();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::HandleButtonSlotClick(ItemId id, int slot) {
    switch (id) {
        case ItemId::MaintenanceActions:
            if (slot == 1 && callbacks_.onClearCaches) {
                callbacks_.onClearCaches();
                UpdateMemoryText();
                RebuildRows();
                InvalidateRect(hwnd_, nullptr, FALSE);
            } else if (slot == 2) {
                dbl::fs::OpenInExplorer(GetDataDirectory(), false);
            } else if (slot == 3) {
                OpenResetDialog();
            }
            break;

        case ItemId::PreviewAnimation:
            if (slot == 1 && callbacks_.onPreviewAnimation) {
                callbacks_.onPreviewAnimation();
            }
            break;

        case ItemId::StorageRoot:
            if (slot == 1) {
                if (callbacks_.onModalStateChanged) callbacks_.onModalStateChanged(true);
                std::wstring picked;
                bool ok = dbl::fs::PickFolderDialog(hwnd_, L"选择收纳根目录", picked);
                if (callbacks_.onModalStateChanged) callbacks_.onModalStateChanged(false);
                if (ok && !picked.empty()) {
                    settings_.storageRoot = dbl::fs::NormalizePath(picked);
                    NotifySettingsChanged();
                    RebuildRows();
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                SetForegroundWindow(hwnd_);
            } else if (slot == 2) {
                dbl::fs::OpenInExplorer(GetEffectiveStorageRoot(settings_), false);
            }
            break;

        case ItemId::CreateOrMap:
            if (slot == 1 && callbacks_.onCreateBox) callbacks_.onCreateBox();
            else if (slot == 2 && callbacks_.onMapFolder) callbacks_.onMapFolder();
            break;

        default:
            break;
    }
}

void SettingsWindow::OpenResetDialog() {
    CloseDropdown();
    if (recordingHotkey_) SetHotkeyRecording(false);
    dialogOpen_ = true;
    dialogHoverPrimary_ = false;
    dialogHoverSecondary_ = false;
    dialogPressedBtn_ = 0;
    dialogFocusedBtn_ = 2; // Cancel is default focused button (MB_DEFBUTTON2)
    layoutDirty_ = true;
    if (callbacks_.onModalStateChanged) callbacks_.onModalStateChanged(true);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::CloseDialog() {
    if (!dialogOpen_) return;
    dialogOpen_ = false;
    dialogPressedBtn_ = 0;
    dialogFocusedBtn_ = 2;
    if (callbacks_.onModalStateChanged) callbacks_.onModalStateChanged(false);
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::ConfirmDialogPrimary() {
    CloseDialog();
    AppSettings fresh{};
    settings_.layerMode = fresh.layerMode;
    settings_.dynamicZOrder = fresh.dynamicZOrder;
    settings_.desktopDoubleClickEnabled = fresh.desktopDoubleClickEnabled;
    settings_.animEffect = fresh.animEffect;
    settings_.slideDirection = fresh.slideDirection;
    settings_.animSpeed = fresh.animSpeed;
    settings_.material = fresh.material;
    settings_.cornerStyle = fresh.cornerStyle;
    settings_.themeMode = fresh.themeMode;
    settings_.backgroundOpacity = fresh.backgroundOpacity;
    settings_.showBorder = fresh.showBorder;
    settings_.showHeaderActions = fresh.showHeaderActions;
    settings_.accentColorMode = fresh.accentColorMode;
    settings_.customAccentColor = fresh.customAccentColor;
    customHue_ = RgbToHue(settings_.customAccentColor);
    settings_.performanceMode = fresh.performanceMode;
    settings_.showImageThumbnails = fresh.showImageThumbnails;
    settings_.showFileExtensions = fresh.showFileExtensions;
    settings_.openOnSingleClick = fresh.openOnSingleClick;
    settings_.dropAction = fresh.dropAction;
    settings_.trayIconStyle = fresh.trayIconStyle;
    settings_.snapEnabled = fresh.snapEnabled;
    settings_.snapSpacing = fresh.snapSpacing;
    settings_.itemSpacing = fresh.itemSpacing;
    NotifySettingsChanged();
    ApplySelfAppearance();
    RebuildRows();
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::ActivatePrimaryOfRow(RowModel& row) {
    switch (row.kind) {
        case RowKind::Toggle:
            HandleToggleClick(row);
            break;
        case RowKind::Dropdown:
            OpenDropdownForRow(row);
            break;
        case RowKind::Buttons:
            HandleButtonSlotClick(row.id, 1);
            break;
        case RowKind::Hotkey:
            HandleHotkeySlotClick(1);
            break;
        default:
            break;
    }
}

void SettingsWindow::MaybeApplySelfAppearanceThrottled() {
    const uint64_t now = GetTickCount64();
    if (now - lastDragBackdropMs_ >= 40) {
        lastDragBackdropMs_ = now;
        ApplySelfAppearance();
    }
}

void SettingsWindow::ApplySliderValue(RowModel& row, int newValue) {
    const int val = std::clamp(newValue, row.sliderMin, row.sliderMax);
    if (val != row.sliderValue) {
        row.sliderValue = val;
        if (row.id == ItemId::ItemSpacing) {
            settings_.itemSpacing = std::clamp(val, 0, 24);
            row.valueText = std::to_wstring(settings_.itemSpacing) + L" px";
        } else {
            settings_.backgroundOpacity = static_cast<uint8_t>(std::clamp(
                static_cast<int>(val * 255.0f / 100.0f + 0.5f), 77, 255));
            wchar_t buf[16]{};
            swprintf_s(buf, L"%d%%", val);
            row.valueText = buf;
        }
        NotifySettingsChanged();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::SetSliderFromPoint(RowModel& row, float dipX) {
    const float l = row.trackRect.left;
    const float w = row.trackRect.right - row.trackRect.left;
    if (w <= 1.0f) return;
    float t = std::clamp((dipX - l) / w, 0.0f, 1.0f);
    int val = static_cast<int>(std::lround(row.sliderMin + (row.sliderMax - row.sliderMin) * t));
    ApplySliderValue(row, val);
}

// ============================================================================
// Toggle Animation & Color Conversion
// ============================================================================

void SettingsWindow::StartToggleAnim(ItemId id, bool on, const std::wstring& boxId) {
    const float target = on ? 1.0f : 0.0f;
    float current = target;
    bool found = false;
    for (auto& a : toggleAnims_) {
        if (a.id == id && a.boxId == boxId) {
            current = GetToggleVisualProgress(id, !on, boxId);
            a.from = current;
            a.to = target;
            a.startMs = GetTickCount64();
            found = true;
            break;
        }
    }
    if (!found) {
        current = on ? 0.0f : 1.0f;
        toggleAnims_.push_back(ToggleAnim{id, boxId, current, target, GetTickCount64(), 160});
    }
    EnsureAnimTimer();
}

float SettingsWindow::GetToggleVisualProgress(ItemId id, bool actualOn, const std::wstring& boxId) const {
    for (const auto& a : toggleAnims_) {
        if (a.id == id && a.boxId == boxId) {
            const double elapsed = static_cast<double>(GetTickCount64() - a.startMs);
            double t = a.durationMs > 0 ? std::clamp(elapsed / static_cast<double>(a.durationMs), 0.0, 1.0) : 1.0;
            const double e = 1.0 - std::pow(1.0 - t, 3.0);
            return a.from + static_cast<float>((a.to - a.from) * e);
        }
    }
    return actualOn ? 1.0f : 0.0f;
}

void SettingsWindow::EnsureAnimTimer() {
    if (hwnd_) SetTimer(hwnd_, kTimerAnim, 16, nullptr);
}

void SettingsWindow::StepAnimations() {
    bool anyAnim = false;
    const uint64_t now = GetTickCount64();
    toggleAnims_.erase(
        std::remove_if(toggleAnims_.begin(), toggleAnims_.end(),
            [now](const ToggleAnim& a) { return now - a.startMs >= a.durationMs; }),
        toggleAnims_.end());
    if (!toggleAnims_.empty()) anyAnim = true;
    if (pageAnimStartMs_ != 0 && (now - pageAnimStartMs_) < 180) anyAnim = true;

    if (!anyAnim) {
        if (hwnd_) KillTimer(hwnd_, kTimerAnim);
        pageAnimStartMs_ = 0;
        toggleAnims_.clear();
    }
    if (hwnd_) InvalidateRect(hwnd_, nullptr, FALSE);
}

float SettingsWindow::RgbToHue(uint32_t rgb) {
    const float r = static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f;
    const float g = static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f;
    const float b = static_cast<float>(rgb & 0xFFu) / 255.0f;
    const float mx = std::max({r, g, b});
    const float mn = std::min({r, g, b});
    const float d = mx - mn;
    if (d < 1e-6f) return 0.0f;
    float h = 0.0f;
    if (mx == r) h = 60.0f * std::fmod(((g - b) / d), 6.0f);
    else if (mx == g) h = 60.0f * (((b - r) / d) + 2.0f);
    else h = 60.0f * (((r - g) / d) + 4.0f);
    if (h < 0.0f) h += 360.0f;
    return h;
}

uint32_t SettingsWindow::HsvToRgb(float h, float s, float v) {
    h = std::fmod(h, 360.0f);
    if (h < 0.0f) h += 360.0f;
    const float c = v * s;
    const float x = c * (1.0f - std::fabs(std::fmod(h / 60.0f, 2.0f) - 1.0f));
    const float m = v - c;
    float r = 0, g = 0, b = 0;
    if (h < 60) { r = c; g = x; }
    else if (h < 120) { r = x; g = c; }
    else if (h < 180) { g = c; b = x; }
    else if (h < 240) { g = x; b = c; }
    else if (h < 300) { r = x; b = c; }
    else { r = c; b = x; }
    const int ri = std::clamp(static_cast<int>((r + m) * 255.0f + 0.5f), 0, 255);
    const int gi = std::clamp(static_cast<int>((g + m) * 255.0f + 0.5f), 0, 255);
    const int bi = std::clamp(static_cast<int>((b + m) * 255.0f + 0.5f), 0, 255);
    return (static_cast<uint32_t>(ri) << 16) | (static_cast<uint32_t>(gi) << 8) | static_cast<uint32_t>(bi);
}

// ============================================================================
// Mouse / Keyboard Input
// ============================================================================

void SettingsWindow::OnMouseMove(int px, int py) {
    if (!hwnd_) return;
    const float x = ToDip(px);
    const float y = ToDip(py);

    if (!draggingSlider_ && draggingHue_ < 0 && !draggingScrollbar_ &&
        pressedRowIndex_ < 0 && pressedCaptionBtn_ == 0 && !hamburgerPressed_) {
        TRACKMOUSEEVENT tme{};
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd_;
        TrackMouseEvent(&tme);
    }

    if (dialogOpen_) {
        bool hp = PtIn(dialogBtnPrimary_, x, y);
        bool hs = PtIn(dialogBtnSecondary_, x, y);
        if (hp != dialogHoverPrimary_ || hs != dialogHoverSecondary_) {
            dialogHoverPrimary_ = hp;
            dialogHoverSecondary_ = hs;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        SetCursor(LoadCursorW(nullptr, (hp || hs) ? IDC_HAND : IDC_ARROW));
        return;
    }

    if (dropdownOpen_) {
        int idx = -1;
        if (PtIn(dropdownPopupRect_, x, y)) {
            const float relY = y - (dropdownPopupRect_.top + 5.0f);
            if (relY >= 0.0f) {
                int cand = static_cast<int>(relY / 34.0f);
                if (cand >= 0 && cand < static_cast<int>(dropdownOptions_.size())) {
                    idx = cand;
                }
            }
        }
        if (idx != dropdownHoverIndex_) {
            dropdownHoverIndex_ = idx;
            if (idx >= 0) dropdownHighlight_ = idx;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        SetCursor(LoadCursorW(nullptr, idx >= 0 ? IDC_HAND : IDC_ARROW));
        return;
    }

    bool dirty = false;

    if (draggingScrollbar_) {
        const float trackTop = scrollbarTrackRect_.top;
        const float trackH = scrollbarTrackRect_.bottom - scrollbarTrackRect_.top;
        const float thumbH = scrollbarThumbRect_.bottom - scrollbarThumbRect_.top;
        const float avail = std::max(1.0f, trackH - thumbH);
        const float newTop = std::clamp(y - scrollbarDragOffset_ - trackTop, 0.0f, avail);
        float newScroll = maxScroll_ * (newTop / avail);
        if (std::fabs(newScroll - scrollOffset_) > 0.2f) {
            scrollOffset_ = newScroll;
            layoutDirty_ = true;
            dirty = true;
        }
        UpdateCursorForPoint(px, py);
        if (dirty) InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    if (draggingSlider_) {
        for (auto& r : rows_) {
            if (r.id == draggingSliderId_) {
                const int prevVal = r.sliderValue;
                SetSliderFromPoint(r, x);
                if (r.id == ItemId::Opacity && r.sliderValue != prevVal) {
                    MaybeApplySelfAppearanceThrottled();
                }
                break;
            }
        }
        return;
    }

    if (draggingHue_ >= 0) {
        for (auto& r : rows_) {
            if (r.kind == RowKind::Swatches) {
                const float l = r.trackRect.left;
                const float w = r.trackRect.right - r.trackRect.left;
                const float t = w > 1.0f ? std::clamp((x - l) / w, 0.0f, 1.0f) : 0.0f;
                customHue_ = t * 360.0f;
                settings_.customAccentColor = HsvToRgb(customHue_, 0.78f, 0.92f);
                settings_.accentColorMode = AccentColorMode::Custom;
                NotifySettingsChanged();
                MaybeApplySelfAppearanceThrottled();
                for (auto& rr : rows_) {
                    if (rr.id == ItemId::AccentColorMode) {
                        rr.desc = L"当前自定义色 " + FormatHexColor(settings_.customAccentColor);
                    }
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
                break;
            }
        }
        return;
    }

    int newNav = -1;
    bool newHam = false;
    int newCap = 0;
    int newRow = -1, newSlot = 0, newSub = -1;
    bool newSb = false;

    EnsureLayout();
    RECT clientRc{};
    GetClientRect(hwnd_, &clientRc);
    const float clientH = ToDip(clientRc.bottom - clientRc.top);

    if (y >= 0.0f && y < kTitleBarH) {
        const float cw = ToDip(clientRc.right - clientRc.left);
        for (int b = 1; b <= 3; ++b) {
            if (PtIn(CaptionButtonRect(b, cw), x, y)) { newCap = b; break; }
        }
    } else if (x >= 0.0f && x < (navExpanded_ ? kExpandedNavW : kCompactNavW)) {
        if (PtIn(HamburgerRect(), x, y)) {
            newHam = true;
        }
        for (int i = 0; i < static_cast<int>(NavPage::Count); ++i) {
            if (PtIn(NavItemRect(i), x, y)) {
                newNav = i;
                break;
            }
        }
    } else if (y >= kContentTopInset) {
        if (hasScrollbar_ && PtIn(scrollbarTrackRect_, x, y)) {
            newSb = true;
        } else {
            for (size_t i = 0; i < rows_.size(); ++i) {
                const RowModel& r = rows_[i];
                if (r.cardRect.bottom < kContentTopInset || r.cardRect.top > clientH) continue;
                if (!PtIn(r.cardRect, x, y)) continue;
                newRow = static_cast<int>(i);
                if (r.kind == RowKind::SectionHeader || r.kind == RowKind::Metric) {
                    newSlot = 0;
                } else if (r.kind == RowKind::Toggle) {
                    newSlot = 1;
                } else if (r.kind == RowKind::Slider) {
                    if (PtIn(r.ctrl1Rect, x, y)) newSlot = 4;
                } else if (r.kind == RowKind::Swatches) {
                    newSlot = 5;
                    for (int s = 0; s < 6; ++s) {
                        if (PtIn(r.swatchRects[s], x, y)) {
                            newSub = s;
                            break;
                        }
                    }
                } else {
                    if (PtIn(r.ctrl1Rect, x, y)) newSlot = 1;
                    else if (PtIn(r.ctrl2Rect, x, y)) newSlot = 2;
                    else if (PtIn(r.ctrl3Rect, x, y)) newSlot = 3;
                }
                break;
            }
        }
    }

    if (newNav != hoveredNav_ || newHam != hamburgerHovered_ || newCap != hoveredCaptionBtn_ ||
        newRow != hoveredRowIndex_ || newSlot != hoveredSlot_ || newSub != hoveredSubIndex_ ||
        newSb != scrollbarHovered_) {
        hoveredNav_ = newNav;
        hamburgerHovered_ = newHam;
        hoveredCaptionBtn_ = newCap;
        hoveredRowIndex_ = newRow;
        hoveredSlot_ = newSlot;
        hoveredSubIndex_ = newSub;
        scrollbarHovered_ = newSb;
        dirty = true;
    }

    UpdateCursorForPoint(px, py);
    if (dirty) InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::OnMouseLeave() {
    bool keepCaption = false;
    bool keepContent = false;
    if (hwnd_) {
        POINT pt{};
        RECT wr{};
        if (GetCursorPos(&pt) && GetWindowRect(hwnd_, &wr) && PtInRect(&wr, pt)) {
            POINT cp = pt;
            ScreenToClient(hwnd_, &cp);
            RECT cr{};
            GetClientRect(hwnd_, &cr);
            if (cp.x >= 0 && cp.y >= 0 && cp.x < cr.right && cp.y < cr.bottom) {
                const float dipX = ToDip(cp.x);
                const float dipY = ToDip(cp.y);
                const float cw = ToDip(cr.right - cr.left);
                if (dipY < kTitleBarH && dipX >= cw - 3.0f * kCaptionBtnW) {
                    keepCaption = true;
                } else if (dipY >= kTitleBarH) {
                    keepContent = true;
                }
            }
        }
    }

    bool dirty = false;
    if (!keepCaption && hoveredCaptionBtn_ != 0) {
        hoveredCaptionBtn_ = 0;
        dirty = true;
    }
    if (!keepContent) {
        if (hoveredNav_ != -1 || hamburgerHovered_ || hoveredRowIndex_ != -1 ||
            hoveredSlot_ != 0 || hoveredSubIndex_ != -1 || scrollbarHovered_) {
            hoveredNav_ = -1;
            hamburgerHovered_ = false;
            hoveredRowIndex_ = -1;
            hoveredSlot_ = 0;
            hoveredSubIndex_ = -1;
            scrollbarHovered_ = false;
            dirty = true;
        }
    }
    if (dirty && hwnd_) {
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::UpdateCursorForPoint(int px, int py) {
    if (!hwnd_) return;
    HCURSOR cur = LoadCursorW(nullptr, IDC_ARROW);
    const float x = ToDip(px);
    const float y = ToDip(py);

    if (!dialogOpen_ && !dropdownOpen_) {
        if (x >= (navExpanded_ ? kExpandedNavW : kCompactNavW) && y >= kContentTopInset) {
            for (const auto& r : rows_) {
                if (!PtIn(r.cardRect, x, y)) continue;
                bool clickable = r.enabled && (r.kind == RowKind::Toggle || r.kind == RowKind::Dropdown ||
                                 r.kind == RowKind::Slider || r.kind == RowKind::Buttons ||
                                 r.kind == RowKind::Hotkey || r.kind == RowKind::Swatches);
                if (clickable) cur = LoadCursorW(nullptr, IDC_HAND);
                break;
            }
        }
    }
    SetCursor(cur);
}

void SettingsWindow::OnLButtonDown(int px, int py, WPARAM /*keys*/) {
    if (!hwnd_) return;
    const float x = ToDip(px);
    const float y = ToDip(py);
    EnsureLayout();

    if (dialogOpen_) {
        dialogPressedBtn_ = 0;
        if (PtIn(dialogBtnPrimary_, x, y)) dialogPressedBtn_ = 1;
        else if (PtIn(dialogBtnSecondary_, x, y)) dialogPressedBtn_ = 2;
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    if (dropdownOpen_) {
        if (PtIn(dropdownPopupRect_, x, y)) {
            const float relY = y - (dropdownPopupRect_.top + 5.0f);
            if (relY >= 0.0f) {
                int idx = static_cast<int>(relY / 34.0f);
                if (idx >= 0 && idx < static_cast<int>(dropdownOptions_.size())) {
                    CommitDropdownSelection(idx);
                    return;
                }
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        const bool onAnchor = PtIn(dropdownAnchor_, x, y);
        CloseDropdown();
        // Allow clicking titlebar / caption buttons (e.g. Close) on the very first click.
        if (onAnchor || y >= kTitleBarH) {
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
    }

    if (recordingHotkey_) {
        bool onHotkeyControls = false;
        if (y >= kContentTopInset) {
            for (const auto& r : rows_) {
                if (r.id == ItemId::Hotkey && r.cardRect.bottom >= kContentTopInset) {
                    if (PtIn(r.ctrl1Rect, x, y) || PtIn(r.ctrl2Rect, x, y)) {
                        onHotkeyControls = true;
                    }
                    break;
                }
            }
        }
        if (!onHotkeyControls) {
            SetHotkeyRecording(false, true);
            RebuildRows();
            EnsureLayout();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    if (y < kTitleBarH) {
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        const float cw = ToDip(rc.right - rc.left);
        for (int b = 1; b <= 3; ++b) {
            if (PtIn(CaptionButtonRect(b, cw), x, y)) {
                pressedCaptionBtn_ = b;
                SetCapture(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return;
            }
        }
        return;
    }

    const float navW = navExpanded_ ? kExpandedNavW : kCompactNavW;
    if (x < navW) {
        if (PtIn(HamburgerRect(), x, y)) {
            hamburgerPressed_ = true;
            SetCapture(hwnd_);
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        for (int i = 0; i < static_cast<int>(NavPage::Count); ++i) {
            if (PtIn(NavItemRect(i), x, y)) {
                pressedNav_ = i;
                SetCapture(hwnd_);
                InvalidateRect(hwnd_, nullptr, FALSE);
                return;
            }
        }
        return;
    }

    if (y < kContentTopInset) return;

    if (hasScrollbar_ && PtIn(scrollbarTrackRect_, x, y)) {
        if (PtIn(scrollbarThumbRect_, x, y)) {
            draggingScrollbar_ = true;
            scrollbarDragOffset_ = y - scrollbarThumbRect_.top;
            SetCapture(hwnd_);
        } else {
            RECT rc{};
            GetClientRect(hwnd_, &rc);
            const float viewportH = std::max(80.0f, ToDip(rc.bottom - rc.top) - kContentTopInset - 8.0f);
            const float pageStep = viewportH * 0.85f;
            float target = scrollOffset_ + (y < scrollbarThumbRect_.top ? -pageStep : pageStep);
            scrollOffset_ = std::clamp(target, 0.0f, maxScroll_);
            layoutDirty_ = true;
            EnsureLayout();
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    for (size_t i = 0; i < rows_.size(); ++i) {
        RowModel& r = rows_[i];
        if (r.cardRect.bottom < kContentTopInset) continue;
        if (!PtIn(r.cardRect, x, y)) continue;
        if (!r.enabled) return;

        focusedRowIndex_ = static_cast<int>(i);

        if (r.kind == RowKind::Slider) {
            if (PtIn(r.ctrl1Rect, x, y)) {
                draggingSlider_ = true;
                draggingSliderId_ = r.id;
                SetCapture(hwnd_);
                SetSliderFromPoint(r, x);
            }
            return;
        }

        if (r.kind == RowKind::Swatches) {
            for (int s = 0; s < 6; ++s) {
                if (PtIn(r.swatchRects[s], x, y)) {
                    pressedRowIndex_ = static_cast<int>(i);
                    pressedSwatchIndex_ = s;
                    SetCapture(hwnd_);
                    InvalidateRect(hwnd_, nullptr, FALSE);
                    return;
                }
            }
            if (x >= r.trackRect.left - 6.0f && x <= r.trackRect.right + 6.0f && PtIn(r.ctrl1Rect, x, y)) {
                draggingHue_ = static_cast<int>(i);
                SetCapture(hwnd_);
                const float l = r.trackRect.left;
                const float w = r.trackRect.right - r.trackRect.left;
                const float t = w > 1.0f ? std::clamp((x - l) / w, 0.0f, 1.0f) : 0.0f;
                customHue_ = t * 360.0f;
                settings_.customAccentColor = HsvToRgb(customHue_, 0.78f, 0.92f);
                settings_.accentColorMode = AccentColorMode::Custom;
                NotifySettingsChanged();
                for (auto& rr : rows_) {
                    if (rr.id == ItemId::AccentColorMode) {
                        rr.desc = L"当前自定义色 " + FormatHexColor(settings_.customAccentColor);
                    }
                }
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return;
        }

        pressedRowIndex_ = static_cast<int>(i);
        pressedSwatchIndex_ = -2;
        pressedSlot_ = 0;
        if (r.kind == RowKind::Toggle) {
            pressedSlot_ = 1;
        } else if (r.kind == RowKind::Dropdown) {
            pressedSlot_ = PtIn(r.ctrl1Rect, x, y) ? 1 : 0;
        } else if (r.kind == RowKind::Buttons || r.kind == RowKind::Hotkey) {
            if (PtIn(r.ctrl1Rect, x, y)) pressedSlot_ = 1;
            else if (PtIn(r.ctrl2Rect, x, y)) pressedSlot_ = 2;
            else if (PtIn(r.ctrl3Rect, x, y)) pressedSlot_ = 3;
            else {
                pressedRowIndex_ = -1;
                return;
            }
        } else {
            pressedRowIndex_ = -1;
            return;
        }
        SetCapture(hwnd_);
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }
}

void SettingsWindow::OnLButtonUp(int px, int py) {
    if (!hwnd_) return;
    const float x = ToDip(px);
    const float y = ToDip(py);

    if (draggingSlider_ || draggingHue_ >= 0 || draggingScrollbar_) {
        const bool changed = draggingSlider_ || draggingHue_ >= 0;
        draggingSlider_ = false;
        draggingSliderId_ = ItemId::None;
        draggingHue_ = -1;
        lastDragBackdropMs_ = 0;
        draggingScrollbar_ = false;
        if (GetCapture() == hwnd_) ReleaseCapture();
        if (changed) {
            NotifySettingsChanged();
            ApplySelfAppearance();
            UpdateMemoryText();
            RebuildRows();
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    if (dialogOpen_) {
        const int pressed = dialogPressedBtn_;
        dialogPressedBtn_ = 0;
        if (GetCapture() == hwnd_) ReleaseCapture();
        if (pressed == 1 && PtIn(dialogBtnPrimary_, x, y)) {
            ConfirmDialogPrimary();
        } else if (pressed == 2 && PtIn(dialogBtnSecondary_, x, y)) {
            CloseDialog();
        } else if (!PtIn(dialogRect_, x, y) && pressed == 0) {
            CloseDialog();
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    if (pressedCaptionBtn_ != 0) {
        const int btn = pressedCaptionBtn_;
        pressedCaptionBtn_ = 0;
        if (GetCapture() == hwnd_) ReleaseCapture();
        RECT rc{};
        GetClientRect(hwnd_, &rc);
        const float cw = ToDip(rc.right - rc.left);
        if (PtIn(CaptionButtonRect(btn, cw), x, y) && y >= 0.0f && y < kTitleBarH) {
            if (btn == 1) ShowWindow(hwnd_, SW_MINIMIZE);
            else if (btn == 2) ShowWindow(hwnd_, IsZoomed(hwnd_) ? SW_RESTORE : SW_MAXIMIZE);
            else if (btn == 3) { Close(); return; }
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    if (hamburgerPressed_) {
        hamburgerPressed_ = false;
        if (GetCapture() == hwnd_) ReleaseCapture();
        if (PtIn(HamburgerRect(), x, y)) {
            navExpanded_ = !navExpanded_;
            layoutDirty_ = true;
            CloseDropdown();
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    if (pressedNav_ >= 0) {
        const int idx = pressedNav_;
        pressedNav_ = -1;
        if (GetCapture() == hwnd_) ReleaseCapture();
        if (PtIn(NavItemRect(idx), x, y) && static_cast<NavPage>(idx) != page_) {
            if (recordingHotkey_) SetHotkeyRecording(false);
            page_ = static_cast<NavPage>(idx);
            pageAnimStartMs_ = GetTickCount64();
            EnsureAnimTimer();
            RebuildRows(true);
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return;
    }

    if (pressedRowIndex_ >= 0) {
        const int ri = pressedRowIndex_;
        const int slot = pressedSlot_;
        const int swIdx = pressedSwatchIndex_;
        pressedRowIndex_ = -1;
        pressedSlot_ = 0;
        pressedSwatchIndex_ = -2;
        if (GetCapture() == hwnd_) ReleaseCapture();

        if (ri >= 0 && ri < static_cast<int>(rows_.size())) {
            RowModel copy = rows_[static_cast<size_t>(ri)];
            if (PtIn(copy.cardRect, x, y)) {
                if (swIdx >= 0 && copy.kind == RowKind::Swatches) {
                    if (PtIn(copy.swatchRects[swIdx], x, y)) {
                        settings_.customAccentColor = kPresetAccents[swIdx];
                        customHue_ = RgbToHue(settings_.customAccentColor);
                        settings_.accentColorMode = AccentColorMode::Custom;
                        NotifySettingsChanged();
                        RebuildRows();
                    }
                } else if (copy.kind == RowKind::Toggle) {
                    HandleToggleClick(copy);
                    return;
                } else if (copy.kind == RowKind::Dropdown) {
                    if (slot == 1 || slot == 0) OpenDropdownForRow(copy);
                } else if (copy.kind == RowKind::Buttons) {
                    if (slot >= 1 && slot <= 3) HandleButtonSlotClick(copy.id, slot);
                } else if (copy.kind == RowKind::Hotkey) {
                    if (slot == 1 || slot == 2) HandleHotkeySlotClick(slot);
                }
            }
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::OnMouseWheel(int delta, int px, int py) {
    if (!hwnd_ || dialogOpen_) return;
    if (dropdownOpen_) {
        CloseDropdown();
    }
    const float x = ToDip(px);
    const float y = ToDip(py);

    EnsureLayout();
    if (x < (navExpanded_ ? kExpandedNavW : kCompactNavW)) return;
    if (y < kContentTopInset) return;
    if (maxScroll_ <= 0.0f) return;

    const float lines = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
    const float newScroll = std::clamp(scrollOffset_ - lines * 48.0f, 0.0f, maxScroll_);
    if (std::fabs(newScroll - scrollOffset_) > 0.5f) {
        scrollOffset_ = newScroll;
        layoutDirty_ = true;
        CloseDropdown();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void SettingsWindow::OnKeyDown(WPARAM vk, bool /*sysKey*/, UINT mods) {
    if (dialogOpen_) {
        if (vk == VK_ESCAPE) {
            CloseDialog();
        } else if (vk == VK_TAB || vk == VK_LEFT || vk == VK_RIGHT) {
            dialogFocusedBtn_ = (dialogFocusedBtn_ == 2) ? 1 : 2;
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else if (vk == VK_RETURN || vk == VK_SPACE) {
            if (dialogFocusedBtn_ == 1) ConfirmDialogPrimary();
            else CloseDialog();
        }
        return;
    }

    if (recordingHotkey_) {
        HandleHotkeyKey(vk, mods);
        return;
    }

    if (dropdownOpen_) {
        const int n = static_cast<int>(dropdownOptions_.size());
        if (vk == VK_ESCAPE) {
            CloseDropdown();
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else if (vk == VK_UP && n > 0) {
            dropdownHighlight_ = (dropdownHighlight_ - 1 + n) % n;
            dropdownHoverIndex_ = dropdownHighlight_;
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else if (vk == VK_DOWN && n > 0) {
            dropdownHighlight_ = (dropdownHighlight_ + 1) % n;
            dropdownHoverIndex_ = dropdownHighlight_;
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else if (vk == VK_RETURN || vk == VK_SPACE) {
            CommitDropdownSelection(dropdownHighlight_);
        } else if (vk == VK_TAB) {
            CloseDropdown();
        }
        return;
    }

    if ((vk == VK_LEFT || vk == VK_RIGHT) &&
        focusedRowIndex_ >= 0 && focusedRowIndex_ < static_cast<int>(rows_.size())) {
        RowModel& row = rows_[static_cast<size_t>(focusedRowIndex_)];
        if (row.kind == RowKind::Slider && row.enabled) {
            const int step = (mods & MOD_SHIFT) ? 5 : 1;
            const int delta = (vk == VK_RIGHT) ? step : -step;
            const ItemId id = row.id;
            const int prevVal = row.sliderValue;
            ApplySliderValue(row, row.sliderValue + delta);
            if (row.sliderValue != prevVal) {
                if (id == ItemId::Opacity) {
                    ApplySelfAppearance();
                }
                RebuildRows();
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return;
        }
        if (row.kind == RowKind::Swatches && row.enabled) {
            if (mods & MOD_SHIFT) {
                const float deltaHue = (vk == VK_RIGHT) ? 5.0f : -5.0f;
                customHue_ = std::clamp(customHue_ + deltaHue, 0.0f, 360.0f);
                settings_.customAccentColor = HsvToRgb(customHue_, 0.78f, 0.92f);
            } else {
                int curIdx = -1;
                for (int s = 0; s < 6; ++s) {
                    if ((settings_.customAccentColor & 0xFFFFFFu) == kPresetAccents[s]) {
                        curIdx = s;
                        break;
                    }
                }
                int nextIdx = 0;
                if (curIdx < 0) nextIdx = (vk == VK_RIGHT) ? 0 : 5;
                else nextIdx = (curIdx + ((vk == VK_RIGHT) ? 1 : -1) + 6) % 6;
                settings_.customAccentColor = kPresetAccents[nextIdx];
                customHue_ = RgbToHue(settings_.customAccentColor);
            }
            settings_.accentColorMode = AccentColorMode::Custom;
            NotifySettingsChanged();
            ApplySelfAppearance();
            RebuildRows();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
    }

    if (vk == VK_TAB) {
        FocusAdjacentRow((GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1);
        return;
    }
    if (vk == VK_RETURN || vk == VK_SPACE) {
        ActivateFocusedRow();
        return;
    }

    if (vk == VK_DOWN || vk == VK_UP || vk == VK_NEXT || vk == VK_PRIOR) {
        EnsureLayout();
        if (maxScroll_ > 0.0f) {
            const float step = (vk == VK_NEXT) ? 240.0f : (vk == VK_PRIOR) ? -240.0f : (vk == VK_DOWN ? 48.0f : -48.0f);
            scrollOffset_ = std::clamp(scrollOffset_ + step, 0.0f, maxScroll_);
            layoutDirty_ = true;
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }
}

void SettingsWindow::FocusAdjacentRow(int delta) {
    EnsureLayout();
    std::vector<int> focusable;
    for (size_t i = 0; i < rows_.size(); ++i) {
        const auto k = rows_[i].kind;
        if (rows_[i].enabled && (k == RowKind::Toggle || k == RowKind::Dropdown ||
            k == RowKind::Buttons || k == RowKind::Hotkey || k == RowKind::Slider ||
            k == RowKind::Swatches)) {
            focusable.push_back(static_cast<int>(i));
        }
    }
    if (focusable.empty()) return;

    int pos = -1;
    for (size_t i = 0; i < focusable.size(); ++i) {
        if (focusable[i] == focusedRowIndex_) { pos = static_cast<int>(i); break; }
    }
    if (pos < 0) pos = (delta > 0) ? 0 : static_cast<int>(focusable.size()) - 1;
    else pos = (pos + delta + static_cast<int>(focusable.size())) % static_cast<int>(focusable.size());

    focusedRowIndex_ = focusable[static_cast<size_t>(pos)];
    const auto& rect = rows_[static_cast<size_t>(focusedRowIndex_)].cardRect;
    float minY = kContentTopInset;
    RECT rc{};
    GetClientRect(hwnd_, &rc);
    float maxY = ToDip(rc.bottom - rc.top) - 12.0f;
    float adjust = 0.0f;
    if (rect.top < minY) adjust = rect.top - minY;
    else if (rect.bottom > maxY) adjust = rect.bottom - maxY;
    if (adjust != 0.0f) {
        scrollOffset_ = std::clamp(scrollOffset_ + adjust, 0.0f, maxScroll_);
        layoutDirty_ = true;
    }
    InvalidateRect(hwnd_, nullptr, FALSE);
}

void SettingsWindow::ActivateFocusedRow() {
    EnsureLayout();
    if (focusedRowIndex_ < 0 || focusedRowIndex_ >= static_cast<int>(rows_.size())) return;
    RowModel copy = rows_[static_cast<size_t>(focusedRowIndex_)];
    ActivatePrimaryOfRow(copy);
    InvalidateRect(hwnd_, nullptr, FALSE);
}

} // namespace dbl::ui
