#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>

#include <cstdint>

#include "core/Types.h"

namespace dbl::win {

// Visual surface tokens modeled after reference DeskBox WidgetMaterialVisualCalculator.
// Pure math struct with zero heap/GPU allocation.
struct MaterialPalette {
    D2D1_COLOR_F surfaceTop{};    // Top color of subtle vertical glass gradient
    D2D1_COLOR_F surfaceBottom{}; // Bottom color of subtle vertical glass gradient
    D2D1_COLOR_F headerWash{};    // Subtle header tint shift
    D2D1_COLOR_F divider{};       // Hairline divider below header
    D2D1_COLOR_F border{};        // Single crisp rounded outer border
    D2D1_COLOR_F topHighlight{};  // 1px specular glass edge along top inner rim
    D2D1_COLOR_F hoverFill{};     // Soft hover fill for items
    D2D1_COLOR_F navWash{};       // Settings sidebar / titlebar tint
    D2D1_COLOR_F contentPane{};   // Settings main content pane fill
    D2D1_COLOR_F cardFill{};      // Settings card surface fill
};

// Computes cohesive, accent-tinted DeskBox-style colors for Mica / MicaAlt / Acrylic / Solid.
MaterialPalette ComputeMaterialPalette(BackdropMaterial material,
                                       bool isDark,
                                       uint32_t accentRgb,
                                       uint8_t opacity);

// Returns true on Windows 11 (build >= 22000), detected via ntdll!RtlGetVersion.
bool IsWin11OrGreater();

// Returns true on Windows 11 22H2+ (build >= 22621), which supports DWMWA_SYSTEMBACKDROP_TYPE.
bool IsWin11_22H2OrGreater();

// Applies DWM backdrop material, corner preference, dark mode, border color, and optional client-area frame extension.
// Uses DWMWA_SYSTEMBACKDROP_TYPE on Win11 22H2+ and falls back to SetWindowCompositionAttribute on older builds.
// On Win11, clears the harsh opaque DWM border so D2D can draw one crisp alpha-blended hairline border.
// When material == Solid or extendFrame == false, resets DWM frame margins to {0, 0, 0, 0}.
void ApplyWindowBackdrop(HWND hwnd,
                         BackdropMaterial material,
                         CornerStyle corner,
                         bool isDark,
                         bool showBorder,
                         uint8_t opacity,
                         bool extendFrame = true,
                         uint32_t accentRgb = 0x0078D4u);

// Cloaks or uncloaks a window via DWMWA_CLOAK (avoids first-frame show/hide flash).
void SetWindowCloaked(HWND hwnd, bool cloaked);

// Disables or enables DWM open/close/minimize transition animations for a window.
void SetTransitionsDisabled(HWND hwnd, bool disabled);

// Ensures WS_EX_TOOLWINDOW is set and WS_EX_APPWINDOW is cleared so the window stays out of Taskbar & Alt+Tab.
void EnsureToolWindowExStyle(HWND hwnd);

// Synchronizes native Win32 popup menus (box menus, tray menu, shell context menu) with the app theme.
void ApplyAppMenuTheme(ThemeMode mode);

// Opts a window handle into native dark/light uxtheme styling (menus, scrollbars, etc.).
void ApplyWindowTheme(HWND hwnd, bool isDark);

} // namespace dbl::win
