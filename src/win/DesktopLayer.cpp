#include "win/DesktopLayer.h"

#include <algorithm>
#include <cwchar>

namespace dbl::win {

namespace {

BOOL CALLBACK FindTopLevelWorkerWDefViewProc(HWND topHwnd, LPARAM lParam) {
    wchar_t className[64]{};
    if (GetClassNameW(topHwnd, className, static_cast<int>(sizeof(className) / sizeof(className[0]))) > 0 &&
        std::wcscmp(className, L"WorkerW") == 0) {
        if (HWND defView = FindWindowExW(topHwnd, nullptr, L"SHELLDLL_DefView", nullptr)) {
            *reinterpret_cast<HWND*>(lParam) = defView;
            return FALSE;
        }
    }
    return TRUE;
}

bool IsWindowAboveHost(HWND hwnd, HWND host) {
    // Walk toward the front of the Z-order starting from host.
    // If we encounter hwnd before null, hwnd is already strictly above host.
    for (HWND cur = GetWindow(host, GW_HWNDPREV); cur != nullptr; cur = GetWindow(cur, GW_HWNDPREV)) {
        if (cur == hwnd) {
            return true;
        }
    }
    return false;
}

void PlaceAboveDesktopHost(HWND hwnd, HWND host) {
    if (!hwnd || !host) {
        return;
    }
    if (IsWindowAboveHost(hwnd, host)) {
        EnsureWindowBelowTaskbar(hwnd);
        return;
    }
    HWND insertAfter = GetWindow(host, GW_HWNDPREV);
    if (!insertAfter || IsWindowAboveTaskbar(insertAfter)) {
        HWND anchor = FindLowestTaskbarAnchor();
        insertAfter = (anchor && anchor != hwnd) ? anchor : HWND_TOPMOST;
    }
    if (insertAfter == hwnd) {
        return;
    }
    SetWindowPos(hwnd, insertAfter, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void DropToNormalDesktopBottom(HWND hwnd, bool forceBottom) {
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const bool isTopMost = (exStyle & WS_EX_TOPMOST) != 0;
    if (!forceBottom && !isTopMost) {
        return;
    }
    if (isTopMost) {
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    SetWindowPos(hwnd, HWND_BOTTOM, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

} // namespace

HWND FindDesktopDefView() {
    if (HWND progman = FindWindowW(L"Progman", nullptr)) {
        // 1. Classic Progman direct child.
        if (HWND defView = FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr)) {
            return defView;
        }
        // 2. Win11 24H2+: WorkerW child inside Progman.
        HWND worker = nullptr;
        while ((worker = FindWindowExW(progman, worker, L"WorkerW", nullptr)) != nullptr) {
            if (HWND defView = FindWindowExW(worker, nullptr, L"SHELLDLL_DefView", nullptr)) {
                return defView;
            }
        }
    }

    // 3. Fallback: top-level WorkerW windows containing SHELLDLL_DefView.
    HWND found = nullptr;
    EnumWindows(FindTopLevelWorkerWDefViewProc, reinterpret_cast<LPARAM>(&found));
    return found;
}

bool IsDesktopHostTopMost(HWND defView) {
    if (!defView || !IsWindow(defView)) {
        return false;
    }
    HWND host = GetAncestor(defView, GA_ROOT);
    if (!host) {
        return false;
    }
    return (GetWindowLongPtrW(host, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

bool IsWindowTopMost(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }
    return (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
}

bool IsTaskbarOrTrayClass(const wchar_t* className) {
    if (!className || className[0] == L'\0') {
        return false;
    }
    return _wcsicmp(className, L"Shell_TrayWnd") == 0 ||
           _wcsicmp(className, L"Shell_SecondaryTrayWnd") == 0 ||
           _wcsicmp(className, L"NotifyIconOverflowWindow") == 0 ||
           _wcsicmp(className, L"TopLevelWindowForOverflowXamlIsland") == 0;
}

HWND FindLowestTaskbarAnchor() {
    HWND lastTaskbar = nullptr;
    for (HWND cur = GetTopWindow(nullptr); cur != nullptr; cur = GetWindow(cur, GW_HWNDNEXT)) {
        if ((GetWindowLongPtrW(cur, GWL_EXSTYLE) & WS_EX_TOPMOST) == 0) {
            // Topmost windows are strictly grouped at the front of the Z-order chain.
            break;
        }
        if (!IsWindowVisible(cur)) {
            continue;
        }
        wchar_t className[96]{};
        if (GetClassNameW(cur, className, static_cast<int>(sizeof(className) / sizeof(className[0]))) > 0 &&
            IsTaskbarOrTrayClass(className)) {
            lastTaskbar = cur;
        }
    }
    return lastTaskbar;
}

bool IsWindowAboveTaskbar(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowTopMost(hwnd)) {
        return false;
    }
    HWND anchor = FindLowestTaskbarAnchor();
    if (!anchor || anchor == hwnd) {
        return false;
    }
    for (HWND cur = GetWindow(anchor, GW_HWNDPREV); cur != nullptr; cur = GetWindow(cur, GW_HWNDPREV)) {
        if (cur == hwnd) {
            return true;
        }
    }
    return false;
}

void EnsureWindowBelowTaskbar(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd) || !IsWindowTopMost(hwnd)) {
        return;
    }
    HWND anchor = FindLowestTaskbarAnchor();
    if (!anchor || anchor == hwnd) {
        return;
    }
    bool above = false;
    for (HWND cur = GetWindow(anchor, GW_HWNDPREV); cur != nullptr; cur = GetWindow(cur, GW_HWNDPREV)) {
        if (cur == hwnd) {
            above = true;
            break;
        }
    }
    if (above) {
        SetWindowPos(hwnd, anchor, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void AttachToDesktopLayer(HWND hwnd, bool forceBottom) {
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }

    HWND defView = FindDesktopDefView();
    const LONG_PTR prevOwner = GetWindowLongPtrW(hwnd, GWLP_HWNDPARENT);
    const LONG_PTR desiredOwner = reinterpret_cast<LONG_PTR>(defView);
    const bool ownerChanged = (defView != nullptr && prevOwner != desiredOwner);

    if (ownerChanged) {
        SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, desiredOwner);
    }

    if (defView && IsDesktopHostTopMost(defView)) {
        if (HWND host = GetAncestor(defView, GA_ROOT)) {
            PlaceAboveDesktopHost(hwnd, host);
        }
    } else {
        DropToNormalDesktopBottom(hwnd, ownerChanged || forceBottom);
    }
}

void DetachAndRaise(HWND hwnd, bool topmost) {
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }

    if (GetWindowLongPtrW(hwnd, GWLP_HWNDPARENT) != 0) {
        SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, 0);
    }

    const bool isTopMost = (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    if (topmost) {
        // Place raised boxes immediately below the lowest taskbar/tray window so both
        // always-visible and auto-hidden taskbars always reveal and render on top.
        HWND anchor = FindLowestTaskbarAnchor();
        if (anchor && anchor != hwnd) {
            if (!SetWindowPos(hwnd, anchor, 0, 0, 0, 0,
                              SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE)) {
                if (isTopMost) {
                    SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                }
                SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            }
        } else {
            SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    } else {
        if (isTopMost) {
            SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
        SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

void RaiseWindowGroup(const std::vector<HWND>& hwnds,
                      HWND primary,
                      bool topmost,
                      bool activatePrimary) {
    std::vector<HWND> ordered;
    ordered.reserve(hwnds.size());

    if (primary && IsWindow(primary)) {
        ordered.push_back(primary);
    }
    for (HWND h : hwnds) {
        if (!h || !IsWindow(h) || h == primary) {
            continue;
        }
        ordered.push_back(h);
    }
    if (ordered.empty()) {
        return;
    }

    // Clear owner links first so no sibling stays pinned to SHELLDLL_DefView.
    for (HWND h : ordered) {
        if (GetWindowLongPtrW(h, GWLP_HWNDPARENT) != 0) {
            SetWindowLongPtrW(h, GWLP_HWNDPARENT, 0);
        }
    }

    HWND first = ordered[0];
    if (topmost) {
        HWND anchor = FindLowestTaskbarAnchor();
        if (anchor && anchor != first) {
            if (!SetWindowPos(first, anchor, 0, 0, 0, 0,
                              SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER)) {
                if (IsWindowTopMost(first)) {
                    SetWindowPos(first, HWND_NOTOPMOST, 0, 0, 0, 0,
                                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
                }
                SetWindowPos(first, HWND_TOP, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            }
        } else {
            SetWindowPos(first, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
        if (activatePrimary && IsWindowVisible(first)) {
            SetForegroundWindow(first);
            EnsureWindowBelowTaskbar(first);
        }
    } else {
        for (HWND h : ordered) {
            if (IsWindowTopMost(h)) {
                SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            }
        }
        SetWindowPos(first, HWND_TOP, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        if (activatePrimary && IsWindowVisible(first)) {
            SetForegroundWindow(first);
        }
    }

    // Always chain siblings strictly after SetForegroundWindow so elevating the primary window
    // can never leave sibling boxes behind another application window.
    HWND prev = first;
    for (size_t i = 1; i < ordered.size(); ++i) {
        HWND sibling = ordered[i];
        SetWindowPos(sibling, prev, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        if (topmost) {
            EnsureWindowBelowTaskbar(sibling);
        }
        prev = sibling;
    }
}

void PlaceWindowGroupBelow(const std::vector<HWND>& hwnds, HWND anchorHwnd) {
    if (!anchorHwnd || !IsWindow(anchorHwnd) || hwnds.empty()) {
        return;
    }

    HWND prev = anchorHwnd;
    for (HWND h : hwnds) {
        if (!h || !IsWindow(h) || h == anchorHwnd) {
            continue;
        }
        if (GetWindowLongPtrW(h, GWLP_HWNDPARENT) != 0) {
            SetWindowLongPtrW(h, GWLP_HWNDPARENT, 0);
        }
        if (IsWindowTopMost(h) && !IsWindowTopMost(anchorHwnd)) {
            SetWindowPos(h, HWND_NOTOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
        SetWindowPos(h, prev, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        prev = h;
    }
}

bool AreWindowsBelowAnchor(const std::vector<HWND>& hwnds, HWND anchorHwnd) {
    if (!anchorHwnd || !IsWindow(anchorHwnd)) {
        return false;
    }
    int anchorRank = -1;
    int rank = 0;
    for (HWND cur = GetTopWindow(nullptr); cur != nullptr; cur = GetWindow(cur, GW_HWNDNEXT)) {
        if (cur == anchorHwnd) {
            anchorRank = rank;
            break;
        }
        ++rank;
    }
    if (anchorRank < 0) {
        return false;
    }
    for (HWND h : hwnds) {
        if (!h || !IsWindow(h) || !IsWindowVisible(h) || h == anchorHwnd) {
            continue;
        }
        int r = 0;
        for (HWND cur = GetTopWindow(nullptr); cur != nullptr; cur = GetWindow(cur, GW_HWNDNEXT)) {
            if (cur == h) {
                if (r <= anchorRank) {
                    return false;
                }
                break;
            }
            ++r;
        }
    }
    return true;
}

void SyncShowDesktopZOrder(const std::vector<HWND>& restingWindows) {
    if (restingWindows.empty()) {
        return;
    }

    HWND defView = FindDesktopDefView();
    if (!defView) {
        return;
    }

    HWND host = GetAncestor(defView, GA_ROOT);
    if (!host) {
        return;
    }

    const bool hostTopMost = IsDesktopHostTopMost(defView);
    const LONG_PTR desiredOwner = reinterpret_cast<LONG_PTR>(defView);

    for (HWND hwnd : restingWindows) {
        if (!hwnd || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) {
            continue;
        }
        const bool ownerChanged = (GetWindowLongPtrW(hwnd, GWLP_HWNDPARENT) != desiredOwner);
        if (ownerChanged) {
            SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, desiredOwner);
        }
        if (hostTopMost) {
            PlaceAboveDesktopHost(hwnd, host);
        } else {
            DropToNormalDesktopBottom(hwnd, ownerChanged);
        }
    }
}

bool AreWindowsSplitByOtherWindow(const std::vector<HWND>& windows) {
    if (windows.size() < 2) {
        return false;
    }

    auto isInGroup = [&windows](HWND h) -> bool {
        for (HWND w : windows) {
            if (w == h) return true;
        }
        return false;
    };

    size_t seenCount = 0;
    size_t totalVisible = 0;
    for (HWND w : windows) {
        if (w && IsWindow(w) && IsWindowVisible(w)) {
            ++totalVisible;
        }
    }
    if (totalVisible < 2) {
        return false;
    }

    bool seenOtherBetween = false;
    for (HWND cur = GetTopWindow(nullptr); cur != nullptr; cur = GetWindow(cur, GW_HWNDNEXT)) {
        if (!IsWindowVisible(cur)) {
            continue;
        }
        if (isInGroup(cur)) {
            if (seenCount > 0 && seenOtherBetween) {
                return true;
            }
            ++seenCount;
            if (seenCount >= totalVisible) {
                break;
            }
        } else if (seenCount > 0) {
            RECT rc{};
            if (GetWindowRect(cur, &rc) && (rc.right - rc.left) >= 40 && (rc.bottom - rc.top) >= 40) {
                wchar_t cls[96]{};
                if (GetClassNameW(cur, cls, static_cast<int>(sizeof(cls) / sizeof(cls[0]))) > 0 &&
                    !IsTaskbarOrTrayClass(cls) &&
                    _wcsicmp(cls, L"Progman") != 0 &&
                    _wcsicmp(cls, L"WorkerW") != 0 &&
                    _wcsicmp(cls, L"Windows.UI.Core.CoreWindow") != 0 &&
                    _wcsicmp(cls, L"IME") != 0 &&
                    _wcsicmp(cls, L"MSCTFIME UI") != 0) {
                    seenOtherBetween = true;
                }
            }
        }
    }
    return false;
}

RECT GetMonitorWorkAreaForRect(const RECT& rc) {
    HMONITOR hMon = MonitorFromRect(&rc, MONITOR_DEFAULTTONEAREST);
    if (hMon) {
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(hMon, &mi)) {
            return mi.rcWork;
        }
    }
    RECT workArea{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0)) {
        workArea.right = GetSystemMetrics(SM_CXSCREEN);
        workArea.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    return workArea;
}

RECT ClampRectToWorkArea(const RECT& rc) {
    const RECT wa = GetMonitorWorkAreaForRect(rc);
    const LONG waWidth = std::max<LONG>(0, wa.right - wa.left);
    const LONG waHeight = std::max<LONG>(0, wa.bottom - wa.top);

    LONG width = std::max<LONG>(1, rc.right - rc.left);
    LONG height = std::max<LONG>(1, rc.bottom - rc.top);

    if (waWidth > 0 && width > waWidth) {
        width = waWidth;
    }
    if (waHeight > 0 && height > waHeight) {
        height = waHeight;
    }

    const LONG maxLeft = wa.right - width;
    const LONG maxTop = wa.bottom - height;

    const LONG left = std::clamp(rc.left, wa.left, std::max(wa.left, maxLeft));
    const LONG top = std::clamp(rc.top, wa.top, std::max(wa.top, maxTop));

    return RECT{ left, top, left + width, top + height };
}

} // namespace dbl::win
