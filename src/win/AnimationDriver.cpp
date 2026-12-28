#include "win/AnimationDriver.h"

#include <algorithm>
#include <cmath>
#include <utility>

#include "win/Backdrop.h"

namespace dbl::win {

namespace {

using TimePeriodFn = UINT(WINAPI*)(UINT);

struct WinmmTimeApi {
    TimePeriodFn beginPeriod = nullptr;
    TimePeriodFn endPeriod = nullptr;
};

const WinmmTimeApi& GetWinmmTimeApi() {
    static const WinmmTimeApi api = []() -> WinmmTimeApi {
        WinmmTimeApi result{};
        // Always LoadLibraryW (never GetModuleHandleW alone) so winmm.dll holds a pinned refcount
        // for the lifetime of this process and cannot be unloaded by COM/Shell extensions.
        HMODULE winmm = LoadLibraryW(L"winmm.dll");
        if (winmm) {
            result.beginPeriod = reinterpret_cast<TimePeriodFn>(
                reinterpret_cast<void*>(GetProcAddress(winmm, "timeBeginPeriod")));
            result.endPeriod = reinterpret_cast<TimePeriodFn>(
                reinterpret_cast<void*>(GetProcAddress(winmm, "timeEndPeriod")));
        }
        return result;
    }();
    return api;
}

inline double CubicBezierCoord(double u, double p1, double p2) {
    const double inv = 1.0 - u;
    return 3.0 * inv * inv * u * p1 + 3.0 * inv * u * u * p2 + u * u * u;
}

inline double CubicBezierDeriv(double u, double p1, double p2) {
    const double inv = 1.0 - u;
    return 3.0 * inv * inv * p1 + 6.0 * inv * u * (p2 - p1) + 3.0 * u * u * (1.0 - p2);
}

inline RECT InterpolateRect(const RECT& a, const RECT& b, double t) {
    const auto lerp = [t](LONG from, LONG to) -> LONG {
        return static_cast<LONG>(std::lround(static_cast<double>(from) +
                                             (static_cast<double>(to) - static_cast<double>(from)) * t));
    };
    return RECT{ lerp(a.left, b.left), lerp(a.top, b.top), lerp(a.right, b.right), lerp(a.bottom, b.bottom) };
}

inline uint8_t InterpolateAlpha(uint8_t a, uint8_t b, double t) {
    const double val = static_cast<double>(a) + (static_cast<double>(b) - static_cast<double>(a)) * t;
    return static_cast<uint8_t>(std::clamp(std::lround(val), 0L, 255L));
}

inline bool RectsEqual(const RECT& a, const RECT& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

} // namespace

double EvaluateCubicBezier(double t, double x1, double y1, double x2, double y2) {
    if (t <= 0.0) {
        return 0.0;
    }
    if (t >= 1.0) {
        return 1.0;
    }

    double lo = 0.0;
    double hi = 1.0;
    double u = t;

    // Newton-Raphson with bracketed bisection fallback guarantees convergence.
    for (int i = 0; i < 8; ++i) {
        const double xErr = CubicBezierCoord(u, x1, x2) - t;
        if (std::abs(xErr) < 1e-7) {
            return CubicBezierCoord(u, y1, y2);
        }
        if (xErr < 0.0) {
            lo = u;
        } else {
            hi = u;
        }
        const double dx = CubicBezierDeriv(u, x1, x2);
        if (std::abs(dx) < 1e-6) {
            break;
        }
        const double next = u - xErr / dx;
        if (next <= lo || next >= hi) {
            break;
        }
        u = next;
    }

    for (int i = 0; i < 24; ++i) {
        u = 0.5 * (lo + hi);
        const double xErr = CubicBezierCoord(u, x1, x2) - t;
        if (std::abs(xErr) < 1e-7) {
            break;
        }
        if (xErr < 0.0) {
            lo = u;
        } else {
            hi = u;
        }
    }

    return CubicBezierCoord(u, y1, y2);
}

int GetDurationMs(AnimationSpeed speed, bool showing) {
    switch (speed) {
        case AnimationSpeed::Fast:     return showing ? 150 : 110;
        case AnimationSpeed::Standard: return showing ? 210 : 150;
        case AnimationSpeed::Relaxed:  return showing ? 300 : 210;
    }
    return showing ? 210 : 150;
}

SlideDirection ResolveEffectiveDirection(SlideDirection pref,
                                         const RECT& targetRect,
                                         const RECT& monitorWorkArea) {
    if (pref != SlideDirection::Auto) {
        return pref;
    }

    const LONG distRight = monitorWorkArea.right - targetRect.right;
    const LONG distLeft = targetRect.left - monitorWorkArea.left;
    const LONG distTop = targetRect.top - monitorWorkArea.top;
    const LONG distBottom = monitorWorkArea.bottom - targetRect.bottom;

    SlideDirection best = SlideDirection::Right;
    LONG minDist = distRight;

    if (distLeft < minDist) {
        minDist = distLeft;
        best = SlideDirection::Left;
    }
    if (distTop < minDist) {
        minDist = distTop;
        best = SlideDirection::Up;
    }
    if (distBottom < minDist) {
        best = SlideDirection::Down;
    }
    return best;
}

RECT ComputeHiddenRect(AnimationEffect effect,
                       SlideDirection dir,
                       const RECT& targetRect,
                       const RECT& monitorWorkArea,
                       int dpi) {
    if (effect == AnimationEffect::Fade || effect == AnimationEffect::None) {
        return targetRect;
    }

    const int safeDpi = dpi > 0 ? dpi : 96;
    const LONG width = targetRect.right - targetRect.left;
    const LONG height = targetRect.bottom - targetRect.top;
    const SlideDirection eff = ResolveEffectiveDirection(dir, targetRect, monitorWorkArea);

    if (effect == AnimationEffect::ScreenEdgeSlide) {
        const LONG margin = MulDiv(16, safeDpi, 96);
        LONG left = targetRect.left;
        LONG top = targetRect.top;
        switch (eff) {
            case SlideDirection::Right:
                left = monitorWorkArea.right + margin;
                break;
            case SlideDirection::Left:
                left = monitorWorkArea.left - width - margin;
                break;
            case SlideDirection::Up:
                top = monitorWorkArea.top - height - margin;
                break;
            case SlideDirection::Down:
                top = monitorWorkArea.bottom + margin;
                break;
            case SlideDirection::Auto:
                left = monitorWorkArea.right + margin;
                break;
        }
        return RECT{ left, top, left + width, top + height };
    }

    // SlideFade: subtle directional offset scaled by DPI.
    const LONG offset = MulDiv(36, safeDpi, 96);
    LONG dx = 0;
    LONG dy = 0;
    switch (eff) {
        case SlideDirection::Right: dx = offset;  break;
        case SlideDirection::Left:  dx = -offset; break;
        case SlideDirection::Up:    dy = -offset; break;
        case SlideDirection::Down:  dy = offset;  break;
        case SlideDirection::Auto:  dx = offset;  break;
    }
    return RECT{ targetRect.left + dx, targetRect.top + dy,
                 targetRect.right + dx, targetRect.bottom + dy };
}

AnimationDriver::AnimationDriver(HWND hostHwnd) : hostHwnd_(hostHwnd) {
    QueryPerformanceFrequency(&qpcFreq_);
}

AnimationDriver::~AnimationDriver() {
    Cancel();
}

void AnimationDriver::SetHostHwnd(HWND hostHwnd) {
    if (hostHwnd_ != hostHwnd) {
        if (animating_) {
            Cancel();
        } else {
            StopTimer();
            EndHighResTimer();
        }
        hostHwnd_ = hostHwnd;
    }
}

bool AnimationDriver::EffectUsesFade(AnimationEffect effect) {
    return effect == AnimationEffect::SlideFade || effect == AnimationEffect::Fade;
}

void AnimationDriver::SetWindowAlpha(HWND hwnd, uint8_t alpha, bool ensureLayered) {
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ensureLayered && (exStyle & WS_EX_LAYERED) == 0) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle | WS_EX_LAYERED);
    }
    if (ensureLayered || (exStyle & WS_EX_LAYERED) != 0) {
        SetLayeredWindowAttributes(hwnd, 0, alpha, LWA_ALPHA);
    }
}

