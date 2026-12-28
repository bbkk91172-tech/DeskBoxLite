#include "win/Backdrop.h"

#include <dwmapi.h>
#include <uxtheme.h>
#include <algorithm>

namespace dbl::win {

namespace {

#ifndef DWMWA_TRANSITIONS_FORCEDISABLED
#define DWMWA_TRANSITIONS_FORCEDISABLED 3
#endif
#ifndef DWMWA_CLOAK
#define DWMWA_CLOAK 13
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMWA_COLOR_NONE
#define DWMWA_COLOR_NONE 0xFFFFFFFEu
#endif

constexpr int kDwmwcpDoNotRound = 1;
constexpr int kDwmwcpRound = 2;
constexpr int kDwmwcpRoundSmall = 3;

constexpr int kDwmsbtNone = 1;
constexpr int kDwmsbtMainWindow = 2;
constexpr int kDwmsbtTransientWindow = 3;
constexpr int kDwmsbtTabbedWindow = 4;

struct OsVersion {
    DWORD major = 0;
    DWORD minor = 0;
    DWORD build = 0;
};

using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);

OsVersion QueryOsVersion() {
    static const OsVersion cached = []() -> OsVersion {
        OsVersion ver{};
        HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
        if (!ntdll) {
            return ver;
        }
        auto fn = reinterpret_cast<RtlGetVersionFn>(
            reinterpret_cast<void*>(GetProcAddress(ntdll, "RtlGetVersion")));
        if (!fn) {
            return ver;
        }
        RTL_OSVERSIONINFOW info{};
        info.dwOSVersionInfoSize = sizeof(info);
        if (fn(&info) == 0) {
            ver.major = info.dwMajorVersion;
            ver.minor = info.dwMinorVersion;
            ver.build = info.dwBuildNumber;
        }
        return ver;
    }();
    return cached;
}

enum AccentState : int {
    kAccentDisabled = 0,
    kAccentEnableBlurBehind = 3,
    kAccentEnableAcrylicBlurBehind = 4,
};

struct AccentPolicy {
    int accentState = kAccentDisabled;
    int accentFlags = 0;
    DWORD gradientColor = 0;
    int animationId = 0;
};

struct WindowCompositionAttribData {
    int attrib = 0;
    void* pvData = nullptr;
    SIZE_T cbData = 0;
};

constexpr int kWcaAccentPolicy = 19;

using SetWindowCompositionAttributeFn = BOOL(WINAPI*)(HWND, WindowCompositionAttribData*);

SetWindowCompositionAttributeFn GetSetWindowCompositionAttribute() {
    static const SetWindowCompositionAttributeFn cached = []() -> SetWindowCompositionAttributeFn {
        HMODULE user32 = GetModuleHandleW(L"user32.dll");
        if (!user32) {
            return nullptr;
        }
        return reinterpret_cast<SetWindowCompositionAttributeFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "SetWindowCompositionAttribute")));
    }();
    return cached;
}

D2D1_COLOR_F RgbF(uint32_t rgb, float alpha = 1.0f) {
    return D2D1::ColorF(
        static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(rgb & 0xFFu) / 255.0f,
        alpha);
}

uint32_t BlendRgb(uint32_t a, uint32_t b, float t) {
    const float k = std::clamp(t, 0.0f, 1.0f);
    const auto ch = [k](uint32_t x, uint32_t y) -> uint32_t {
        const float xf = static_cast<float>(x);
        const float yf = static_cast<float>(y);
        return static_cast<uint32_t>(std::clamp(xf + (yf - xf) * k + 0.5f, 0.0f, 255.0f));
    };
    const uint32_t r = ch((a >> 16) & 0xFFu, (b >> 16) & 0xFFu);
    const uint32_t g = ch((a >> 8) & 0xFFu, (b >> 8) & 0xFFu);
    const uint32_t bl = ch(a & 0xFFu, b & 0xFFu);
    return (r << 16) | (g << 8) | bl;
}

