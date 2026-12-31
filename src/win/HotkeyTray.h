#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <functional>
#include <string>

#include "core/Types.h"

namespace dbl::win {

class HotkeyTray {
public:
    static constexpr int kHotkeyId = 1;
    static constexpr UINT kTrayIconId = 1;

    struct Callbacks {
        std::function<void()> onHotkey;
        std::function<void()> onToggleBoxes;
        std::function<void()> onTrayRightClickStart;
        std::function<void(POINT screenPt)> onTrayContextMenu;
        std::function<void(UINT_PTR timerId)> onTimer;
        std::function<void()> onSingleInstanceWake;
        std::function<void()> onSystemThemeChanged;
        std::function<void(UINT msg, WPARAM wp, LPARAM lp)> onCustomMessage;
    };

    HotkeyTray();
    ~HotkeyTray();

    HotkeyTray(const HotkeyTray&) = delete;
    HotkeyTray& operator=(const HotkeyTray&) = delete;

    // Creates the hidden message host window (DeskBoxLite_HostWndClass) and adds the system tray icon.
    bool Create(HINSTANCE hInstance, HICON trayIcon, const std::wstring& tooltip, Callbacks callbacks);
    void Destroy();

    // Registers or updates the global hotkey (MOD_NOREPEAT applied automatically).
    // Passing vk == 0 unregisters the hotkey and returns true.
    bool SetHotkey(const HotkeyConfig& hk, std::wstring* outError = nullptr);
    void UnregisterHotkey();
    bool IsHotkeyRegistered() const;
    HotkeyConfig GetHotkey() const;

    void UpdateTooltip(const std::wstring& tooltip);
    void SetIcon(HICON icon, bool takeOwnership);
    HICON GetIcon() const { return trayIcon_; }
    void ShowBalloon(const std::wstring& title, const std::wstring& message, bool isWarning = false);
    void SetOnTrayRightClickCancel(std::function<void()> cb);

    HWND GetHostHwnd() const;

private:
    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    bool AddTrayIcon();
    void RemoveTrayIcon();
    static void CopyWideTruncated(wchar_t* dest, size_t destCount, const std::wstring& src);

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    HICON trayIcon_ = nullptr;
    bool ownsIcon_ = false;
    bool trayAdded_ = false;
    bool hotkeyRegistered_ = false;
    bool rightButtonDown_ = false;
    bool contextMenuInFlight_ = false;
    uint64_t lastRightClickMs_ = 0;
    uint64_t lastMenuCloseMs_ = 0;
    UINT taskbarCreatedMsg_ = 0;
    HotkeyConfig currentHotkey_{};
    std::wstring tooltip_;
    Callbacks callbacks_;
    std::function<void()> onTrayRightClickCancel_;
};

} // namespace dbl::win
