#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <vector>

struct IContextMenu2;
struct IContextMenu3;

namespace dbl::fs {

class ShellContextMenu {
public:
    ShellContextMenu() = default;
    ~ShellContextMenu();

    ShellContextMenu(const ShellContextMenu&) = delete;
    ShellContextMenu& operator=(const ShellContextMenu&) = delete;

    bool ShowForPaths(HWND owner, const std::vector<std::wstring>& paths, POINT screenPt);
    bool ShowForPaths(
        HWND owner,
        const std::vector<std::wstring>& paths,
        POINT screenPt,
        bool* outLikelyLaunchedExternal);

    // Forward WM_INITMENUPOPUP, WM_DRAWITEM, WM_MEASUREITEM, WM_MENUCHAR from owner WndProc.
    bool HandleWindowMessage(
        HWND hwnd,
        UINT msg,
        WPARAM wParam,
        LPARAM lParam,
        LRESULT* outResult);

    bool IsActive() const { return active_; }

private:
    void ReleaseInterfaces();

    IContextMenu2* cm2_ = nullptr;
    IContextMenu3* cm3_ = nullptr;
    bool active_ = false;
};

} // namespace dbl::fs