void AnimationDriver::RestoreWindowLayeredState(HWND hwnd, bool hadLayeredStyle) {
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if ((exStyle & WS_EX_LAYERED) != 0) {
        SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
        if (!hadLayeredStyle) {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle & ~static_cast<LONG_PTR>(WS_EX_LAYERED));
        }
    }
}

int AnimationDriver::ComputeTimerIntervalMs() {
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 30) {
        return std::clamp(static_cast<int>(1000 / (dm.dmDisplayFrequency * 2)), 4, 16);
    }
    return 8;
}

void AnimationDriver::BeginHighResTimer() {
    if (!timerPeriodActive_) {
        const auto& api = GetWinmmTimeApi();
        if (api.beginPeriod) {
            api.beginPeriod(1);
            timerPeriodActive_ = true;
        }
    }
}

void AnimationDriver::EndHighResTimer() {
    if (timerPeriodActive_) {
        const auto& api = GetWinmmTimeApi();
        if (api.endPeriod) {
            api.endPeriod(1);
        }
        timerPeriodActive_ = false;
    }
}

void AnimationDriver::StopTimer() {
    if (timerActive_ && hostHwnd_ && IsWindow(hostHwnd_)) {
        KillTimer(hostHwnd_, kTimerId);
    }
    timerActive_ = false;
}

