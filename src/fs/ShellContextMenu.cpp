#include "fs/ShellContextMenu.h"

#include <objbase.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <cstdlib>
#include <cwctype>

#include "fs/FileOperations.h"
#include "win/Backdrop.h"

namespace dbl::fs {
namespace {

constexpr UINT kCmdFirst = 1;
constexpr UINT kCmdLast = 0x7FFF;

bool IsNonLaunchVerb(const std::wstring& lowerVerb) {
    return lowerVerb == L"cut" ||
           lowerVerb == L"copy" ||
           lowerVerb == L"delete" ||
           lowerVerb == L"rename" ||
           lowerVerb == L"link" ||
           lowerVerb == L"paste" ||
           lowerVerb == L"copyaspath" ||
           lowerVerb == L"pintohome" ||
           lowerVerb == L"pintostartscreen" ||
           lowerVerb == L"pin" ||
           lowerVerb == L"unpin" ||
           lowerVerb == L"removefromhome";
}

std::wstring ToLowerVerb(const wchar_t* s) {
    std::wstring out;
    if (!s) return out;
    for (const wchar_t* p = s; *p != L'\0'; ++p) {
        out.push_back(static_cast<wchar_t>(std::towlower(*p)));
    }
    return out;
}

struct PidlGuard {
    PIDLIST_ABSOLUTE pidl = nullptr;
    PidlGuard() = default;
    explicit PidlGuard(PIDLIST_ABSOLUTE p) : pidl(p) {}
    ~PidlGuard() {
        if (pidl) {
            CoTaskMemFree(pidl);
        }
    }
    PidlGuard(const PidlGuard&) = delete;
    PidlGuard& operator=(const PidlGuard&) = delete;
    PidlGuard(PidlGuard&& other) noexcept : pidl(other.pidl) { other.pidl = nullptr; }
};

template <typename T>
struct ComRelease {
    T* ptr = nullptr;
    ~ComRelease() {
        if (ptr) {
            ptr->Release();
        }
    }
    T** operator&() { return &ptr; }
    T* operator->() const { return ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

} // namespace

ShellContextMenu::~ShellContextMenu() {
    ReleaseInterfaces();
}

void ShellContextMenu::ReleaseInterfaces() {
    if (cm3_) {
        cm3_->Release();
        cm3_ = nullptr;
    }
    if (cm2_) {
        cm2_->Release();
        cm2_ = nullptr;
    }
    active_ = false;
}

bool ShellContextMenu::ShowForPaths(
    HWND owner,
    const std::vector<std::wstring>& paths,
    POINT screenPt) {
    return ShowForPaths(owner, paths, screenPt, nullptr);
}

bool ShellContextMenu::ShowForPaths(
    HWND owner,
    const std::vector<std::wstring>& paths,
    POINT screenPt,
    bool* outLikelyLaunchedExternal) {
    return ShowForPaths(owner, paths, screenPt, outLikelyLaunchedExternal, false, nullptr);
}

bool ShellContextMenu::ShowForPaths(
    HWND owner,
    const std::vector<std::wstring>& paths,
    POINT screenPt,
    bool* outLikelyLaunchedExternal,
    bool forceExtendedVerbs,
    HANDLE readyEvent) {
    if (outLikelyLaunchedExternal) {
        *outLikelyLaunchedExternal = false;
    }
    if (!owner || paths.empty()) {
        return false;
    }

    ReleaseInterfaces();

    struct ParsedItem {
        PidlGuard pidl;
        std::wstring path;
    };
    std::vector<ParsedItem> items;
    items.reserve(paths.size());
    for (const auto& raw : paths) {
        std::wstring norm = NormalizePath(raw);
        if (norm.empty()) {
            continue;
        }
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (SUCCEEDED(SHParseDisplayName(norm.c_str(), nullptr, &pidl, 0, nullptr)) && pidl) {
            items.push_back(ParsedItem{PidlGuard(pidl), std::move(norm)});
        }
    }
    if (items.empty()) {
        return false;
    }

    // Bind to parent folder of the first item.
    ComRelease<IShellFolder> parentFolder;
    PCUITEMID_CHILD firstChild = nullptr;
    HRESULT hr = SHBindToParent(
        items[0].pidl.pidl,
        IID_IShellFolder,
        reinterpret_cast<void**>(&parentFolder),
        &firstChild);
    if (FAILED(hr) || !parentFolder || !firstChild) {
        return false;
    }

    std::wstring firstParentDir = GetParentDirectory(items[0].path);
    std::vector<PCUITEMID_CHILD> childPidls;
    childPidls.reserve(items.size());
    childPidls.push_back(firstChild);

    // Add remaining items that share the same parent folder.
    for (size_t i = 1; i < items.size(); ++i) {
        ComRelease<IShellFolder> otherParent;
        PCUITEMID_CHILD child = nullptr;
        if (SUCCEEDED(SHBindToParent(
                items[i].pidl.pidl,
                IID_IShellFolder,
                reinterpret_cast<void**>(&otherParent),
                &child)) &&
            child) {
            if (ArePathsEqual(GetParentDirectory(items[i].path), firstParentDir)) {
                childPidls.push_back(child);
            }
        }
    }

    ComRelease<IContextMenu> contextMenu;
    hr = parentFolder->GetUIObjectOf(
        owner,
        static_cast<UINT>(childPidls.size()),
        childPidls.data(),
        IID_IContextMenu,
        nullptr,
        reinterpret_cast<void**>(&contextMenu));
    if (FAILED(hr) || !contextMenu) {
        return false;
    }

    contextMenu->QueryInterface(IID_IContextMenu2, reinterpret_cast<void**>(&cm2_));
    contextMenu->QueryInterface(IID_IContextMenu3, reinterpret_cast<void**>(&cm3_));

    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) {
        ReleaseInterfaces();
        return false;
    }