uint32_t ComputeContentTintRgb(bool isDark, uint32_t accentRgb) {
    // Keep dark mode aligned with DeskBox accent-tinted charcoal.
    // For light mode, use a crisp neutral frost white with only a subtle accent whisper
    // so saturated wallpapers (e.g. purple/red) never turn boxes into muddy pastel slabs.
    const uint32_t base = isDark ? 0x202226u : 0xFAFBFDu;
    const uint32_t overlay = isDark ? 0x2B2F36u : 0xFFFFFFu;
    const uint32_t mixed = BlendRgb(base, accentRgb & 0xFFFFFFu, isDark ? 0.08f : 0.03f);
    return BlendRgb(mixed, overlay, isDark ? 0.04f : 0.35f);
}

uint32_t ComputeSolidSurfaceRgb(bool isDark, uint32_t accentRgb) {
    const uint32_t base = isDark ? 0x21242Au : 0xF7F8FAu;
    const uint32_t overlay = isDark ? 0x2B2F36u : 0xFFFFFFu;
    const uint32_t mixed = BlendRgb(base, accentRgb & 0xFFFFFFu, isDark ? 0.18f : 0.04f);
    return BlendRgb(mixed, overlay, isDark ? 0.15f : 0.25f);
}

uint32_t ComputeMicaAltBaseRgb(bool isDark, uint32_t tintRgb) {
    const uint32_t fallback = isDark ? 0x16181Du : 0xEAEEF4u;
    return BlendRgb(fallback, tintRgb, isDark ? 0.55f : 0.45f);
}

bool ApplyLegacyAccent(HWND hwnd, BackdropMaterial material, bool isDark, uint8_t opacity, uint32_t accentRgb, bool dwmDrawsBlurOnly) {
    auto setCompAttr = GetSetWindowCompositionAttribute();
    if (!setCompAttr) {
        return false;
    }

    AccentPolicy policy{};
    if (material == BackdropMaterial::Solid) {
        policy.accentState = kAccentDisabled;
    } else if (material == BackdropMaterial::Acrylic || dwmDrawsBlurOnly) {
        // Keep real frosted blur active even when unfocused on Windows 11.
        // When dwmDrawsBlurOnly is true, use alpha=0x01 so D2D's ComputeMaterialPalette
        // drives 100% of the exact DeskBox tint, accent mix, and opacity slider cleanly.
        const uint32_t tint = ComputeContentTintRgb(isDark, accentRgb);
        const uint32_t r = (tint >> 16) & 0xFFu;
        const uint32_t g = (tint >> 8) & 0xFFu;
        const uint32_t b = tint & 0xFFu;
        const uint32_t alpha = dwmDrawsBlurOnly
            ? 0x01u
            : std::clamp<uint32_t>(static_cast<uint32_t>(opacity * 0.85f), 20u, 232u);
        policy.accentState = kAccentEnableAcrylicBlurBehind;
        policy.accentFlags = 2;
        policy.gradientColor = (alpha << 24) | (b << 16) | (g << 8) | r;
    } else {
        // Mica / MicaAlt fallback on Win10 or pre-22H2 Win11.
        policy.accentState = kAccentEnableBlurBehind;
        policy.accentFlags = 0;
        policy.gradientColor = 0;
    }

    WindowCompositionAttribData data{};
    data.attrib = kWcaAccentPolicy;
    data.pvData = &policy;
    data.cbData = sizeof(policy);

    if (setCompAttr(hwnd, &data)) {
        return true;
    }
    if (policy.accentState == kAccentEnableAcrylicBlurBehind) {
        policy.accentState = kAccentEnableBlurBehind;
        policy.accentFlags = 0;
        policy.gradientColor = 0;
        return setCompAttr(hwnd, &data) != FALSE;
    }
    return false;
}

} // namespace

