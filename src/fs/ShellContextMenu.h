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
    bool ShowForPaths(
        HWND owner,
        const std::vector<std::wstring>& paths,
        POINT screenPt,
        bool* outLikelyLaunchedExternal,
        bool forceExtendedVerbs,
        HANDLE readyEvent);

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

// Isolated out-of-process Explorer context menu host (`--shell-menu`).
// Exit codes: 0 = cancelled, 1 = invoked (likely external launch), 2 = invoked (non-launch), 3 = failed.
int RunShellContextMenuHelperProcess(HINSTANCE hInstance, int argc, LPWSTR* argv);

// Properly quotes a command-line argument for Windows CommandLineToArgvW parsing.
std::wstring QuoteShellMenuArg(const std::wstring& arg);

} // namespace dbl::fs
