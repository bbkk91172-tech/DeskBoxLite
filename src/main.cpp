#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#include <ole2.h>
#include <shellapi.h>

#include <cstdlib>
#include <string>

#include "app/AppController.h"
#include "core/Types.h"
#include "fs/ShellContextMenu.h"

namespace {

dbl::app::AppController::LaunchOptions ParseCommandLine() {
    dbl::app::AppController::LaunchOptions opts{};
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return opts;

    for (int i = 1; i < argc; ++i) {
        std::wstring arg = argv[i];
        if (_wcsicmp(arg.c_str(), L"--startup") == 0) {
            opts.silentStartup = true;
        } else if (_wcsicmp(arg.c_str(), L"--data-dir") == 0 && i + 1 < argc) {
            opts.dataDirOverride = argv[++i];
        } else if (_wcsicmp(arg.c_str(), L"--smoke-test-ms") == 0 && i + 1 < argc) {
            opts.smokeTestMs = _wtoi(argv[++i]);
        } else if (_wcsicmp(arg.c_str(), L"--open-settings") == 0) {
            opts.openSettingsOnStart = true;
        }
    }

    LocalFree(argv);
    return opts;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE /*hPrevInstance*/, LPWSTR /*lpCmdLine*/, int /*nCmdShow*/) {
    // Fast path for isolated out-of-process Explorer context menu helper (`--shell-menu`).
    {
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        if (argv) {
            bool isShellMenuHelper = false;
            for (int i = 1; i < argc; ++i) {
                if (_wcsicmp(argv[i], L"--shell-menu") == 0) {
                    isShellMenuHelper = true;
                    break;
                }
            }
            if (isShellMenuHelper) {
                int rc = dbl::fs::RunShellContextMenuHelperProcess(hInstance, argc, argv);
                LocalFree(argv);
                return rc;
            }
            LocalFree(argv);
        }
    }

    auto opts = ParseCommandLine();

    // Single-instance mutex (scoped to Local\DeskBoxLite_SingleInstance_Mutex)
    // Skip blocking when running isolated --smoke-test-ms with --data-dir so tests can run safely.
    HANDLE mutex = nullptr;
    bool bypassSingleInstance = (opts.smokeTestMs > 0 && !opts.dataDirOverride.empty());
    if (!bypassSingleInstance) {
        mutex = CreateMutexW(nullptr, TRUE, L"Local\\DeskBoxLite_SingleInstance_Mutex");
        if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
            HWND existingHost = FindWindowW(L"DeskBoxLite_HostWndClass", nullptr);
            if (existingHost) {
                PostMessageW(existingHost, dbl::WM_APP_SINGLE_INSTANCE_WAKE, 0, 0);
            }
            CloseHandle(mutex);
            return 0;
        }
    }

    HRESULT oleHr = OleInitialize(nullptr);
    if (FAILED(oleHr)) {
        if (mutex) CloseHandle(mutex);
        return 1;
    }

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_WIN95_CLASSES | ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    int exitCode = 0;
    {
        dbl::app::AppController app;
        if (app.Initialize(hInstance, opts)) {
            exitCode = app.RunMessageLoop();
        } else {
            exitCode = 1;
        }
        app.Shutdown();
    }

    OleUninitialize();
    if (mutex) {
        CloseHandle(mutex);
    }
    return exitCode;
}