    UINT flags = CMF_NORMAL | CMF_EXPLORE;
    if (forceExtendedVerbs || (GetKeyState(VK_SHIFT) & 0x8000) != 0) {
        flags |= CMF_EXTENDEDVERBS;
    }

    hr = contextMenu->QueryContextMenu(hMenu, 0, kCmdFirst, kCmdLast, flags);
    if (FAILED(hr)) {
        DestroyMenu(hMenu);
        ReleaseInterfaces();
        return false;
    }

    if (readyEvent) {
        SetEvent(readyEvent);
    }
    SetForegroundWindow(owner);

    active_ = true;
    UINT cmd = static_cast<UINT>(TrackPopupMenuEx(
        hMenu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON,
        screenPt.x,
        screenPt.y,
        owner,
        nullptr));
    active_ = false;
    PostMessageW(owner, WM_NULL, 0, 0);

    bool invoked = false;
    if (cmd >= kCmdFirst && cmd <= kCmdLast) {
        wchar_t verbBuf[128]{};
        bool hasVerb = SUCCEEDED(contextMenu->GetCommandString(
            cmd - kCmdFirst,
            GCS_VERBW,
            nullptr,
            reinterpret_cast<LPSTR>(verbBuf),
            static_cast<UINT>(sizeof(verbBuf) / sizeof(verbBuf[0]))));
        const std::wstring lowerVerb = hasVerb ? ToLowerVerb(verbBuf) : std::wstring{};

        CMINVOKECOMMANDINFOEX ici{};
        ici.cbSize = sizeof(ici);
        ici.fMask = CMIC_MASK_UNICODE | CMIC_MASK_PTINVOKE;
        if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) {
            ici.fMask |= CMIC_MASK_SHIFT_DOWN;
        }
        if ((GetKeyState(VK_CONTROL) & 0x8000) != 0) {
            ici.fMask |= CMIC_MASK_CONTROL_DOWN;
        }
        ici.hwnd = owner;
        ici.lpVerb = MAKEINTRESOURCEA(cmd - kCmdFirst);
        ici.lpVerbW = MAKEINTRESOURCEW(cmd - kCmdFirst);
        ici.nShow = SW_SHOWNORMAL;
        ici.ptInvoke = screenPt;

        invoked = SUCCEEDED(contextMenu->InvokeCommand(reinterpret_cast<CMINVOKECOMMANDINFO*>(&ici)));
        if (invoked && outLikelyLaunchedExternal) {
            *outLikelyLaunchedExternal = lowerVerb.empty() || !IsNonLaunchVerb(lowerVerb);
        }
    }