MaterialPalette ComputeMaterialPalette(BackdropMaterial material,
                                       bool isDark,
                                       uint32_t accentRgb,
                                       uint8_t opacity) {
    MaterialPalette p{};
    const float opT = std::clamp(static_cast<float>(opacity) / 255.0f, 0.0f, 1.0f);
    const uint32_t tintRgb = ComputeContentTintRgb(isDark, accentRgb);
    const uint32_t solidRgb = ComputeSolidSurfaceRgb(isDark, accentRgb);
    const uint32_t micaAltRgb = ComputeMicaAltBaseRgb(isDark, tintRgb);

    switch (material) {
        case BackdropMaterial::Solid: {
            const float a = std::clamp(opT, 0.25f, 1.0f);
            const uint32_t top = BlendRgb(solidRgb, isDark ? 0xFFFFFFu : 0xFFFFFFu, isDark ? 0.035f : 0.35f);
            const uint32_t bot = BlendRgb(solidRgb, isDark ? 0x0B0C10u : 0xD8DCE4u, isDark ? 0.14f : 0.10f);
            p.surfaceTop = RgbF(top, a);
            p.surfaceBottom = RgbF(bot, a);
            p.headerWash = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.025f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.26f);
            p.divider = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.07f)
                : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.065f);
            p.border = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f)
                : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.10f);
            p.topHighlight = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.58f);
            p.navWash = RgbF(BlendRgb(solidRgb, isDark ? 0x101216u : 0xE6E9F0u, isDark ? 0.35f : 0.45f), 1.0f);
            p.contentPane = RgbF(BlendRgb(solidRgb, isDark ? 0x262830u : 0xFFFFFFu, isDark ? 0.18f : 0.40f), 1.0f);
            p.cardFill = isDark
                ? RgbF(BlendRgb(solidRgb, 0xFFFFFFu, 0.055f), 1.0f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.96f);
            break;
        }

        case BackdropMaterial::MicaAlt: {
            // Deeper, richer, higher-contrast tabbed glass matching DeskBox MicaAlt.
            const float aTop = isDark ? (0.16f + opT * 0.30f) : (0.18f + opT * 0.24f);
            const float aBot = std::clamp(aTop + (isDark ? 0.06f : 0.05f), 0.0f, 0.92f);
            const uint32_t top = BlendRgb(micaAltRgb, 0xFFFFFFu, isDark ? 0.04f : 0.45f);
            const uint32_t bot = BlendRgb(micaAltRgb, isDark ? 0x0A0B0Fu : 0xD8DEE8u, isDark ? 0.18f : 0.18f);
            p.surfaceTop = RgbF(top, aTop);
            p.surfaceBottom = RgbF(bot, aBot);
            p.headerWash = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.025f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f);
            p.divider = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.075f)
                : D2D1::ColorF(0.06f, 0.08f, 0.13f, 0.085f);
            p.border = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.13f)
                : D2D1::ColorF(0.06f, 0.08f, 0.13f, 0.15f);
            p.topHighlight = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.15f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f);
            p.navWash = RgbF(micaAltRgb, isDark ? (0.08f + opT * 0.20f) : (0.16f + opT * 0.22f));
            p.contentPane = RgbF(BlendRgb(micaAltRgb, isDark ? 0x2B2F38u : 0xFFFFFFu, isDark ? 0.18f : 0.72f),
                                 isDark ? (0.16f + opT * 0.28f) : (0.50f + opT * 0.30f));
            p.cardFill = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.055f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f);
            break;
        }

        case BackdropMaterial::Acrylic: {
            // Luminous frosted acrylic: widest visual opacity responsiveness.
            const float aTop = isDark ? (0.06f + opT * 0.42f) : (0.08f + opT * 0.34f);
            const float aBot = std::clamp(aTop + (isDark ? 0.04f : 0.04f), 0.0f, 0.92f);
            const uint32_t top = BlendRgb(tintRgb, 0xFFFFFFu, isDark ? 0.06f : 0.48f);
            const uint32_t bot = BlendRgb(tintRgb, isDark ? 0x101216u : 0xE6EBF3u, isDark ? 0.12f : 0.12f);
            p.surfaceTop = RgbF(top, aTop);
            p.surfaceBottom = RgbF(bot, aBot);
            p.headerWash = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.035f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.26f);
            p.divider = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.085f)
                : D2D1::ColorF(0.06f, 0.08f, 0.13f, 0.075f);
            p.border = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.15f)
                : D2D1::ColorF(0.06f, 0.08f, 0.13f, 0.14f);
            p.topHighlight = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.19f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.82f);
            p.navWash = RgbF(tintRgb, isDark ? (0.04f + opT * 0.22f) : (0.12f + opT * 0.24f));
            p.contentPane = RgbF(BlendRgb(tintRgb, isDark ? 0x292C34u : 0xFFFFFFu, isDark ? 0.12f : 0.72f),
                                 isDark ? (0.12f + opT * 0.30f) : (0.48f + opT * 0.32f));
            p.cardFill = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.06f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f);
            break;
        }

        case BackdropMaterial::Mica:
        default: {
            // Airy frosted Mica surface matching Win11 Fluent & DeskBox light glass.
            const float aTop = isDark ? (0.10f + opT * 0.22f) : (0.14f + opT * 0.20f);
            const float aBot = std::clamp(aTop + (isDark ? 0.05f : 0.04f), 0.0f, 0.90f);
            const uint32_t top = BlendRgb(tintRgb, 0xFFFFFFu, isDark ? 0.04f : 0.50f);
            const uint32_t bot = BlendRgb(tintRgb, isDark ? 0x121419u : 0xE2E7F0u, isDark ? 0.12f : 0.14f);
            p.surfaceTop = RgbF(top, aTop);
            p.surfaceBottom = RgbF(bot, aBot);
            p.headerWash = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.02f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.24f);
            p.divider = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.065f)
                : D2D1::ColorF(0.06f, 0.08f, 0.13f, 0.075f);
            p.border = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.11f)
                : D2D1::ColorF(0.06f, 0.08f, 0.13f, 0.14f);
            p.topHighlight = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.13f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.80f);
            p.navWash = RgbF(tintRgb, isDark ? (0.06f + opT * 0.18f) : (0.14f + opT * 0.22f));
            p.contentPane = RgbF(BlendRgb(tintRgb, isDark ? 0x262930u : 0xFFFFFFu, isDark ? 0.14f : 0.72f),
                                 isDark ? (0.14f + opT * 0.24f) : (0.50f + opT * 0.30f));
            p.cardFill = isDark
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.055f)
                : D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.78f);
            break;
        }
    }

    p.hoverFill = isDark
        ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.075f)
        : D2D1::ColorF(0.06f, 0.08f, 0.13f, 0.055f);
    return p;
}

