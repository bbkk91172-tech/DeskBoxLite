#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <vector>

namespace dbl::win {

// Finds the SHELLDLL_DefView window hosting desktop icons.
// Handles classic Progman, Win11 24H2+ WorkerW inside Progman, and top-level WorkerW hosts.
HWND FindDesktopDefView();

// Returns true when the top-level desktop host containing defView is WS_EX_TOPMOST (e.g. Win+D active).
bool IsDesktopHostTopMost(HWND defView);

// Returns true when hwnd currently has the WS_EX_TOPMOST extended style.
bool IsWindowTopMost(HWND hwnd);

// Returns true when className is a Windows taskbar or tray overflow window class.
bool IsTaskbarOrTrayClass(const wchar_t* className);

// Returns the lowest visible topmost taskbar/tray window (supports multi-monitor and auto-hide taskbars).
// Placing raised boxes immediately after this anchor keeps them strictly below the taskbar.
HWND FindLowestTaskbarAnchor();

// Returns true when hwnd is WS_EX_TOPMOST and sits strictly above the lowest taskbar/tray window.
bool IsWindowAboveTaskbar(HWND hwnd);

// If hwnd is currently WS_EX_TOPMOST and sits above the taskbar/tray window, moves it immediately below.
void EnsureWindowBelowTaskbar(HWND hwnd);

// Attaches hwnd to the desktop layer using GWLP_HWNDPARENT (never SetParent!).
// Keeps hwnd visibly pinned above desktop icons during Win+D and places it at HWND_BOTTOM otherwise.
// When forceBottom is true and Win+D is not active, always drops hwnd to HWND_BOTTOM even if non-topmost.
void AttachToDesktopLayer(HWND hwnd, bool forceBottom = false);

// Clears GWLP_HWNDPARENT and raises hwnd either to the topmost band strictly below the taskbar
// (when topmost is true) or to normal non-topmost HWND_TOP (when topmost is false).
void DetachAndRaise(HWND hwnd, bool topmost);

// Clears GWLP_HWNDPARENT on every window in hwnds and raises them as a single contiguous Z-order
// group with primary at the front (strictly below the taskbar when topmost is true), preventing
// other windows from being sandwiched between sibling boxes during reveal or click-raise.
void RaiseWindowGroup(const std::vector<HWND>& hwnds,
                      HWND primary,
                      bool topmost,
                      bool activatePrimary);

// Clears GWLP_HWNDPARENT and WS_EX_TOPMOST on every window in hwnds and chains them as a single
// contiguous non-topmost group directly underneath anchorHwnd (e.g. a newly opened Explorer window).
void PlaceWindowGroupBelow(const std::vector<HWND>& hwnds, HWND anchorHwnd);

// Returns true when every valid visible window in hwnds sits strictly below anchorHwnd in Z-order.
bool AreWindowsBelowAnchor(const std::vector<HWND>& hwnds, HWND anchorHwnd);

// Synchronizes Z-order of resting DynamicDesktop windows when Win+D toggles the desktop host topmost state.
void SyncShowDesktopZOrder(const std::vector<HWND>& restingWindows);

// Returns true when another visible top-level window sits between any two windows in the group.
// Used to prevent "sandwich" Z-order states where one box sits above an app and another sits below.
bool AreWindowsSplitByOtherWindow(const std::vector<HWND>& windows);

// Filters hwnds to those residing on the same monitor as referenceHwnd (MONITOR_DEFAULTTONEAREST).
std::vector<HWND> FilterWindowsOnMonitor(const std::vector<HWND>& hwnds, HWND referenceHwnd);

// Ensures a topmost auxiliary/guest window (e.g. SettingsWindow during QuickReveal) sits cleanly
// above groupHwnds while remaining strictly below the lowest taskbar/tray window.
void PlaceWindowAboveGroup(HWND guestHwnd, const std::vector<HWND>& groupHwnds, bool topmost);

// Promotes or demotes a single window's WS_EX_TOPMOST state strictly below the taskbar.
void EnsureTopMostBelowTaskbar(HWND hwnd, bool makeTopMost);

// Returns the work area of the monitor nearest to rc (falls back to primary work area).
RECT GetMonitorWorkAreaForRect(const RECT& rc);

// Clamps rc to stay visible within its nearest monitor's work area.
RECT ClampRectToWorkArea(const RECT& rc);

} // namespace dbl::win
