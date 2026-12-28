#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <functional>
#include <vector>

#include "core/Types.h"

namespace dbl::win {

// Evaluates a cubic bezier easing curve (P0=(0,0), P1=(x1,y1), P2=(x2,y2), P3=(1,1)) at input progress t in [0,1].
double EvaluateCubicBezier(double t, double x1, double y1, double x2, double y2);

// Returns animation duration in milliseconds for the given speed preset and direction.
// Fast: 150/110, Standard: 210/150, Relaxed: 300/210 (show/hide).
int GetDurationMs(AnimationSpeed speed, bool showing);

// Resolves SlideDirection::Auto to the nearest edge of monitorWorkArea relative to targetRect.
SlideDirection ResolveEffectiveDirection(SlideDirection pref,
                                         const RECT& targetRect,
                                         const RECT& monitorWorkArea);

// Computes the hidden/starting RECT for a window given its animation effect, direction, work area, and DPI.
RECT ComputeHiddenRect(AnimationEffect effect,
                       SlideDirection dir,
                       const RECT& targetRect,
                       const RECT& monitorWorkArea,
                       int dpi);

struct AnimatedWindow {
    HWND hwnd = nullptr;
    RECT targetRect{};
    RECT hiddenRect{};
};

class AnimationDriver {
public:
    static constexpr UINT_PTR kTimerId = 1001;

    explicit AnimationDriver(HWND hostHwnd = nullptr);
    ~AnimationDriver();

    AnimationDriver(const AnimationDriver&) = delete;
    AnimationDriver& operator=(const AnimationDriver&) = delete;

    void SetHostHwnd(HWND hostHwnd);

    // Starts (or smoothly interrupts/reverses) a synchronized batch animation across all windows.
    void StartBatch(const std::vector<AnimatedWindow>& windows,
                    bool showing,
                    AnimationEffect effect,
                    SlideDirection direction,
                    AnimationSpeed speed,
                    std::function<void(bool finishedShowing)> onComplete);

    // Advances the active animation. Should be called from the host window's WM_TIMER handler.
    void OnTimer();

    // Cancels any running animation and releases high-resolution timer state.
    void Cancel();

    bool IsAnimating() const;
    bool IsShowing() const;

private:
    struct ActiveItem {
        HWND hwnd = nullptr;
        RECT targetRect{};
        RECT hiddenRect{};
        RECT startRect{};
        RECT endRect{};
        RECT currentRect{};
        uint8_t startAlpha = 255;
        uint8_t endAlpha = 255;
        uint8_t currentAlpha = 255;
        bool hadLayeredStyle = false;
    };

    void BeginHighResTimer();
    void EndHighResTimer();
    void StopTimer();
    void ApplyFrame(double eased);
    void FinalizeBatch();
    static bool EffectUsesFade(AnimationEffect effect);
    static void SetWindowAlpha(HWND hwnd, uint8_t alpha, bool ensureLayered);
    static void RestoreWindowLayeredState(HWND hwnd, bool hadLayeredStyle);
    static int ComputeTimerIntervalMs();

    HWND hostHwnd_ = nullptr;
    bool animating_ = false;
    bool showing_ = true;
    bool timerActive_ = false;
    bool timerPeriodActive_ = false;
    AnimationEffect effect_ = AnimationEffect::ScreenEdgeSlide;
    LARGE_INTEGER qpcFreq_{};
    LARGE_INTEGER startQpc_{};
    int durationMs_ = 0;
    double startProgress_ = 0.0;
    double lastProgress_ = 1.0;
    std::vector<ActiveItem> items_;
    std::function<void(bool finishedShowing)> onComplete_;
};

} // namespace dbl::win