bool IsWin11OrGreater() {
    const OsVersion ver = QueryOsVersion();
    return ver.major > 10 || (ver.major == 10 && ver.build >= 22000);
}

bool IsWin11_22H2OrGreater() {
    const OsVersion ver = QueryOsVersion();
    return ver.major > 10 || (ver.major == 10 && ver.build >= 22621);
}

void ApplyWindowBackdrop(HWND hwnd,
                         BackdropMaterial material,
                         CornerStyle corner,
                         bool isDark,
                         bool showBorder,
                         uint8_t opacity,
                         bool extendFrame,
                         uint32_t accentRgb) {
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }

    // Extend DWM frame across the client area only for translucent backdrops when requested.
    const bool useExtendedFrame = extendFrame && (material != BackdropMaterial::Solid);
    const MARGINS margins = useExtendedFrame ? MARGINS{ -1, -1, -1, -1 } : MARGINS{ 0, 0, 0, 0 };
    DwmExtendFrameIntoClientArea(hwnd, &margins);

    const BOOL darkValue = isDark ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &darkValue, sizeof(darkValue));
    dbl::win::ApplyWindowTheme(hwnd, isDark);

    int cornerPref = kDwmwcpRound;
    switch (corner) {
        case CornerStyle::Round:  cornerPref = kDwmwcpRound;      break;
        case CornerStyle::Small:  cornerPref = kDwmwcpRoundSmall; break;
        case CornerStyle::Square: cornerPref = kDwmwcpDoNotRound; break;
    }
    DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &cornerPref, sizeof(cornerPref));

    // Disable the harsh opaque DWM border ring on Win11 so D2D draws one crisp,
    // alpha-blended hairline border that matches the DeskBox rounded corners and shadow.
    (void)showBorder;
    const COLORREF borderColor = static_cast<COLORREF>(DWMWA_COLOR_NONE);
    DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &borderColor, sizeof(borderColor));

    if (material == BackdropMaterial::Solid) {
        if (IsWin11_22H2OrGreater()) {
            int backdropType = kDwmsbtNone;
            DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdropType, sizeof(backdropType));
        }
        ApplyLegacyAccent(hwnd, material, isDark, opacity, accentRgb, false);
        return;
    }

    if (IsWin11_22H2OrGreater()) {
        // Win11's DWMWA_SYSTEMBACKDROP_TYPE turns into flat opaque gray whenever a window
        // loses focus (WA_INACTIVE), which breaks desktop boxes sitting behind/beside apps.
        // Using DWMSBT_NONE + WCA_ACCENT_POLICY (ACCENT_ENABLE_ACRYLICBLURBEHIND, alpha=0x01)
        // keeps real frosted blur active 100% of the time with ZERO extra process memory,
        // while D2D's ComputeMaterialPalette drives the exact DeskBox tint & opacity.
        int backdropType = kDwmsbtNone;
        DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdropType, sizeof(backdropType));
        if (!ApplyLegacyAccent(hwnd, material, isDark, opacity, accentRgb, true)) {
            switch (material) {
                case BackdropMaterial::Mica:    backdropType = kDwmsbtMainWindow;      break;
                case BackdropMaterial::MicaAlt: backdropType = kDwmsbtTabbedWindow;    break;
                case BackdropMaterial::Acrylic: backdropType = kDwmsbtTransientWindow; break;
                case BackdropMaterial::Solid:   backdropType = kDwmsbtNone;            break;
            }
            DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdropType, sizeof(backdropType));
        }
    } else {
        ApplyLegacyAccent(hwnd, material, isDark, opacity, accentRgb, false);
    }
}