void AnimationDriver::Cancel() {
    StopTimer();
    EndHighResTimer();
    animating_ = false;
    items_.clear();
    onComplete_ = nullptr;
}

bool AnimationDriver::IsAnimating() const {
    return animating_;
}

bool AnimationDriver::IsShowing() const {
    return showing_;
}

void AnimationDriver::StartBatch(const std::vector<AnimatedWindow>& windows,
                                 bool showing,
                                 AnimationEffect effect,
                                 SlideDirection direction,
                                 AnimationSpeed speed,
                                 std::function<void(bool finishedShowing)> onComplete) {
    (void)direction; // Direction is already baked into each window's hiddenRect by the caller.

    // Snapshot any in-flight state so toggling mid-animation reverses gracefully.
    const bool wasAnimating = animating_;
    const double prevProgress = lastProgress_;
    std::vector<ActiveItem> prevItems = std::move(items_);
    items_.clear();

    StopTimer();
    animating_ = false;
    onComplete_ = std::move(onComplete);
    showing_ = showing;
    effect_ = effect;

    const bool useFade = EffectUsesFade(effect);
    const int fullDurationMs = GetDurationMs(speed, showing);

    if (windows.empty()) {
        EndHighResTimer();
        lastProgress_ = showing ? 1.0 : 0.0;
        auto cb = std::move(onComplete_);
        onComplete_ = nullptr;
        if (cb) {
            cb(showing);
        }
        return;
    }

    items_.reserve(windows.size());
    for (const auto& w : windows) {
        if (!w.hwnd || !IsWindow(w.hwnd)) {
            continue;
        }
        ActiveItem item{};
        item.hwnd = w.hwnd;
        item.targetRect = w.targetRect;
        item.hiddenRect = w.hiddenRect;
        item.endRect = showing ? w.targetRect : w.hiddenRect;
        item.endAlpha = showing ? 255 : (useFade ? 0 : 255);

        const auto prevIt = std::find_if(prevItems.begin(), prevItems.end(),
                                         [&w](const ActiveItem& p) { return p.hwnd == w.hwnd; });
        if (wasAnimating && prevIt != prevItems.end()) {
            item.hadLayeredStyle = prevIt->hadLayeredStyle;
            item.startRect = prevIt->currentRect;
            item.startAlpha = prevIt->currentAlpha;
        } else {
            item.hadLayeredStyle = (GetWindowLongPtrW(w.hwnd, GWL_EXSTYLE) & WS_EX_LAYERED) != 0;
            item.startRect = showing ? w.hiddenRect : w.targetRect;
            item.startAlpha = showing ? (useFade ? 0 : 255) : 255;
        }
        item.currentRect = item.startRect;
        item.currentAlpha = item.startAlpha;
        items_.push_back(item);
    }

    if (items_.empty()) {
        EndHighResTimer();
        lastProgress_ = showing ? 1.0 : 0.0;
        auto cb = std::move(onComplete_);
        onComplete_ = nullptr;
        if (cb) {
            cb(showing);
        }
        return;
    }

    // Immediate completion path for None effect, missing host HWND, or invalid QPC frequency.
    if (effect == AnimationEffect::None || fullDurationMs <= 0 || !hostHwnd_ || !IsWindow(hostHwnd_) ||
        qpcFreq_.QuadPart <= 0) {
        if (showing) {
            for (const auto& item : items_) {
                const LONG w = item.targetRect.right - item.targetRect.left;
                const LONG h = item.targetRect.bottom - item.targetRect.top;
                SetWindowPos(item.hwnd, nullptr, item.targetRect.left, item.targetRect.top, w, h,
                             SWP_NOZORDER | SWP_NOACTIVATE);
                RestoreWindowLayeredState(item.hwnd, item.hadLayeredStyle);
                if (!IsWindowVisible(item.hwnd)) {
                    ShowWindow(item.hwnd, SW_SHOWNOACTIVATE);
                }
            }
        }
        FinalizeBatch();
        return;
    }

    // Scale remaining duration proportionally when interrupting an active animation.
    if (wasAnimating) {
        startProgress_ = std::clamp(prevProgress, 0.0, 1.0);
        const double remaining = showing ? (1.0 - startProgress_) : startProgress_;
        durationMs_ = std::max(40, static_cast<int>(std::lround(fullDurationMs * std::clamp(remaining, 0.15, 1.0))));
    } else {
        startProgress_ = showing ? 0.0 : 1.0;
        durationMs_ = fullDurationMs;
    }

    // Prepare frame 0 with cloak-move-show-uncloak to eliminate first-frame flash.
    for (const auto& item : items_) {
        const bool visible = IsWindowVisible(item.hwnd) != FALSE;
        if (showing && !visible) {
            SetWindowCloaked(item.hwnd, true);
            if (useFade) {
                SetWindowAlpha(item.hwnd, item.startAlpha, true);
            } else if (wasAnimating) {
                SetWindowAlpha(item.hwnd, 255, false);
            }
            const LONG w = item.startRect.right - item.startRect.left;
            const LONG h = item.startRect.bottom - item.startRect.top;
            SetWindowPos(item.hwnd, nullptr, item.startRect.left, item.startRect.top, w, h,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            ShowWindow(item.hwnd, SW_SHOWNOACTIVATE);
            SetWindowCloaked(item.hwnd, false);
        } else if (useFade) {
            SetWindowAlpha(item.hwnd, item.startAlpha, true);
        } else if (wasAnimating) {
            SetWindowAlpha(item.hwnd, 255, false);
        }
    }

    QueryPerformanceCounter(&startQpc_);
    animating_ = true;
    BeginHighResTimer();
    if (SetTimer(hostHwnd_, kTimerId, static_cast<UINT>(ComputeTimerIntervalMs()), nullptr) != 0) {
        timerActive_ = true;
    } else {
        // Fallback: finish cleanly instead of hanging.
        FinalizeBatch();
    }
}

void AnimationDriver::OnTimer() {
    if (!animating_) {
        return;
    }

    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const double elapsedMs =
        static_cast<double>(now.QuadPart - startQpc_.QuadPart) * 1000.0 / static_cast<double>(qpcFreq_.QuadPart);
    const double rawT = durationMs_ > 0 ? std::clamp(elapsedMs / static_cast<double>(durationMs_), 0.0, 1.0) : 1.0;

    if (rawT >= 1.0) {
        ApplyFrame(1.0);
        FinalizeBatch();
        return;
    }

    // DeskBox's proven easing curves:
    //   Show: cubic-bezier(0.16, 1.0, 0.30, 1.0)
    //   Hide: cubic-bezier(0.32, 0.0, 0.67, 0.0)
    const double eased = showing_
        ? EvaluateCubicBezier(rawT, 0.16, 1.0, 0.30, 1.0)
        : EvaluateCubicBezier(rawT, 0.32, 0.0, 0.67, 0.0);

    const double targetProgress = showing_ ? 1.0 : 0.0;
    lastProgress_ = std::clamp(startProgress_ + (targetProgress - startProgress_) * eased, 0.0, 1.0);
    ApplyFrame(eased);
}

void AnimationDriver::ApplyFrame(double eased) {
    const bool useFade = EffectUsesFade(effect_);

    // Check whether any window actually needs a geometry move this frame.
    std::vector<std::pair<ActiveItem*, RECT>> moves;
    moves.reserve(items_.size());

    for (auto& item : items_) {
        if (!item.hwnd || !IsWindow(item.hwnd)) {
            continue;
        }
        const RECT nextRect = InterpolateRect(item.startRect, item.endRect, eased);
        if (!RectsEqual(nextRect, item.currentRect)) {
            moves.emplace_back(&item, nextRect);
        }
        if (useFade) {
            const uint8_t nextAlpha = InterpolateAlpha(item.startAlpha, item.endAlpha, eased);
            if (nextAlpha != item.currentAlpha) {
                SetWindowAlpha(item.hwnd, nextAlpha, true);
                item.currentAlpha = nextAlpha;
            }
        }
    }

    if (!moves.empty()) {
        HDWP hdwp = BeginDeferWindowPos(static_cast<int>(moves.size()));
        bool deferOk = (hdwp != nullptr);
        if (deferOk) {
            for (const auto& [itemPtr, rc] : moves) {
                const int w = rc.right - rc.left;
                const int h = rc.bottom - rc.top;
                hdwp = DeferWindowPos(hdwp, itemPtr->hwnd, nullptr, rc.left, rc.top, w, h,
                                      SWP_NOZORDER | SWP_NOACTIVATE);
                if (!hdwp) {
                    deferOk = false;
                    break;
                }
            }
            if (deferOk) {
                EndDeferWindowPos(hdwp);
            }
        }
        if (!deferOk) {
            for (const auto& [itemPtr, rc] : moves) {
                const int w = rc.right - rc.left;
                const int h = rc.bottom - rc.top;
                SetWindowPos(itemPtr->hwnd, nullptr, rc.left, rc.top, w, h,
                             SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        for (const auto& [itemPtr, rc] : moves) {
            itemPtr->currentRect = rc;
        }
    }
}

void AnimationDriver::FinalizeBatch() {
    StopTimer();
    EndHighResTimer();
    animating_ = false;
    lastProgress_ = showing_ ? 1.0 : 0.0;

    if (showing_) {
        for (const auto& item : items_) {
            if (!item.hwnd || !IsWindow(item.hwnd)) {
                continue;
            }
            RestoreWindowLayeredState(item.hwnd, item.hadLayeredStyle);
        }
    } else {
        for (const auto& item : items_) {
            if (!item.hwnd || !IsWindow(item.hwnd)) {
                continue;
            }
            ShowWindow(item.hwnd, SW_HIDE);
            const LONG w = item.targetRect.right - item.targetRect.left;
            const LONG h = item.targetRect.bottom - item.targetRect.top;
            SetWindowPos(item.hwnd, nullptr, item.targetRect.left, item.targetRect.top, w, h,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            RestoreWindowLayeredState(item.hwnd, item.hadLayeredStyle);
        }
    }

    items_.clear();
    auto cb = std::move(onComplete_);
    onComplete_ = nullptr;
    if (cb) {
        cb(showing_);
    }
}

} // namespace dbl::win
