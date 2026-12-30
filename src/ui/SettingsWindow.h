#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "core/Types.h"

namespace dbl::ui {

struct SharedD2D;

struct BoxSummary {
    std::wstring id;
    std::wstring title;
    std::wstring folderPath;
    bool hidden = false;
};

struct SettingsWindowCallbacks {
    std::function<void(const AppSettings& updated)> onSettingsChanged;
    std::function<bool(const HotkeyConfig& hk, std::wstring& outMessage)> onHotkeyChanged;
    std::function<void()> onPreviewAnimation;
    std::function<void(bool enabled, bool silent)> onAutoStartChanged;
    std::function<void(bool recording)> onHotkeyRecordingChanged;
    std::function<void()> onCreateBox;
    std::function<void()> onMapFolder;
    std::function<void()> onClearCaches;
    std::function<std::wstring()> onGetCacheSummary;
    std::function<std::vector<BoxSummary>()> onGetBoxes;
    std::function<void(const std::wstring& boxId, bool hidden)> onSetBoxHidden;
    std::function<void(bool active)> onModalStateChanged;
    std::function<void()> onClosed;
};

class SettingsWindow {
public:
    SettingsWindow(const AppSettings& settings, SharedD2D* d2d, SettingsWindowCallbacks callbacks);
    ~SettingsWindow();

    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    bool CreateAndShow(HINSTANCE hInstance, HWND ownerHwnd = nullptr);
    void Close();
    void BringToFront();
    void SyncSettings(const AppSettings& settings);
    void SyncBoxes(const std::vector<BoxSummary>& boxes);
    bool IsOpen() const { return hwnd_ != nullptr && IsWindow(hwnd_); }
    HWND GetHwnd() const { return hwnd_; }

    static bool RegisterWindowClass(HINSTANCE hInstance);
    static constexpr const wchar_t* kWindowClassName = L"DeskBoxLite_SettingsWndClass";

private:
    enum class NavPage : int {
        General = 0,
        Appearance = 1,
        Interaction = 2,
        Files = 3,
        Count = 4
    };

    enum class RowKind : int {
        SectionHeader,
        Toggle,
        Dropdown,
        Slider,
        Buttons,
        Hotkey,
        Swatches,
        Metric
    };

    enum class ItemId : int {
        None = 0,
        AutoStart,
        AutoStartSilent,
        TrayIconStyle,
        MemoryUsage,
        PerformanceMode,
        MaintenanceActions,
        ThemeMode,
        Material,
        Opacity,
        CornerStyle,
        ShowBorder,
        ShowHeaderActions,
        AccentColorMode,
        AccentSwatches,
        Hotkey,
        DesktopDoubleClick,
        LayerMode,
        DynamicZOrder,
        AnimEffect,
        SlideDirection,
        AnimSpeed,
        PreviewAnimation,
        SnapEnabled,
        SnapSpacing,
        StorageRoot,
        CreateOrMap,
        ShowImageThumbnails,
        ShowFileExtensions,
        OpenOnSingleClick,
        ItemSpacing,
        DropAction,
        BoxVisibilityItem
    };

    enum class IconKind : int {
        None = 0,
        Flag,
        Moon,
        Tray,
        Palette,
        Layers,
        Droplet,
        Corner,
        Border,
        Keyboard,
        GridLayer,
        Sparkle,
        Direction,
        Speed,
        Play,
        Magnet,
        Folder,
        Plus,
        Image,
        Tag,
        CopyMove,
        Memory,
        Clean
    };

    struct RowModel {
        RowKind kind = RowKind::Toggle;
        ItemId id = ItemId::None;
        IconKind icon = IconKind::None;
        std::wstring boxId;
        std::wstring title;
        std::wstring desc;
        std::wstring valueText;
        std::wstring btn1Text;
        std::wstring btn2Text;
        std::wstring btn3Text;
        bool btn1Accent = false;
        bool toggleOn = false;
        int selectedIndex = 0;
        std::vector<std::wstring> options;
        int sliderMin = 0;
        int sliderMax = 100;
        int sliderValue = 0;
        bool enabled = true;
        bool stacked = false;
        float height = 62.0f;

