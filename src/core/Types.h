#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>

#include <cstdint>
#include <string>
#include <vector>

namespace dbl {

// ============================================================================
// Configuration Enums
// ============================================================================

enum class LayerMode { DynamicDesktop, QuickReveal };
enum class AnimationEffect { ScreenEdgeSlide, SlideFade, Fade, None };
enum class SlideDirection { Right, Left, Up, Down, Auto };
enum class AnimationSpeed { Fast, Standard, Relaxed };
enum class BackdropMaterial { Mica, MicaAlt, Acrylic, Solid };
enum class CornerStyle { Round, Small, Square };
enum class ThemeMode { System, Light, Dark };
enum class ViewMode { IconGrid, List };
enum class SortField { Name, DateModified, Size, Type, Custom };
enum class PerformanceMode { BestExperience, Balanced, ResourceSaver };
enum class AccentColorMode { System, Custom };
enum class DropAction { WindowsDefault, Copy, Move };
enum class TrayIconStyle { FollowTheme, Colorful, MonoLight, MonoDark };

// ============================================================================
// Configuration & Domain Structs
// ============================================================================

struct HotkeyConfig {
    UINT modifiers = 0; // MOD_ALT | MOD_CONTROL | MOD_SHIFT | MOD_WIN
    UINT vk = VK_F7;

    bool operator==(const HotkeyConfig&) const = default;
};

struct AppSettings {
    HotkeyConfig hotkey{0, VK_F7};
    LayerMode layerMode = LayerMode::DynamicDesktop;
    bool dynamicZOrder = true; // In DynamicDesktop mode: click box -> topmost, click app -> desktop layer
    AnimationEffect animEffect = AnimationEffect::ScreenEdgeSlide;
    SlideDirection slideDirection = SlideDirection::Right;
    AnimationSpeed animSpeed = AnimationSpeed::Relaxed;
    BackdropMaterial material = BackdropMaterial::Mica;
    CornerStyle cornerStyle = CornerStyle::Round;
    ThemeMode themeMode = ThemeMode::System;
    uint8_t backgroundOpacity = 215;
    bool showBorder = true;
    bool autoStart = false;
    bool autoStartSilent = true;
    std::wstring storageRoot; // empty => <exe_dir>\data\storage

    AccentColorMode accentColorMode = AccentColorMode::System;
    uint32_t customAccentColor = 0x0078D4u; // 0xRRGGBB
    PerformanceMode performanceMode = PerformanceMode::ResourceSaver;
    bool showImageThumbnails = true;
    bool showFileExtensions = true;
    bool openOnSingleClick = false;
    bool showHeaderActions = true;
    DropAction dropAction = DropAction::WindowsDefault;
    TrayIconStyle trayIconStyle = TrayIconStyle::FollowTheme;
    bool snapEnabled = true;
    int snapSpacing = 5; // DIPs: 0..24, default 5 matching original DeskBox
    int itemSpacing = 2; // DIPs: 0..24, gap between files in grid and list views
    bool desktopDoubleClickEnabled = false; // Double-click blank desktop to show/hide boxes
};

struct BoxConfig {
    std::wstring id;
    std::wstring title;
    std::wstring folderPath;
    bool isManaged = true;
    int x = 100;
    int y = 100;
    int width = 340;
    int height = 380;
    ViewMode viewMode = ViewMode::IconGrid;
    SortField sortField = SortField::Name;
    bool sortAscending = true;
    std::vector<std::wstring> customOrder;
    bool positionLocked = false;
    bool sizeLocked = false;
    bool hidden = false;
};

struct FileEntry {
    std::wstring name;
    std::wstring fullPath;
    std::wstring extension; // lowercase with leading dot, e.g. L".png"
    bool isDirectory = false;
    bool isHidden = false;
    uint64_t sizeBytes = 0;
    uint64_t lastWriteTime = 0; // FILETIME 100ns ticks as uint64_t
};

// ============================================================================
// Custom Window Messages
// ============================================================================

constexpr UINT WM_APP_TRAY_CALLBACK = WM_APP + 1;
constexpr UINT WM_APP_FOLDER_CHANGED = WM_APP + 2;
constexpr UINT WM_APP_ICON_READY = WM_APP + 3;
constexpr UINT WM_APP_SINGLE_INSTANCE_WAKE = WM_APP + 4;
constexpr UINT WM_APP_BOX_REQUEST = WM_APP + 5;
constexpr UINT WM_APP_DESKTOP_CLICK = WM_APP + 6;

// ============================================================================
// Core Utility Helpers
// ============================================================================

std::wstring GetExeDirectory();
void SetDataDirectoryOverride(const std::wstring& dir);
std::wstring GetDataDirectory(); // <exe_dir>\data (or override for unit tests)
std::wstring GetEffectiveStorageRoot(const AppSettings& s);

std::string WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);

std::wstring FormatHotkeyText(const HotkeyConfig& hk);
std::wstring GenerateBoxId();

bool IsSystemDarkTheme();
bool IsTaskbarDarkTheme();
bool ResolveIsDark(ThemeMode mode);
uint32_t ResolveSystemAccentRgb();
uint32_t GetEffectiveAccentRgb(const AppSettings& s);
D2D1_COLOR_F MakeAccentColor(uint32_t rgb, float alpha = 1.0f, float lighten = 0.0f);
std::wstring FormatHexColor(uint32_t rgb);
bool ParseHexColor(const std::wstring& text, uint32_t& outRgb);
bool IsValidGlobalHotkey(const HotkeyConfig& hk);

double GetCurrentProcessMemoryMB();

} // namespace dbl