void SetWindowCloaked(HWND hwnd, bool cloaked) {
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }
    const BOOL value = cloaked ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &value, sizeof(value));
}

void SetTransitionsDisabled(HWND hwnd, bool disabled) {
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }
    const BOOL value = disabled ? TRUE : FALSE;
    DwmSetWindowAttribute(hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &value, sizeof(value));
}

void EnsureToolWindowExStyle(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) {
        return;
    }
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    const LONG_PTR desired = (exStyle | WS_EX_TOOLWINDOW) & ~static_cast<LONG_PTR>(WS_EX_APPWINDOW);
    if (desired != exStyle) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, desired);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }
}

namespace {

enum class PreferredAppMode : int {
    Default = 0,
    AllowDark = 1,
    ForceDark = 2,
    ForceLight = 3,
    Max = 4
};

using SetPreferredAppModeFn = PreferredAppMode(WINAPI*)(PreferredAppMode);
using FlushMenuThemesFn = void(WINAPI*)();
using AllowDarkModeForWindowFn = bool(WINAPI*)(HWND, bool);

HMODULE GetUxThemeModule() {
    static HMODULE mod = LoadLibraryW(L"uxtheme.dll");
    return mod;
}

} // namespace

void ApplyAppMenuTheme(ThemeMode mode) {
    HMODULE ux = GetUxThemeModule();
    if (!ux) return;

    auto setPreferred = reinterpret_cast<SetPreferredAppModeFn>(
        reinterpret_cast<void*>(GetProcAddress(ux, MAKEINTRESOURCEA(135))));
    auto flushMenus = reinterpret_cast<FlushMenuThemesFn>(
        reinterpret_cast<void*>(GetProcAddress(ux, MAKEINTRESOURCEA(136))));

    if (setPreferred) {
        PreferredAppMode pref = PreferredAppMode::AllowDark;
        switch (mode) {
            case ThemeMode::Light: pref = PreferredAppMode::ForceLight; break;
            case ThemeMode::Dark:  pref = PreferredAppMode::ForceDark;  break;
            case ThemeMode::System:
            default:               pref = ResolveIsDark(mode) ? PreferredAppMode::ForceDark : PreferredAppMode::ForceLight; break;
        }
        setPreferred(pref);
    }
    if (flushMenus) {
        flushMenus();
    }
}

void ApplyWindowTheme(HWND hwnd, bool isDark) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (HMODULE ux = GetUxThemeModule()) {
        auto allowDark = reinterpret_cast<AllowDarkModeForWindowFn>(
            reinterpret_cast<void*>(GetProcAddress(ux, MAKEINTRESOURCEA(133))));
        if (allowDark) {
            allowDark(hwnd, isDark);
        }
    }
    SetWindowTheme(hwnd, isDark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
}

} // namespace dbl::win
