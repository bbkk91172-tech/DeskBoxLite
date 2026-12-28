#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "core/Types.h"

namespace dbl::ui {

class SharedD2D;

struct FluentMenuItem {
    UINT id = 0;
    std::wstring text;
    std::wstring shortcut;
    std::wstring glyph; // Segoe Fluent Icons / MDL2 Assets codepoint (optional)
    bool separator = false;
    bool enabled = true;
    bool checked = false;
    bool radio = false;
    bool isDefault = false;
    bool destructive = false;
    std::vector<FluentMenuItem> submenu;

    static FluentMenuItem Separator() {
        FluentMenuItem it{};
        it.separator = true;
        return it;
    }

    static FluentMenuItem Action(UINT cmdId,
                                 std::wstring label,
                                 std::wstring iconGlyph = L"",
                                 std::wstring shortcutHint = L"",
                                 bool isEnabled = true,
                                 bool isDefaultItem = false,
                                 bool isDestructive = false) {
        FluentMenuItem it{};
        it.id = cmdId;
        it.text = std::move(label);
        it.glyph = std::move(iconGlyph);
        it.shortcut = std::move(shortcutHint);
        it.enabled = isEnabled;
        it.isDefault = isDefaultItem;
        it.destructive = isDestructive;
        return it;
    }

    static FluentMenuItem Check(UINT cmdId,
                                std::wstring label,
                                bool isChecked,
                                std::wstring iconGlyph = L"",
                                bool isEnabled = true) {
        FluentMenuItem it{};
        it.id = cmdId;
        it.text = std::move(label);
        it.glyph = std::move(iconGlyph);
        it.checked = isChecked;
        it.enabled = isEnabled;
        return it;
    }

    static FluentMenuItem Radio(UINT cmdId,
                                std::wstring label,
                                bool isChecked,
                                std::wstring iconGlyph = L"",
                                bool isEnabled = true) {
        FluentMenuItem it{};
        it.id = cmdId;
        it.text = std::move(label);
        it.glyph = std::move(iconGlyph);
        it.checked = isChecked;
        it.radio = true;
        it.enabled = isEnabled;
        return it;
    }

    static FluentMenuItem Submenu(std::wstring label,
                                  std::vector<FluentMenuItem> children,
                                  std::wstring iconGlyph = L"") {
        FluentMenuItem it{};
        it.text = std::move(label);
        it.glyph = std::move(iconGlyph);
        it.submenu = std::move(children);
        return it;
    }
};

struct FluentMenuOptions {
    bool isDark = true;
    uint32_t accentRgb = 0x0078D4u;
    BackdropMaterial material = BackdropMaterial::Acrylic;
    uint8_t opacity = 225;
    bool alignBottom = false; // True for tray menu opening upward from taskbar
};

// Displays a modern, DeskBox-style Direct2D + Acrylic fluent popup menu at screenPt.
// Zero resident memory: all windows, render targets, and fonts are released before returning.
// Returns the invoked command ID, or 0 if dismissed.
UINT ShowFluentPopupMenu(
    HWND ownerHwnd,
    SharedD2D* d2d,
    const std::vector<FluentMenuItem>& items,
    POINT screenPt,
    const FluentMenuOptions& options);

// Optional zero-cost cleanup: unregisters the popup window class when no menu is active.
// ShowFluentPopupMenu already releases all HWNDs, timers, render targets, brushes, and fonts on dismiss.
void CleanupFluentPopupMenuResources();

} // namespace dbl::ui
