#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <functional>

namespace dbl::win {

// Pure state machine matching reference DeskBox DesktopDoubleClickStateMachine.
class DoubleClickStateMachine {
public:
    DoubleClickStateMachine(uint32_t maxIntervalMs, int doubleClickW, int doubleClickH);

    // Returns true when two blank-desktop clicks occur within the system double-click interval and rect.
    bool Process(int screenX, int screenY, uint32_t eventTimeMs, bool isDesktopBlank);
    void UpdateMetrics(uint32_t maxIntervalMs, int doubleClickW, int doubleClickH);
    void Reset();

private:
    uint32_t maxIntervalMs_ = 500;
    int maxDeltaX_ = 2;
    int maxDeltaY_ = 2;
    bool hasFirstClick_ = false;
    int firstX_ = 0;
    int firstY_ = 0;
    uint32_t firstTimeMs_ = 0;
};

// Returns true when screenPt hits Explorer's blank desktop background (not an icon, folder window, or app).
bool IsBlankDesktopPoint(POINT screenPt);

// Lightweight WH_MOUSE_LL watcher (zero extra threads): posts left-clicks to hostHwnd so
// Explorer hit-testing always runs safely off the low-level hook callback.
class DesktopDoubleClickWatcher {
public:
    DesktopDoubleClickWatcher();
    ~DesktopDoubleClickWatcher();

    DesktopDoubleClickWatcher(const DesktopDoubleClickWatcher&) = delete;
    DesktopDoubleClickWatcher& operator=(const DesktopDoubleClickWatcher&) = delete;

    void Initialize(HWND hostHwnd, std::function<void()> onDoubleClick);
    bool SetEnabled(bool enabled);
    bool IsEnabled() const { return hook_ != nullptr; }
    void Stop();

    // Call from hostHwnd's window procedure when WM_APP_DESKTOP_CLICK arrives.
    void HandleClickMessage(WPARAM wp, LPARAM lp);
    // Refreshes double-click interval and DPI-scaled tolerance (optional screen point selects monitor DPI).
    void UpdateMetrics(const POINT* atScreenPt = nullptr);

private:
    static LRESULT CALLBACK LowLevelMouseProc(int nCode, WPARAM wp, LPARAM lp);
    static DesktopDoubleClickWatcher* activeInstance_;

    HWND hostHwnd_ = nullptr;
    HHOOK hook_ = nullptr;
    std::function<void()> onDoubleClick_;
    DoubleClickStateMachine stateMachine_;
};

} // namespace dbl::win