        D2D1_RECT_F cardRect{};
        D2D1_RECT_F ctrl1Rect{};
        D2D1_RECT_F ctrl2Rect{};
        D2D1_RECT_F ctrl3Rect{};
        D2D1_RECT_F trackRect{};
        D2D1_RECT_F swatchRects[6]{};
    };

    struct ToggleAnim {
        ItemId id = ItemId::None;
        std::wstring boxId;
        float from = 0.0f;
        float to = 1.0f;
        uint64_t startMs = 0;
        uint64_t durationMs = 160;
    };

    // Win32 & lifecycle
    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    void ApplyWindowStyleAndBackdrop();
    void HandleDpiChanged(HWND hwnd, UINT newDpi, RECT* suggestedRect);

    // D2D surface management (SettingsRender.cpp)
    bool EnsureRenderTarget(int w, int h);
    void DiscardRenderTarget();
    void EnsureTextFormats();
    void ReleaseTextFormats();
    void Render(HDC targetHdc);

    // Rendering helpers (SettingsRender.cpp)
    void DrawShell(float clientW, float clientH, bool isDark);
    void DrawRows(float clientW, bool isDark);
    void DrawRowCard(RowModel& row, bool isDark);
    void DrawToggleControl(const D2D1_RECT_F& r, float progress, bool isDark, bool hovered, bool pressed, bool enabled);
    void DrawDropdownControl(const D2D1_RECT_F& r, const std::wstring& text, bool isDark, bool hovered, bool open, bool enabled);
    void DrawButtonControl(const D2D1_RECT_F& r, const std::wstring& text, bool accent, bool isDark, bool hovered, bool pressed, bool enabled);
    void DrawSliderControl(const RowModel& row, bool isDark);
    void DrawSwatchesControl(const RowModel& row, bool isDark);
    void DrawDropdownFlyout(bool isDark);
    void DrawCollapsedNavTooltip(bool isDark);
    void DrawModalDialog(bool isDark);
    void DrawNavIcon(int navIndex, const D2D1_RECT_F& r, bool selected);
    void DrawItemIcon(IconKind kind, const D2D1_RECT_F& r, bool isDark, bool enabled);
    void DrawText(const std::wstring& text, IDWriteTextFormat* fmt, const D2D1_RECT_F& r, const D2D1_COLOR_F& color);
    float MeasureTextWidth(const std::wstring& text, IDWriteTextFormat* fmt) const;
    D2D1_COLOR_F AccentColor(float alpha = 1.0f, float lighten = 0.0f) const;
    D2D1_COLOR_F TextPrimary(bool isDark, float alpha = 1.0f) const;
    D2D1_COLOR_F TextSecondary(bool isDark) const;
    D2D1_COLOR_F CardFill(bool isDark) const;
    D2D1_COLOR_F ControlFill(bool isDark, int state) const;
    D2D1_COLOR_F StrokeColor(bool isDark, float stronger = 1.0f) const;
    void FillRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& color);
    void StrokeRound(const D2D1_RECT_F& r, float radius, const D2D1_COLOR_F& color, float width = 1.0f);

    // View model & layout (SettingsWindow.cpp)
    void RebuildRows(bool resetScroll = false);
    void LayoutRows();
    void EnsureLayout();
    void BuildRowsForPage(NavPage page, std::vector<RowModel>& out);
    RowModel MakeRow(ItemId id) const;
    bool UpdateMemoryText();
    void StartToggleAnim(ItemId id, bool on, const std::wstring& boxId = L"");
    void EnsureAnimTimer();
    void StepAnimations();
    float GetToggleVisualProgress(ItemId id, bool actualOn, const std::wstring& boxId = L"") const;