    DestroyMenu(hMenu);
    ReleaseInterfaces();
    return invoked;
}

bool ShellContextMenu::HandleWindowMessage(
    HWND hwnd,
    UINT msg,
    WPARAM wParam,
    LPARAM lParam,
    LRESULT* outResult) {
    (void)hwnd;
    if (!active_) {
        return false;
    }

    if (msg != WM_INITMENUPOPUP &&
        msg != WM_DRAWITEM &&
        msg != WM_MEASUREITEM &&
        msg != WM_MENUCHAR) {
        return false;
    }

    if (cm3_) {
        LRESULT res = 0;
        if (SUCCEEDED(cm3_->HandleMenuMsg2(msg, wParam, lParam, &res))) {
            if (outResult) {
                *outResult = (msg == WM_MENUCHAR) ? res : (msg == WM_INITMENUPOPUP ? 0 : TRUE);
            }
            return true;
        }
    }

    if (cm2_ && msg != WM_MENUCHAR) {
        if (SUCCEEDED(cm2_->HandleMenuMsg(msg, wParam, lParam))) {
            if (outResult) {
                *outResult = (msg == WM_INITMENUPOPUP) ? 0 : TRUE;
            }
            return true;
        }
    }

    return false;
}

namespace {

constexpr wchar_t kHelperClassName[] = L"DeskBoxLite_ShellMenuHelperWnd";
ShellContextMenu* g_helperMenu = nullptr;

LRESULT CALLBACK HelperWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_helperMenu && g_helperMenu->IsActive() &&
        (msg == WM_INITMENUPOPUP || msg == WM_DRAWITEM || msg == WM_MEASUREITEM || msg == WM_MENUCHAR)) {
        LRESULT res = 0;
        if (g_helperMenu->HandleWindowMessage(hwnd, msg, wp, lp, &res)) {
            return res;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

std::wstring QuoteShellMenuArg(const std::wstring& arg) {
    if (arg.empty()) {
        return L"\"\"";
    }
    bool needQuotes = false;
    for (wchar_t ch : arg) {
        if (ch == L' ' || ch == L'\t' || ch == L'\"') {
            needQuotes = true;
            break;
        }
    }
    if (!needQuotes) {
        return arg;
    }
    std::wstring out;
    out.push_back(L'\"');
    size_t backslashes = 0;
    for (wchar_t ch : arg) {
        if (ch == L'\\') {
            ++backslashes;
        } else if (ch == L'\"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'\"');
            backslashes = 0;
        } else {
            out.append(backslashes, L'\\');
            backslashes = 0;
            out.push_back(ch);
        }
    }
    out.append(backslashes * 2, L'\\');
    out.push_back(L'\"');
    return out;
}

int RunShellContextMenuHelperProcess(HINSTANCE hInstance, int argc, LPWSTR* argv) {
    // Suppress Windows crash dialogs inside this disposable helper if a 3rd-party shell extension faults.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);

    POINT screenPt{0, 0};
    std::wstring eventName;
    bool isDark = true;
    bool extended = false;
    bool afterSep = false;
    std::vector<std::wstring> paths;

    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        if (afterSep) {
            paths.push_back(std::move(arg));
            continue;
        }
        if (arg == L"--") {
            afterSep = true;
        } else if (_wcsicmp(arg.c_str(), L"--x") == 0 && i + 1 < argc) {
            screenPt.x = _wtoi(argv[++i]);
        } else if (_wcsicmp(arg.c_str(), L"--y") == 0 && i + 1 < argc) {
            screenPt.y = _wtoi(argv[++i]);
        } else if (_wcsicmp(arg.c_str(), L"--event") == 0 && i + 1 < argc) {
            eventName = argv[++i];
        } else if (_wcsicmp(arg.c_str(), L"--dark") == 0) {
            isDark = true;
        } else if (_wcsicmp(arg.c_str(), L"--light") == 0) {
            isDark = false;
        } else if (_wcsicmp(arg.c_str(), L"--extended") == 0) {
            extended = true;
        }
    }

    if (paths.empty()) {
        return 3;
    }

    HRESULT oleHr = OleInitialize(nullptr);
    if (FAILED(oleHr)) {
        return 3;
    }

    dbl::win::ApplyAppMenuTheme(isDark ? ThemeMode::Dark : ThemeMode::Light);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &HelperWndProc;
    wc.hInstance = hInstance;
    wc.lpszClassName = kHelperClassName;
    RegisterClassExW(&wc);

    HWND helper = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        kHelperClassName,
        L"",
        WS_POPUP,
        screenPt.x,
        screenPt.y,
        1,
        1,
        nullptr,
        nullptr,
        hInstance,
        nullptr);
    if (!helper) {
        OleUninitialize();
        return 3;
    }

    dbl::win::ApplyWindowTheme(helper, isDark);
    ShowWindow(helper, SW_SHOWNA);
    SetForegroundWindow(helper);

    HANDLE readyEvent = nullptr;
    if (!eventName.empty()) {
        readyEvent = OpenEventW(EVENT_MODIFY_STATE, FALSE, eventName.c_str());
    }

    ShellContextMenu menu;
    g_helperMenu = &menu;
    bool likelyLaunched = false;
    bool invoked = menu.ShowForPaths(helper, paths, screenPt, &likelyLaunched, extended, readyEvent);
    g_helperMenu = nullptr;

    if (readyEvent) {
        CloseHandle(readyEvent);
    }
    DestroyWindow(helper);
    UnregisterClassW(kHelperClassName, hInstance);
    OleUninitialize();

    if (!invoked) {
        return 0;
    }
    return likelyLaunched ? 1 : 2;
}

} // namespace dbl::fs