    // Input & interaction (SettingsWindow.cpp)
    void OnMouseMove(int px, int py);
    void OnMouseLeave();
    void OnLButtonDown(int px, int py, WPARAM keys);
    void OnLButtonUp(int px, int py);
    void OnMouseWheel(int delta, int px, int py);
    void OnKeyDown(WPARAM vk, bool sysKey, UINT mods);
    void HandleHotkeyKey(WPARAM vk, UINT mods);
    void UpdateCursorForPoint(int px, int py);
    void OpenDropdownForRow(const RowModel& row);
    void CloseDropdown();
    void CommitDropdownSelection(int optionIndex);
    void OpenResetDialog();
    void CloseDialog();
    void ConfirmDialogPrimary();
    void ActivatePrimaryOfRow(RowModel& row);
    void HandleToggleClick(RowModel& row);
    void HandleButtonSlotClick(ItemId id, int slot);
    void HandleHotkeySlotClick(int slot);
    void ApplySliderValue(RowModel& row, int newValue);
    void SetSliderFromPoint(RowModel& row, float dipX);
    void MaybeApplySelfAppearanceThrottled();
    void NotifySettingsChanged();
    void ApplySelfAppearance();
    void SetHotkeyRecording(bool recording, bool restorePrevious = true);
    void InstallHotkeyHook();
    void UninstallHotkeyHook();
    static LRESULT CALLBACK HotkeyHookProc(int nCode, WPARAM wp, LPARAM lp);
    void FocusAdjacentRow(int delta);
    void ActivateFocusedRow();
    void InvalidateDipRect(const D2D1_RECT_F& r);

    int S(float dip) const { return MulDiv(static_cast<int>(dip + 0.5f), static_cast<int>(dpi_), 96); }
    float ToDip(int px) const { return static_cast<float>(px) * 96.0f / static_cast<float>(dpi_ > 0 ? dpi_ : 96); }

    static bool PtIn(const D2D1_RECT_F& r, float x, float y) {
        return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
    }
    static D2D1_RECT_F EmptyRect() { return D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f); }
    static float RgbToHue(uint32_t rgb);
    static uint32_t HsvToRgb(float h, float s, float v);

    D2D1_RECT_F HamburgerRect() const { return D2D1::RectF(10.0f, 52.0f, 46.0f, 86.0f); }
    D2D1_RECT_F NavItemRect(int i) const {
        const float top = 100.0f + static_cast<float>(i) * 44.0f;
        return navExpanded_ ? D2D1::RectF(10.0f, top, kExpandedNavW - 10.0f, top + 38.0f)
                            : D2D1::RectF(10.0f, top, kCompactNavW - 10.0f, top + 38.0f);
    }
    D2D1_RECT_F CaptionButtonRect(int btn, float clientWDip) const {
        const float r = clientWDip - static_cast<float>(4 - btn) * kCaptionBtnW;
        return D2D1::RectF(r, 0.0f, r + kCaptionBtnW, kTitleBarH);
    }
    D2D1_RECT_F MemoryFooterRect(float clientHDip) const {
        return D2D1::RectF(16.0f, clientHDip - 34.0f, kExpandedNavW - 12.0f, clientHDip - 10.0f);
    }

    // Constants (DIP)
    static constexpr float kTitleBarH = 46.0f;
    static constexpr float kCaptionBtnW = 46.0f;
    static constexpr float kExpandedNavW = 208.0f;
    static constexpr float kCompactNavW = 56.0f;
    static constexpr float kContentTopInset = 108.0f;
    static constexpr float kCardGap = 4.0f;
    static constexpr float kDefaultWindowWDip = 840.0f;
    static constexpr float kDefaultWindowHDip = 624.0f;
    static constexpr float kMinWindowWDip = 700.0f;
    static constexpr float kMinWindowHDip = 480.0f;

    static constexpr UINT_PTR kTimerMemory = 4001;
    static constexpr UINT_PTR kTimerAnim = 4002;
    static constexpr UINT kMsgRecordedKey = WM_APP + 51;

    static HHOOK hotkeyHook_;
    static HWND recordingHwnd_;
    static SettingsWindow* recordingOwner_;
    static UINT hookHeldModsMask_;

    AppSettings settings_;
    SharedD2D* d2d_ = nullptr;
    SettingsWindowCallbacks callbacks_;

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;
    bool isDark_ = false;
    bool closedNotified_ = false;

    // Graphics
    ID2D1DCRenderTarget* rt_ = nullptr;
    ID2D1SolidColorBrush* brush_ = nullptr;
    ID2D1LinearGradientBrush* navGrad_[4] = {};
    HDC memDc_ = nullptr;
    HBITMAP memBmp_ = nullptr;
    HBITMAP memOldBmp_ = nullptr;
    int memW_ = 0;
    int memH_ = 0;

    IDWriteTextFormat* fmtPageTitle_ = nullptr;
    IDWriteTextFormat* fmtSection_ = nullptr;
    IDWriteTextFormat* fmtCardTitle_ = nullptr;
    IDWriteTextFormat* fmtHeroTitle_ = nullptr;
    IDWriteTextFormat* fmtCardDesc_ = nullptr;
    IDWriteTextFormat* fmtCardDescWrap_ = nullptr;
    IDWriteTextFormat* fmtControl_ = nullptr;
    IDWriteTextFormat* fmtButton_ = nullptr;
    IDWriteTextFormat* fmtNav_ = nullptr;
    IDWriteTextFormat* fmtBadge_ = nullptr;
    IDWriteTextFormat* fmtMetric_ = nullptr;

    // Navigation & view state
    NavPage page_ = NavPage::General;
    bool navExpanded_ = true;
    std::vector<RowModel> rows_;
    float scrollOffset_ = 0.0f;
    float maxScroll_ = 0.0f;
    bool layoutDirty_ = true;
    bool hasScrollbar_ = false;
    D2D1_RECT_F scrollbarTrackRect_{};
    D2D1_RECT_F scrollbarThumbRect_{};

    // Pointer / hover / focus
    int hoveredNav_ = -1;
    int pressedNav_ = -1;
    bool hamburgerHovered_ = false;
    bool hamburgerPressed_ = false;
    int hoveredCaptionBtn_ = 0; // 0 none, 1 min, 2 max, 3 close
    int pressedCaptionBtn_ = 0;
    int hoveredRowIndex_ = -1;
    int hoveredSlot_ = 0; // 0 card body, 1 ctrl1, 2 ctrl2, 3 ctrl3, 4 track, 5 swatches
    int hoveredSubIndex_ = -1;
    int pressedRowIndex_ = -1;
    int pressedSlot_ = 0;
    int pressedSwatchIndex_ = -2;
    int focusedRowIndex_ = -1;
    bool scrollbarHovered_ = false;
    bool draggingScrollbar_ = false;
    float scrollbarDragOffset_ = 0.0f;

    // Dropdown state
    bool dropdownOpen_ = false;
    ItemId dropdownItemId_ = ItemId::None;
    int dropdownHighlight_ = 0;
    int dropdownHoverIndex_ = -1;
    D2D1_RECT_F dropdownAnchor_{};
    D2D1_RECT_F dropdownPopupRect_{};
    std::vector<std::wstring> dropdownOptions_;

    // Hotkey recording
    bool recordingHotkey_ = false;
    bool hotkeyError_ = false;
    UINT recordingLiveMods_ = 0;
    std::wstring hotkeyStatusText_;

    // Slider / hue drag
    bool draggingSlider_ = false;
    ItemId draggingSliderId_ = ItemId::None;
    int draggingHue_ = -1;
    float customHue_ = 207.0f;
    uint64_t lastDragBackdropMs_ = 0;

    // Cached system appearance for filtering unrelated WM_SETTINGCHANGE broadcasts
    bool lastSystemDark_ = false;
    uint32_t lastSystemAccent_ = 0;

    // Reset confirm modal dialog
    bool dialogOpen_ = false;
    D2D1_RECT_F dialogRect_{};
    D2D1_RECT_F dialogBtnPrimary_{};
    D2D1_RECT_F dialogBtnSecondary_{};
    bool dialogHoverPrimary_ = false;
    bool dialogHoverSecondary_ = false;
    int dialogPressedBtn_ = 0;
    int dialogFocusedBtn_ = 2; // 1 = reset primary, 2 = cancel secondary (MB_DEFBUTTON2)

    // Animations & live metrics
    std::vector<BoxSummary> boxes_;
    std::vector<ToggleAnim> toggleAnims_;
    uint64_t pageAnimStartMs_ = 0;
    std::wstring memoryValueText_;
};

} // namespace dbl::ui
