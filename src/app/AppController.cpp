#include "app/AppController.h"

#include <psapi.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "core/AutoStart.h"
#include "fs/FileOperations.h"
#include "ui/FluentPopupMenu.h"
#include "win/Backdrop.h"
#include "win/DesktopLayer.h"

namespace dbl::app {

namespace {

enum TrayMenuCmd : UINT {
    kTrayToggle = 5001,
    kTrayCreateBox = 5002,
    kTrayMapFolder = 5003,
    kTrayModeDesktop = 5004,
    kTrayModeQuick = 5005,
    kTraySettings = 5006,
    kTrayAutoStart = 5007,
    kTrayExit = 5008,
    kTrayLockAll = 5009,
    kTrayDynamicZOrder = 5010,
    kTrayDesktopDblClick = 5011,
};

} // namespace

AppController::AppController() = default;

AppController::~AppController() {
    Shutdown();
}

bool AppController::EnsureDirectoryRecursive(const std::wstring& path) {
    if (path.empty()) return false;
    std::wstring norm = dbl::fs::NormalizePath(path);
    if (norm.empty()) return false;

    DWORD attrs = GetFileAttributesW(norm.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return true;
    }

    std::wstring parent = dbl::fs::GetParentDirectory(norm);
    if (!parent.empty() && !dbl::fs::ArePathsEqual(parent, norm)) {
        EnsureDirectoryRecursive(parent);
    }

    if (CreateDirectoryW(norm.c_str(), nullptr)) {
        return true;
    }
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

bool AppController::Initialize(HINSTANCE hInstance, const LaunchOptions& options) {
    hInstance_ = hInstance;
    options_ = options;

    if (!options_.dataDirOverride.empty()) {
        SetDataDirectoryOverride(options_.dataDirOverride);
    }

    configStore_ = std::make_unique<ConfigStore>();
    configStore_->EnsureDataDirectory();
    settings_ = configStore_->LoadSettings();
    boxConfigs_ = configStore_->LoadBoxes();
    dbl::win::ApplyAppMenuTheme(settings_.themeMode);

    EnsureDefaultBoxIfNeeded();

    if (!sharedD2D_.Initialize()) {
        return false;
    }

    appIcon_ = LoadIconW(hInstance, MAKEINTRESOURCEW(101));

    dbl::win::HotkeyTray::Callbacks trayCb{};
    trayCb.onHotkey = [this]() { ToggleBoxes(false); };
    trayCb.onToggleBoxes = [this]() { ToggleBoxes(true); };
    trayCb.onTrayRightClickStart = [this]() {
        if (HWND host = hotkeyTray_.GetHostHwnd()) {
            KillTimer(host, kTimerBlurCheck);
        }
        trayRightClickGuardUntilMs_ = GetTickCount64() + 1000;
    };
    trayCb.onTrayContextMenu = [this](POINT pt) { ShowTrayMenu(pt); };
    trayCb.onTimer = [this](UINT_PTR id) { HandleTimer(id); };
    trayCb.onSingleInstanceWake = [this]() {
        if (!boxesVisible_ || !boxesRaised_) {
            ShowBoxesAnimated(true);
        } else {
            RaiseBoxesToForeground();
        }
    };
    trayCb.onCustomMessage = [this](UINT msg, WPARAM wp, LPARAM lp) {
        HandleCustomMessage(msg, wp, lp);
    };

    if (!hotkeyTray_.Create(hInstance, appIcon_, L"DeskBoxLite", std::move(trayCb))) {
        return false;
    }
    dbl::win::ApplyWindowTheme(hotkeyTray_.GetHostHwnd(), ResolveIsDark(settings_.themeMode));

    animDriver_.SetHostHwnd(hotkeyTray_.GetHostHwnd());
    desktopDoubleClick_.Initialize(hotkeyTray_.GetHostHwnd(), [this]() {
        if (settings_.layerMode == LayerMode::QuickReveal &&
            (!boxesVisible_ || (animDriver_.IsAnimating() && !animDriver_.IsShowing())) &&
            lastDesktopBlurHideMs_ != 0 &&
            (GetTickCount64() - lastDesktopBlurHideMs_) <= static_cast<uint64_t>(GetDoubleClickTime()) + 120) {
            // The first click of this double-click just blur-hid the boxes; keep them hidden.
            lastDesktopBlurHideMs_ = 0;
            return;
        }
        ToggleBoxes(false);
    });
    desktopDoubleClick_.SetEnabled(settings_.desktopDoubleClickEnabled);
    UpdateHotkey(settings_.hotkey, !options_.silentStartup);
    ApplyTrayIconStyle();
    UpdateTrayTooltip();
    ApplyPerformancePolicy();

    const bool startVisible = !(options_.silentStartup && settings_.autoStartSilent);

    SpawnAllBoxes(startVisible);

    if (startVisible) {
        boxesVisible_ = true;
        if (settings_.layerMode == LayerMode::DynamicDesktop) {
            boxesRaised_ = false;
            ReattachBoxesToDesktop();
        } else {
            boxesRaised_ = true;
            RaiseBoxesToForeground();
        }
    } else {
        boxesVisible_ = false;
        boxesRaised_ = false;
        CleanupAfterBoxesHidden();
    }

    // 500ms desktop Z-order sync timer for Win+D keeping DynamicDesktop boxes visible
    SetTimer(hotkeyTray_.GetHostHwnd(), kTimerDesktopSync, 500, nullptr);
    ScheduleIdleTrim();

    if (options_.openSettingsOnStart) {
        PostMessageW(hotkeyTray_.GetHostHwnd(), WM_APP_BOX_REQUEST, kReqOpenSettings, 0);
    }

    // Optional smoke-test timers
    if (options_.smokeTestMs > 0) {
        if (options_.smokeTestMs >= 1200) {
            SetTimer(hotkeyTray_.GetHostHwnd(), kTimerSmokeMid, static_cast<UINT>(options_.smokeTestMs / 3), nullptr);
        }
        SetTimer(hotkeyTray_.GetHostHwnd(), kTimerSmokeQuit, static_cast<UINT>(options_.smokeTestMs), nullptr);
    }

    return true;
}

int AppController::RunMessageLoop() {
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return static_cast<int>(msg.wParam);
}

void AppController::Shutdown() {
    if (shuttingDown_) return;
    shuttingDown_ = true;

    bool wasAnimating = animDriver_.IsAnimating();
    animDriver_.Cancel();
    desktopDoubleClick_.Stop();

    if (HWND host = hotkeyTray_.GetHostHwnd()) {
        KillTimer(host, kTimerDesktopSync);
        KillTimer(host, kTimerBlurCheck);
        KillTimer(host, kTimerSmokeMid);
        KillTimer(host, kTimerSmokeQuit);
        KillTimer(host, kTimerSettingsSave);
        KillTimer(host, kTimerIdleTrim);
    }

    if (settingsWin_) {
        settingsWin_->Close();
        settingsWin_.reset();
    }

    // Bug #3 fix: only sync window rects when visibly resting (avoid saving off-screen animated rects).
    if (boxesVisible_ && !wasAnimating) {
        for (auto& b : boxes_) {
            if (b) b->SyncConfigFromWindowRect();
        }
    }
    settingsSavePending_ = false;
    SaveAllConfigs();

    for (auto& b : boxes_) {
        if (b) b->Destroy();
    }
    boxes_.clear();

    hotkeyTray_.Destroy();
    if (monoLightTrayIcon_) {
        DestroyIcon(monoLightTrayIcon_);
        monoLightTrayIcon_ = nullptr;
    }
    if (monoDarkTrayIcon_) {
        DestroyIcon(monoDarkTrayIcon_);
        monoDarkTrayIcon_ = nullptr;
    }
    iconCache_.ClearAll();
    sharedD2D_.Shutdown();
}

void AppController::EnsureDefaultBoxIfNeeded() {
    if (!boxConfigs_.empty()) return;

    std::wstring storageRoot = GetEffectiveStorageRoot(settings_);
    std::wstring defaultDir = storageRoot + L"\\常用文件";
    EnsureDirectoryRecursive(defaultDir);

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int w = 340;
    int h = 420;
    int x = std::max<int>(work.left + 16, work.right - w - 24);
    int y = std::max<int>(work.top + 16, work.top + 36);

    BoxConfig cfg{};
    cfg.id = GenerateBoxId();
    cfg.title = L"常用文件";
    cfg.folderPath = defaultDir;
    cfg.isManaged = true;
    cfg.x = x;
    cfg.y = y;
    cfg.width = w;
    cfg.height = h;
    cfg.viewMode = ViewMode::IconGrid;
    cfg.sortField = SortField::Name;
    cfg.sortAscending = true;

    boxConfigs_.push_back(cfg);
    if (configStore_) {
        configStore_->SaveBoxes(boxConfigs_);
    }
}

void AppController::SpawnAllBoxes(bool initiallyVisible) {
    boxes_.clear();
    for (const auto& cfg : boxConfigs_) {
        SpawnBox(cfg, initiallyVisible);
    }
}

ui::BoxWindow* AppController::SpawnBox(const BoxConfig& cfg, bool initiallyVisible) {
    if (cfg.isManaged) {
        EnsureDirectoryRecursive(cfg.folderPath);
    }
    auto win = std::make_unique<ui::BoxWindow>(cfg, &sharedD2D_, &iconCache_, MakeBoxCallbacks());
    if (!win->Create(hInstance_, settings_, initiallyVisible)) {
        return nullptr;
    }
    ui::BoxWindow* ptr = win.get();
    boxes_.push_back(std::move(win));
    return ptr;
}

ui::BoxWindowCallbacks AppController::MakeBoxCallbacks() {
    ui::BoxWindowCallbacks cb{};
    cb.onGeometryChanged = [this](ui::BoxWindow*) {
        SaveAllConfigs();
        ScheduleIdleTrim();
    };
    cb.onConfigChanged = [this](ui::BoxWindow*) {
        SaveAllConfigs();
    };
    cb.onActivated = [this](ui::BoxWindow* win) {
        ClearExplorerPin();
        if (HWND host = hotkeyTray_.GetHostHwnd()) {
            KillTimer(host, kTimerBlurCheck);
        }
        if (settings_.layerMode == LayerMode::DynamicDesktop) {
            if (settings_.dynamicZOrder) {
                if (boxesVisible_ && !animDriver_.IsAnimating() && !raisingBoxes_) {
                    // Always raise all boxes together as a cohesive layer so rapid focus changes
                    // cannot leave an app window sandwiched between sibling boxes.
                    RaiseBoxesAboveWindows(win);
                } else {
                    boxesRaised_ = true;
                }
            } else {
                boxesRaised_ = false;
                if (boxesVisible_ && !animDriver_.IsAnimating() && win && win->GetHwnd()) {
                    // Keep box pinned below software windows while preserving keyboard focus.
                    dbl::win::AttachToDesktopLayer(win->GetHwnd(), true);
                }
            }
        } else {
            boxesRaised_ = true;
        }
    };
    cb.onDeactivated = [this](ui::BoxWindow*) {
        ScheduleBlurCheck();
    };
    cb.onRequestCreateBox = [this](ui::BoxWindow*) {
        PostMessageW(hotkeyTray_.GetHostHwnd(), WM_APP_BOX_REQUEST, kReqCreateBox, 0);
    };
    cb.onRequestMapFolder = [this](ui::BoxWindow*) {
        PostMessageW(hotkeyTray_.GetHostHwnd(), WM_APP_BOX_REQUEST, kReqMapFolder, 0);
    };
    cb.onRequestDeleteBox = [this](ui::BoxWindow* win) {
        PostMessageW(hotkeyTray_.GetHostHwnd(), WM_APP_BOX_REQUEST, kReqDeleteBox, reinterpret_cast<LPARAM>(win));
    };
    cb.onRequestOpenSettings = [this](ui::BoxWindow*) {
        PostMessageW(hotkeyTray_.GetHostHwnd(), WM_APP_BOX_REQUEST, kReqOpenSettings, 0);
    };
    cb.onFolderLaunchedInExplorer = [this](ui::BoxWindow*) {
        pinnedBelowExplorerHwnd_ = nullptr;
        pendingExplorerLaunchUntilMs_ = GetTickCount64() + 1800;
    };
    cb.onGetSnapTargets = [this](ui::BoxWindow* self) {
        std::vector<dbl::win::SnapTarget> targets;
        targets.reserve(boxes_.size());
        for (const auto& b : boxes_) {
            if (!b || b.get() == self) continue;
            HWND h = b->GetHwnd();
            if (!h || !IsWindowVisible(h)) continue;
            RECT rc{};
            if (GetWindowRect(h, &rc)) {
                targets.push_back(dbl::win::SnapTarget{rc, h});
            }
        }
        return targets;
    };
    return cb;
}

void AppController::SaveAllConfigs() {
    if (!configStore_) return;
    boxConfigs_.clear();
    boxConfigs_.reserve(boxes_.size());
    for (const auto& b : boxes_) {
        if (b) {
            boxConfigs_.push_back(b->GetConfig());
        }
    }
    const bool okSettings = configStore_->SaveSettings(settings_);
    const bool okBoxes = configStore_->SaveBoxes(boxConfigs_);
    if (okSettings && okBoxes) {
        settingsSavePending_ = false;
    } else {
        settingsSavePending_ = true;
        const uint64_t now = GetTickCount64();
        if (lastSaveFailWarnMs_ == 0 || (now - lastSaveFailWarnMs_) > 15000) {
            lastSaveFailWarnMs_ = now;
            hotkeyTray_.ShowBalloon(L"DeskBoxLite", L"保存配置失败，请检查数据目录权限或磁盘空间。", true);
        }
    }
}

void AppController::ScheduleSettingsSave() {
    settingsSavePending_ = true;
    if (HWND host = hotkeyTray_.GetHostHwnd()) {
        SetTimer(host, kTimerSettingsSave, 300, nullptr);
    }
}

void AppController::FlushPendingSettingsSave() {
    if (HWND host = hotkeyTray_.GetHostHwnd()) {
        KillTimer(host, kTimerSettingsSave);
    }
    if (settingsSavePending_) {
        SaveAllConfigs();
    }
}

void AppController::ApplySettingsToAllBoxes() {
    dbl::win::ApplyAppMenuTheme(settings_.themeMode);
    if (HWND host = hotkeyTray_.GetHostHwnd()) {
        dbl::win::ApplyWindowTheme(host, ResolveIsDark(settings_.themeMode));
    }
    for (auto& b : boxes_) {
        if (b) b->ApplySettings(settings_, true);
    }
    UpdateTrayTooltip();
}

void AppController::ApplyPerformancePolicy() {
    if (settings_.showImageThumbnails) {
        iconCache_.SetThumbnailsEnabled(true);
    } else {
        iconCache_.SetThumbnailsEnabled(false);
    }
    for (auto& b : boxes_) {
        if (b) b->ApplySettings(settings_, false);
    }
    if (settings_.performanceMode == PerformanceMode::BestExperience) {
        if (HWND host = hotkeyTray_.GetHostHwnd()) {
            KillTimer(host, kTimerIdleTrim);
        }
    } else {
        ScheduleIdleTrim();
    }
}

void AppController::ScheduleIdleTrim() {
    if (settings_.performanceMode == PerformanceMode::BestExperience) {
        return;
    }
    if (HWND host = hotkeyTray_.GetHostHwnd()) {
        const UINT delayMs = (settings_.performanceMode == PerformanceMode::ResourceSaver) ? 3500u : 10000u;
        SetTimer(host, kTimerIdleTrim, delayMs, nullptr);
    }
}

void AppController::PerformIdleTrim() {
    if (HWND host = hotkeyTray_.GetHostHwnd()) {
        KillTimer(host, kTimerIdleTrim);
    }
    if (shuttingDown_ || animDriver_.IsAnimating() || AnyBoxBlockingBlur()) {
        return;
    }
    if (settingsWin_ && settingsWin_->IsOpen()) {
        return;
    }
    if (settings_.performanceMode == PerformanceMode::BestExperience) {
        return;
    }
    if (settings_.performanceMode == PerformanceMode::ResourceSaver) {
        sharedD2D_.DiscardScratchDC();
    }
    HeapCompact(GetProcessHeap(), 0);
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
}

void AppController::CleanupAfterBoxesHidden() {
    const PerformanceMode mode = settings_.performanceMode;
    for (auto& b : boxes_) {
        if (b) b->OnBoxesHidden(mode);
    }
    if (mode == PerformanceMode::BestExperience) {
        return;
    }
    iconCache_.TrimThumbnails();
    if (mode == PerformanceMode::ResourceSaver) {
        sharedD2D_.DiscardScratchDC();
        HeapCompact(GetProcessHeap(), 0);
        SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    }
}

namespace {

HICON CreateMonoTrayIcon(uint32_t rgbColor) {
    const int size = 32;
    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = size;
    bmi.bmiHeader.biHeight = -size;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HBITMAP dib = CreateDIBSection(nullptr, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib || !bits) {
        if (dib) DeleteObject(dib);
        return nullptr;
    }
    memset(bits, 0, size * size * 4);

    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    if (screen) ReleaseDC(nullptr, screen);
    HGDIOBJ oldBmp = SelectObject(dc, dib);

    HBRUSH br = CreateSolidBrush(RGB(
        static_cast<int>((rgbColor >> 16) & 0xFF),
        static_cast<int>((rgbColor >> 8) & 0xFF),
        static_cast<int>(rgbColor & 0xFF)));
    HGDIOBJ oldBr = SelectObject(dc, br);
    SelectObject(dc, GetStockObject(NULL_PEN));

    // Three stacked stepped plates
    RoundRect(dc, 2, 15, 19, 31, 6, 6);
    RoundRect(dc, 7, 9, 24, 25, 6, 6);
    RoundRect(dc, 12, 3, 29, 19, 6, 6);

    SelectObject(dc, oldBr);
    DeleteObject(br);
    SelectObject(dc, oldBmp);
    DeleteDC(dc);

    uint8_t* px = static_cast<uint8_t*>(bits);
    for (int i = 0; i < size * size; ++i) {
        if (px[i * 4] != 0 || px[i * 4 + 1] != 0 || px[i * 4 + 2] != 0) {
            px[i * 4 + 3] = 255;
        } else {
            px[i * 4 + 3] = 0;
        }
    }

    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    ICONINFO ii{};
    ii.fIcon = TRUE;
    ii.hbmColor = dib;
    ii.hbmMask = mask;
    HICON icon = CreateIconIndirect(&ii);
    if (mask) DeleteObject(mask);
    DeleteObject(dib);
    return icon;
}

} // namespace

void AppController::ApplyTrayIconStyle() {
    if (!hotkeyTray_.GetHostHwnd()) return;

    bool useColor = false;
    switch (settings_.trayIconStyle) {
        case TrayIconStyle::Colorful:
            useColor = true;
            break;
        case TrayIconStyle::MonoLight:
            if (!monoLightTrayIcon_) monoLightTrayIcon_ = CreateMonoTrayIcon(0xFFFFFFu);
            hotkeyTray_.SetIcon(monoLightTrayIcon_, false);
            return;
        case TrayIconStyle::MonoDark:
            if (!monoDarkTrayIcon_) monoDarkTrayIcon_ = CreateMonoTrayIcon(0x18181Cu);
            hotkeyTray_.SetIcon(monoDarkTrayIcon_, false);
            return;
        case TrayIconStyle::FollowTheme:
        default:
            useColor = IsSystemDarkTheme();
            break;
    }

    if (useColor) {
        hotkeyTray_.SetIcon(appIcon_, false);
    } else {
        if (!monoDarkTrayIcon_) monoDarkTrayIcon_ = CreateMonoTrayIcon(0x18181Cu);
        hotkeyTray_.SetIcon(monoDarkTrayIcon_, false);
    }
}

void AppController::UpdateTrayTooltip() {
    std::wstring tip = L"DeskBoxLite";
    if (settings_.hotkey.vk != 0) {
        tip += L" (" + FormatHotkeyText(settings_.hotkey) + L")";
    }
    hotkeyTray_.UpdateTooltip(tip);
}

void AppController::UpdateHotkey(const HotkeyConfig& hk, bool showBalloonOnFail) {
    std::wstring err;
    if (!hotkeyTray_.SetHotkey(hk, &err) && showBalloonOnFail) {
        std::wstring msg = L"快捷键 " + FormatHotkeyText(hk) + L" 已被其他程序占用，请在设置中更换。";
        hotkeyTray_.ShowBalloon(L"DeskBoxLite", msg, true);
    }
}

// ============================================================================
// Toggle & Focus State Machine
// ============================================================================

std::vector<dbl::win::AnimatedWindow> AppController::BuildAnimatedWindowList() const {
    std::vector<dbl::win::AnimatedWindow> list;
    list.reserve(boxes_.size());
    for (const auto& b : boxes_) {
        if (!b || !b->GetHwnd()) continue;
        const BoxConfig& cfg = b->GetConfig();
        RECT target{cfg.x, cfg.y, cfg.x + cfg.width, cfg.y + cfg.height};
        target = dbl::win::ClampRectToWorkArea(target);
        RECT work = dbl::win::GetMonitorWorkAreaForRect(target);
        UINT dpi = GetDpiForWindow(b->GetHwnd());
        if (dpi == 0) dpi = 96;

        SlideDirection dir = dbl::win::ResolveEffectiveDirection(settings_.slideDirection, target, work);
        RECT hidden = dbl::win::ComputeHiddenRect(settings_.animEffect, dir, target, work, static_cast<int>(dpi));

        list.push_back(dbl::win::AnimatedWindow{b->GetHwnd(), target, hidden});
    }
    return list;
}

bool AppController::IsOurWindow(HWND hwnd) const {
    if (!hwnd) return false;
    for (HWND cur = hwnd; cur != nullptr; cur = GetWindow(cur, GW_OWNER)) {
        if (cur == hotkeyTray_.GetHostHwnd()) return true;
        if (settingsWin_ && cur == settingsWin_->GetHwnd()) return true;
        for (const auto& b : boxes_) {
            if (b && (cur == b->GetHwnd() || IsChild(b->GetHwnd(), cur))) {
                return true;
            }
        }
        break; // Only need owner chain of top-level hwnd
    }
    // Also walk parent chain for owned dialogs (GWLP_HWNDPARENT on child dialogs)
    HWND parentOwner = GetParent(hwnd);
    if (parentOwner && parentOwner != hwnd) {
        if (settingsWin_ && parentOwner == settingsWin_->GetHwnd()) return true;
        if (parentOwner == hotkeyTray_.GetHostHwnd()) return true;
        for (const auto& b : boxes_) {
            if (b && b->GetHwnd() == parentOwner) return true;
        }
    }
    return false;
}

bool AppController::IsDesktopOrTaskbarWindow(HWND hwnd) const {
    if (!hwnd) return false;
    wchar_t cls[128]{};
    if (GetClassNameW(hwnd, cls, 128) <= 0) return false;
    return _wcsicmp(cls, L"Progman") == 0 ||
           _wcsicmp(cls, L"WorkerW") == 0 ||
           _wcsicmp(cls, L"Shell_TrayWnd") == 0 ||
           _wcsicmp(cls, L"Shell_SecondaryTrayWnd") == 0 ||
           _wcsicmp(cls, L"NotifyIconOverflowWindow") == 0 ||
           _wcsicmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
           _wcsicmp(cls, L"XamlExplorerHostIslandWindow") == 0;
}

bool AppController::IsForegroundLocal(HWND fg) const {
    return fg == nullptr || IsOurWindow(fg) || IsDesktopOrTaskbarWindow(fg);
}

bool AppController::AnyBoxBlockingBlur() const {
    if (externalModalDepth_ > 0) return true;
    for (const auto& b : boxes_) {
        if (b && b->IsBlockingBlur()) return true;
    }
    return false;
}

void AppController::ReattachBoxesToDesktop(bool forceBottom) {
    for (const auto& b : boxes_) {
        if (b && b->GetHwnd()) {
            dbl::win::AttachToDesktopLayer(b->GetHwnd(), forceBottom);
        }
    }
}

std::vector<HWND> AppController::CollectBoxHwnds() const {
    std::vector<HWND> hwnds;
    hwnds.reserve(boxes_.size());
    for (const auto& b : boxes_) {
        if (b && b->GetHwnd()) {
            hwnds.push_back(b->GetHwnd());
        }
    }
    return hwnds;
}

bool AppController::IsExplorerFolderWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    wchar_t cls[64]{};
    if (GetClassNameW(hwnd, cls, 64) <= 0) return false;
    return _wcsicmp(cls, L"CabinetWClass") == 0 || _wcsicmp(cls, L"ExploreWClass") == 0;
}

void AppController::ClearExplorerPin() {
    pendingExplorerLaunchUntilMs_ = 0;
    pinnedBelowExplorerHwnd_ = nullptr;
}

void AppController::PlaceBoxesDirectlyBelow(HWND anchorHwnd) {
    std::vector<HWND> hwnds = CollectBoxHwnds();
    if (hwnds.empty() || !anchorHwnd || !IsWindow(anchorHwnd)) return;
    raisingBoxes_ = true;
    dbl::win::PlaceWindowGroupBelow(hwnds, anchorHwnd);
    raisingBoxes_ = false;
}

void AppController::RaiseBoxesToForeground() {
    ClearExplorerPin();
    if (HWND host = hotkeyTray_.GetHostHwnd()) {
        KillTimer(host, kTimerBlurCheck);
    }
    const bool useTopmost = (settings_.layerMode == LayerMode::QuickReveal);
    std::vector<HWND> hwnds = CollectBoxHwnds();
    if (hwnds.empty()) return;
    raisingBoxes_ = true;
    dbl::win::RaiseWindowGroup(hwnds, hwnds[0], useTopmost, true);
    raisingBoxes_ = false;
    boxesRaised_ = true;
}

void AppController::RaiseBoxesAboveWindows(ui::BoxWindow* activeBox) {
    // Raise all boxes as a single contiguous non-topmost group with the clicked box first so
    // boxes sit strictly above normal software windows and strictly below pinned/auto-hidden taskbars.
    std::vector<HWND> hwnds = CollectBoxHwnds();
    if (hwnds.empty()) return;
    HWND activeHwnd = activeBox ? activeBox->GetHwnd() : hwnds[0];
    raisingBoxes_ = true;
    dbl::win::RaiseWindowGroup(hwnds, activeHwnd, false, false);
    raisingBoxes_ = false;
    boxesRaised_ = true;
}

void AppController::ShowBoxesAnimated(bool raiseTopmost) {
    if (HWND host = hotkeyTray_.GetHostHwnd()) {
        KillTimer(host, kTimerBlurCheck);
    }
    if (boxes_.empty()) {
        EnsureDefaultBoxIfNeeded();
        SpawnAllBoxes(false);
    }

    auto list = BuildAnimatedWindowList();
    if (list.empty()) return;

    lastTaskbarBlurHideMs_ = 0;

    const bool useTopmost = raiseTopmost && (settings_.layerMode == LayerMode::QuickReveal);
    if (!raiseTopmost) {
        for (const auto& item : list) {
            dbl::win::AttachToDesktopLayer(item.hwnd, true);
        }
    }

    boxesVisible_ = true;
    boxesRaised_ = raiseTopmost;

    animDriver_.StartBatch(
        list,
        true,
        settings_.animEffect,
        settings_.slideDirection,
        settings_.animSpeed,
        [this, raiseTopmost, useTopmost](bool finishedShowing) {
            if (finishedShowing) {
                boxesVisible_ = true;
                boxesRaised_ = raiseTopmost;
                if (raiseTopmost) {
                    std::vector<HWND> hwnds = CollectBoxHwnds();
                    if (!hwnds.empty()) {
                        raisingBoxes_ = true;
                        dbl::win::RaiseWindowGroup(hwnds, hwnds[0], useTopmost, true);
                        raisingBoxes_ = false;
                    }
                } else {
                    ReattachBoxesToDesktop();
                }
            }
        });

    // Raise & activate the entire box group AFTER frame 0 has made all boxes visible
    // (calling SetForegroundWindow on a hidden HWND leaves Z-order and foreground inconsistent).
    if (raiseTopmost && animDriver_.IsAnimating()) {
        std::vector<HWND> hwnds = CollectBoxHwnds();
        if (!hwnds.empty()) {
            raisingBoxes_ = true;
            dbl::win::RaiseWindowGroup(hwnds, hwnds[0], useTopmost, true);
            raisingBoxes_ = false;
        }
    }
}

void AppController::HideBoxesAnimated() {
    ClearExplorerPin();
    auto list = BuildAnimatedWindowList();
    if (list.empty()) {
        boxesVisible_ = false;
        boxesRaised_ = false;
        return;
    }

    // Only sync rects when NOT mid-animation so fast hide/show toggles never save off-screen coords.
    if (!animDriver_.IsAnimating()) {
        for (auto& b : boxes_) {
            if (b) b->SyncConfigFromWindowRect();
        }
    }

    animDriver_.StartBatch(
        list,
        false,
        settings_.animEffect,
        settings_.slideDirection,
        settings_.animSpeed,
        [this](bool finishedShowing) {
            if (!finishedShowing) {
                boxesVisible_ = false;
                boxesRaised_ = false;
                CleanupAfterBoxesHidden();
            }
        });
}

void AppController::ToggleBoxes(bool fromTrayClick) {
    if (boxes_.empty()) {
        EnsureDefaultBoxIfNeeded();
        SpawnAllBoxes(false);
    }

    if (settings_.layerMode == LayerMode::QuickReveal) {
        if (fromTrayClick && (!boxesVisible_ || (animDriver_.IsAnimating() && !animDriver_.IsShowing()))) {
            if (lastTaskbarBlurHideMs_ != 0 && (GetTickCount64() - lastTaskbarBlurHideMs_) <= 400) {
                // Suppress immediate re-show: mouse-down on the tray icon just dismissed the boxes.
                lastTaskbarBlurHideMs_ = 0;
                return;
            }
        }
        if (animDriver_.IsAnimating()) {
            if (animDriver_.IsShowing()) {
                HideBoxesAnimated();
            } else {
                ShowBoxesAnimated(true);
            }
        } else if (boxesVisible_) {
            HideBoxesAnimated();
        } else {
            ShowBoxesAnimated(true);
        }
    } else {
        // DynamicDesktop mode
        if (!boxesVisible_ || (animDriver_.IsAnimating() && !animDriver_.IsShowing())) {
            ShowBoxesAnimated(true);
        } else if (animDriver_.IsAnimating() && animDriver_.IsShowing()) {
            HideBoxesAnimated();
        } else {
            HWND fg = GetForegroundWindow();
            bool shouldHide = fromTrayClick || boxesRaised_ || IsForegroundLocal(fg);
            if (shouldHide) {
                HideBoxesAnimated();
            } else {
                RaiseBoxesToForeground();
                boxesRaised_ = true;
            }
        }
    }
}

void AppController::ScheduleBlurCheck() {
    if (HWND host = hotkeyTray_.GetHostHwnd()) {
        SetTimer(host, kTimerBlurCheck, 60, nullptr);
    }
}

void AppController::PerformBlurCheck() {
    if (HWND host = hotkeyTray_.GetHostHwnd()) {
        KillTimer(host, kTimerBlurCheck);
    }
    if (animDriver_.IsAnimating()) return;
    if (AnyBoxBlockingBlur()) return;
    if (trayRightClickGuardUntilMs_ != 0) {
        if (GetTickCount64() < trayRightClickGuardUntilMs_ &&
            (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0) {
            return;
        }
        trayRightClickGuardUntilMs_ = 0;
    }

    HWND fg = GetForegroundWindow();
    const bool fgIsSettings = settingsWin_ && settingsWin_->IsOpen() && fg == settingsWin_->GetHwnd();
    if (IsOurWindow(fg) && !fgIsSettings) return;

    const uint64_t now = GetTickCount64();
    if (pendingExplorerLaunchUntilMs_ != 0) {
        if (now < pendingExplorerLaunchUntilMs_) {
            if (IsExplorerFolderWindow(fg)) {
                pendingExplorerLaunchUntilMs_ = 0;
                pinnedBelowExplorerHwnd_ = fg;
                if (boxesVisible_) {
                    PlaceBoxesDirectlyBelow(fg);
                }
                return;
            }
            if (fg == nullptr) {
                return;
            }
        }
        pendingExplorerLaunchUntilMs_ = 0;
    }

    if (pinnedBelowExplorerHwnd_ != nullptr) {
        if (boxesVisible_ && IsWindow(pinnedBelowExplorerHwnd_) && IsExplorerFolderWindow(fg)) {
            pinnedBelowExplorerHwnd_ = fg;
            PlaceBoxesDirectlyBelow(fg);
            return;
        }
        pinnedBelowExplorerHwnd_ = nullptr;
    }

    if (settings_.layerMode == LayerMode::DynamicDesktop) {
        if (boxesVisible_ && boxesRaised_) {
            boxesRaised_ = false;
            ReattachBoxesToDesktop(true);
            if (settings_.performanceMode != PerformanceMode::BestExperience) {
                iconCache_.TrimThumbnails();
                ScheduleIdleTrim();
            }
        }
    } else {
        if (fgIsSettings) return;
        if (boxesVisible_) {
            if (IsDesktopOrTaskbarWindow(fg)) {
                lastTaskbarBlurHideMs_ = GetTickCount64();
                wchar_t cls[64]{};
                if (fg && GetClassNameW(fg, cls, 64) > 0 &&
                    (_wcsicmp(cls, L"Progman") == 0 || _wcsicmp(cls, L"WorkerW") == 0)) {
                    lastDesktopBlurHideMs_ = lastTaskbarBlurHideMs_;
                }
            }
            HideBoxesAnimated();
        }
    }
}

// ============================================================================
// Timers & Deferred Requests
// ============================================================================

void AppController::HandleTimer(UINT_PTR timerId) {
    if (timerId == dbl::win::AnimationDriver::kTimerId) {
        animDriver_.OnTimer();
        return;
    }

    if (timerId == kTimerDesktopSync) {
        if (boxesVisible_ && !animDriver_.IsAnimating()) {
            const uint64_t now = GetTickCount64();
            if (pendingExplorerLaunchUntilMs_ != 0) {
                if (now < pendingExplorerLaunchUntilMs_) {
                    HWND fg = GetForegroundWindow();
                    if (IsExplorerFolderWindow(fg)) {
                        pendingExplorerLaunchUntilMs_ = 0;
                        pinnedBelowExplorerHwnd_ = fg;
                        PlaceBoxesDirectlyBelow(fg);
                        return;
                    }
                    if (IsOurWindow(fg) || fg == nullptr) {
                        return;
                    }
                }
                pendingExplorerLaunchUntilMs_ = 0;
            }

            if (pinnedBelowExplorerHwnd_ != nullptr) {
                HWND fg = GetForegroundWindow();
                if (IsWindow(pinnedBelowExplorerHwnd_) && IsExplorerFolderWindow(fg)) {
                    pinnedBelowExplorerHwnd_ = fg;
                    std::vector<HWND> hwnds = CollectBoxHwnds();
                    if (!hwnds.empty() &&
                        (dbl::win::AreWindowsSplitByOtherWindow(hwnds) ||
                         !dbl::win::AreWindowsBelowAnchor(hwnds, fg))) {
                        PlaceBoxesDirectlyBelow(fg);
                    }
                    return;
                }
                if (IsOurWindow(fg) && !(settingsWin_ && settingsWin_->IsOpen() && fg == settingsWin_->GetHwnd())) {
                    return;
                }
                pinnedBelowExplorerHwnd_ = nullptr;
                ScheduleBlurCheck();
                return;
            }

            if (settings_.layerMode == LayerMode::DynamicDesktop) {
                if (!boxesRaised_) {
                    std::vector<HWND> resting;
                    resting.reserve(boxes_.size());
                    for (const auto& b : boxes_) {
                        if (b && b->GetHwnd()) resting.push_back(b->GetHwnd());
                    }
                    if (!resting.empty()) {
                        dbl::win::SyncShowDesktopZOrder(resting);
                    }
                } else if (settings_.dynamicZOrder && !AnyBoxBlockingBlur()) {
                    const bool holdingRightOnTray =
                        trayRightClickGuardUntilMs_ != 0 &&
                        GetTickCount64() < trayRightClickGuardUntilMs_ &&
                        (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
                    if (!holdingRightOnTray) {
                        HWND fg = GetForegroundWindow();
                        const bool fgIsSettings =
                            settingsWin_ && settingsWin_->IsOpen() && fg == settingsWin_->GetHwnd();
                        if (fgIsSettings || (!IsOurWindow(fg) && !IsDesktopOrTaskbarWindow(fg))) {
                            boxesRaised_ = false;
                            ReattachBoxesToDesktop(true);
                            if (settings_.performanceMode != PerformanceMode::BestExperience) {
                                iconCache_.TrimThumbnails();
                            }
                        } else if (!fgIsSettings && IsOurWindow(fg)) {
                            std::vector<HWND> visibleBoxes;
                            ui::BoxWindow* fgBox = nullptr;
                            visibleBoxes.reserve(boxes_.size());
                            for (const auto& b : boxes_) {
                                if (b && b->GetHwnd()) {
                                    visibleBoxes.push_back(b->GetHwnd());
                                    if (b->GetHwnd() == fg) fgBox = b.get();
                                }
                            }
                            if (dbl::win::AreWindowsSplitByOtherWindow(visibleBoxes)) {
                                RaiseBoxesAboveWindows(fgBox);
                            }
                        }
                    }
                }
                for (const auto& b : boxes_) {
                    if (b && b->GetHwnd()) {
                        dbl::win::EnsureWindowBelowTaskbar(b->GetHwnd());
                    }
                }
            } else {
                for (const auto& b : boxes_) {
                    if (b && b->GetHwnd()) {
                        dbl::win::EnsureWindowBelowTaskbar(b->GetHwnd());
                    }
                }
            }
        }
        return;
    }

    if (timerId == kTimerBlurCheck) {
        PerformBlurCheck();
        return;
    }

    if (timerId == kTimerSmokeMid) {
        OnSmokeMidTimer();
        return;
    }

    if (timerId == kTimerSmokeQuit) {
        KillTimer(hotkeyTray_.GetHostHwnd(), kTimerSmokeQuit);
        PostQuitMessage(0);
        return;
    }

    if (timerId == kTimerSettingsSave) {
        FlushPendingSettingsSave();
        return;
    }

    if (timerId == kTimerIdleTrim) {
        PerformIdleTrim();
        return;
    }
}

void AppController::OnSmokeMidTimer() {
    HWND host = hotkeyTray_.GetHostHwnd();
    if (!smokeHidOnce_) {
        smokeHidOnce_ = true;
        HideBoxesAnimated();
        if (options_.smokeTestMs >= 1200) {
            SetTimer(host, kTimerSmokeMid, static_cast<UINT>(options_.smokeTestMs / 3), nullptr);
        } else {
            KillTimer(host, kTimerSmokeMid);
        }
    } else {
        KillTimer(host, kTimerSmokeMid);
        ShowBoxesAnimated(settings_.layerMode == LayerMode::QuickReveal);
    }
}

void AppController::HandleCustomMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_APP_DESKTOP_CLICK) {
        desktopDoubleClick_.HandleClickMessage(wp, lp);
        return;
    }
    if (msg != WM_APP_BOX_REQUEST) return;

    switch (wp) {
        case kReqCreateBox:
            HandleCreateManagedBox();
            break;
        case kReqMapFolder:
            HandleMapExistingFolder();
            break;
        case kReqDeleteBox:
            HandleDeleteBox(reinterpret_cast<ui::BoxWindow*>(lp));
            break;
        case kReqOpenSettings:
            HandleOpenSettings();
            break;
        case kReqSettingsClosed:
            HandleSettingsClosed(static_cast<uint64_t>(lp));
            break;
        default:
            break;
    }
}

// ============================================================================
// Tray Menu & Box Management
// ============================================================================

void AppController::ShowTrayMenu(POINT screenPt) {
    if (HWND host = hotkeyTray_.GetHostHwnd()) {
        KillTimer(host, kTimerBlurCheck);
    }
    trayRightClickGuardUntilMs_ = 0;
    dbl::win::ApplyAppMenuTheme(settings_.themeMode);
    if (HWND host = hotkeyTray_.GetHostHwnd()) {
        dbl::win::ApplyWindowTheme(host, ResolveIsDark(settings_.themeMode));
    }

    const std::wstring toggleLabel = boxesVisible_ ? L"隐藏收纳盒" : L"显示收纳盒";
    const std::wstring hotkeyHint = (settings_.hotkey.vk != 0) ? FormatHotkeyText(settings_.hotkey) : L"";
    bool allLocked = !boxes_.empty();
    for (const auto& b : boxes_) {
        if (b && !b->GetConfig().positionLocked) {
            allLocked = false;
            break;
        }
    }
    const bool isDesktopMode = (settings_.layerMode == LayerMode::DynamicDesktop);

    std::vector<ui::FluentMenuItem> items{
        ui::FluentMenuItem::Action(kTrayToggle, toggleLabel,
                                   boxesVisible_ ? L"\uED1A" : L"\uE8F0", hotkeyHint, true, true),
        ui::FluentMenuItem::Check(kTrayLockAll, L"锁定所有收纳盒位置", allLocked,
                                  allLocked ? L"\uE72E" : L"\uE785", !boxes_.empty()),
        ui::FluentMenuItem::Separator(),
        ui::FluentMenuItem::Action(kTrayCreateBox, L"新建收纳盒", L"\uE710"),
        ui::FluentMenuItem::Action(kTrayMapFolder, L"映射本地文件夹...", L"\uE8B7"),
        ui::FluentMenuItem::Separator(),
        ui::FluentMenuItem::Radio(kTrayModeDesktop, L"动态常驻桌面 (Win+D)", isDesktopMode),
        ui::FluentMenuItem::Radio(kTrayModeQuick, L"纯快捷呼出", !isDesktopMode),
        ui::FluentMenuItem::Check(kTrayDynamicZOrder, L"动态层级（点击置顶）",
                                  settings_.dynamicZOrder, L"\uE81E", isDesktopMode),
        ui::FluentMenuItem::Check(kTrayDesktopDblClick, L"双击桌面空白处呼出",
                                  settings_.desktopDoubleClickEnabled, L"\uE8B0"),
        ui::FluentMenuItem::Separator(),
        ui::FluentMenuItem::Action(kTraySettings, L"设置...", L"\uE713"),
        ui::FluentMenuItem::Check(kTrayAutoStart, L"开机自启动", AutoStart::IsEnabled(), L"\uE7E8"),
        ui::FluentMenuItem::Separator(),
        ui::FluentMenuItem::Action(kTrayExit, L"退出", L"\uE8BB", L"", true, false, true),
    };

    ui::FluentMenuOptions opts{};
    opts.isDark = ResolveIsDark(settings_.themeMode);
    opts.accentRgb = GetEffectiveAccentRgb(settings_);
    opts.material = settings_.material;
    opts.opacity = settings_.backgroundOpacity;
    opts.alignBottom = true;

    ++externalModalDepth_;
    UINT cmd = ui::ShowFluentPopupMenu(hotkeyTray_.GetHostHwnd(), &sharedD2D_, items, screenPt, opts);
    externalModalDepth_ = std::max(0, externalModalDepth_ - 1);

    switch (cmd) {
        case kTrayToggle:
            lastTaskbarBlurHideMs_ = 0;
            ToggleBoxes(true);
            break;
        case kTrayLockAll: {
            const bool targetLock = !allLocked;
            for (auto& b : boxes_) {
                if (b) {
                    b->GetMutableConfig().positionLocked = targetLock;
                    b->Invalidate();
                }
            }
            SaveAllConfigs();
            break;
        }
        case kTrayCreateBox:
            HandleCreateManagedBox();
            break;
        case kTrayMapFolder:
            HandleMapExistingFolder();
            break;
        case kTrayModeDesktop:
            settings_.layerMode = LayerMode::DynamicDesktop;
            boxesVisible_ = true;
            boxesRaised_ = false;
            for (auto& b : boxes_) {
                if (b && b->GetHwnd()) ShowWindow(b->GetHwnd(), SW_SHOWNOACTIVATE);
            }
            ReattachBoxesToDesktop(true);
            if (settingsWin_) settingsWin_->SyncSettings(settings_);
            SaveAllConfigs();
            break;
        case kTrayModeQuick:
            settings_.layerMode = LayerMode::QuickReveal;
            if (settingsWin_) settingsWin_->SyncSettings(settings_);
            SaveAllConfigs();
            break;
        case kTrayDynamicZOrder:
            settings_.dynamicZOrder = !settings_.dynamicZOrder;
            if (settings_.layerMode == LayerMode::DynamicDesktop && !settings_.dynamicZOrder &&
                boxesVisible_ && !animDriver_.IsAnimating()) {
                boxesRaised_ = false;
                ReattachBoxesToDesktop(true);
            }
            if (settingsWin_) settingsWin_->SyncSettings(settings_);
            SaveAllConfigs();
            break;
        case kTrayDesktopDblClick:
            settings_.desktopDoubleClickEnabled = !settings_.desktopDoubleClickEnabled;
            if (!desktopDoubleClick_.SetEnabled(settings_.desktopDoubleClickEnabled)) {
                settings_.desktopDoubleClickEnabled = false;
                hotkeyTray_.ShowBalloon(L"DeskBoxLite", L"无法启用双击桌面空白处监听，请重试。", true);
            }
            if (settingsWin_) settingsWin_->SyncSettings(settings_);
            SaveAllConfigs();
            break;
        case kTraySettings:
            HandleOpenSettings();
            break;
        case kTrayAutoStart: {
            bool newState = !AutoStart::IsEnabled();
            AutoStart::SetEnabled(newState, settings_.autoStartSilent);
            settings_.autoStart = AutoStart::IsEnabled();
            if (settingsWin_) settingsWin_->SyncSettings(settings_);
            SaveAllConfigs();
            break;
        }
        case kTrayExit:
            PostQuitMessage(0);
            break;
        default: {
            HWND fg = GetForegroundWindow();
            const bool fgIsSettings =
                settingsWin_ && settingsWin_->IsOpen() && fg == settingsWin_->GetHwnd();
            if ((settings_.layerMode == LayerMode::DynamicDesktop && fgIsSettings) ||
                (!IsOurWindow(fg) && !IsDesktopOrTaskbarWindow(fg))) {
                ScheduleBlurCheck();
            }
            break;
        }
    }
}

void AppController::HandleCreateManagedBox() {
    std::wstring root = GetEffectiveStorageRoot(settings_);
    EnsureDirectoryRecursive(root);

    int idx = static_cast<int>(boxes_.size()) + 1;
    std::wstring title;
    std::wstring folder;
    for (;;) {
        title = L"收纳盒 " + std::to_wstring(idx);
        folder = root + L"\\" + title;
        DWORD attrs = GetFileAttributesW(folder.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) break;
        ++idx;
    }
    EnsureDirectoryRecursive(folder);

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int offset = (static_cast<int>(boxes_.size()) % 6) * 28;

    BoxConfig cfg{};
    cfg.id = GenerateBoxId();
    cfg.title = title;
    cfg.folderPath = folder;
    cfg.isManaged = true;
    cfg.width = 340;
    cfg.height = 400;
    cfg.x = std::max<int>(work.left + 16, work.right - cfg.width - 24 - offset);
    cfg.y = std::max<int>(work.top + 16, work.top + 36 + offset);

    ui::BoxWindow* win = SpawnBox(cfg, true);
    if (win) {
        const bool useTopmost = (settings_.layerMode == LayerMode::QuickReveal);
        boxesVisible_ = true;
        boxesRaised_ = true;
        dbl::win::DetachAndRaise(win->GetHwnd(), useTopmost);
        SetForegroundWindow(win->GetHwnd());
        if (useTopmost) {
            dbl::win::EnsureWindowBelowTaskbar(win->GetHwnd());
        }
        SaveAllConfigs();
        win->StartInlineTitleRename();
    }
}

void AppController::HandleMapExistingFolder() {
    std::wstring picked;
    for (auto& b : boxes_) if (b) b->SetBlurBlocked(true);
    bool ok = dbl::fs::PickFolderDialog(hotkeyTray_.GetHostHwnd(), L"选择要映射到收纳盒的本地文件夹", picked);
    for (auto& b : boxes_) if (b) b->SetBlurBlocked(false);

    if (!ok || picked.empty()) return;

    std::wstring norm = dbl::fs::NormalizePath(picked);
    std::wstring title = dbl::fs::GetFileName(norm);
    if (title.empty()) title = norm;

    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int offset = (static_cast<int>(boxes_.size()) % 6) * 28;

    BoxConfig cfg{};
    cfg.id = GenerateBoxId();
    cfg.title = title;
    cfg.folderPath = norm;
    cfg.isManaged = false;
    cfg.width = 340;
    cfg.height = 400;
    cfg.x = std::max<int>(work.left + 16, work.right - cfg.width - 24 - offset);
    cfg.y = std::max<int>(work.top + 16, work.top + 36 + offset);

    ui::BoxWindow* win = SpawnBox(cfg, true);
    if (win) {
        const bool useTopmost = (settings_.layerMode == LayerMode::QuickReveal);
        boxesVisible_ = true;
        boxesRaised_ = true;
        dbl::win::DetachAndRaise(win->GetHwnd(), useTopmost);
        SetForegroundWindow(win->GetHwnd());
        if (useTopmost) {
            dbl::win::EnsureWindowBelowTaskbar(win->GetHwnd());
        }
        SaveAllConfigs();
    }
}

void AppController::HandleDeleteBox(ui::BoxWindow* target) {
    if (!target) return;
    auto it = std::find_if(boxes_.begin(), boxes_.end(),
        [target](const std::unique_ptr<ui::BoxWindow>& p) { return p.get() == target; });
    if (it == boxes_.end()) return;

    const std::wstring targetId = (*it)->GetConfig().id;
    const std::wstring msg = L"确定移除收纳盒「" + (*it)->GetConfig().title + L"」？\n（仅移除收纳盒视图，不会删除文件夹中的实际文件。）";
    const HWND ownerHwnd = (*it)->GetHwnd();
    ++externalModalDepth_;
    for (auto& b : boxes_) if (b) b->SetBlurBlocked(true);
    int res = MessageBoxW(ownerHwnd, msg.c_str(), L"删除收纳盒", MB_YESNO | MB_ICONQUESTION);
    for (auto& b : boxes_) if (b) b->SetBlurBlocked(false);
    externalModalDepth_ = std::max(0, externalModalDepth_ - 1);

    if (shuttingDown_ || res != IDYES) return;
    // Re-lookup by ID because nested message loop may have modified boxes_.
    auto freshIt = std::find_if(boxes_.begin(), boxes_.end(),
        [&targetId](const std::unique_ptr<ui::BoxWindow>& p) { return p && p->GetConfig().id == targetId; });
    if (freshIt != boxes_.end()) {
        (*freshIt)->Destroy();
        boxes_.erase(freshIt);
        SaveAllConfigs();
    }
}

void AppController::HandleOpenSettings() {
    if (settings_.layerMode == LayerMode::DynamicDesktop && boxesVisible_ && boxesRaised_ &&
        !animDriver_.IsAnimating()) {
        boxesRaised_ = false;
        ReattachBoxesToDesktop(true);
    }

    if (settingsWin_ && settingsWin_->IsOpen()) {
        settingsWin_->BringToFront();
        return;
    }

    ui::SettingsWindowCallbacks cb{};
    cb.onSettingsChanged = [this](const AppSettings& updated) {
        const LayerMode prevMode = settings_.layerMode;
        const bool prevDynamicZOrder = settings_.dynamicZOrder;
        const bool prevDesktopDblClick = settings_.desktopDoubleClickEnabled;
        const TrayIconStyle prevTrayIcon = settings_.trayIconStyle;
        const PerformanceMode prevPerf = settings_.performanceMode;
        settings_ = updated;
        settings_.autoStart = AutoStart::IsEnabled();

        if (prevDesktopDblClick != settings_.desktopDoubleClickEnabled) {
            if (!desktopDoubleClick_.SetEnabled(settings_.desktopDoubleClickEnabled)) {
                settings_.desktopDoubleClickEnabled = false;
                if (settingsWin_) settingsWin_->SyncSettings(settings_);
            }
        }

        ApplySettingsToAllBoxes();

        if (prevTrayIcon != settings_.trayIconStyle) {
            ApplyTrayIconStyle();
        }
        if (prevPerf != settings_.performanceMode) {
            ApplyPerformancePolicy();
        }
        if (prevMode != settings_.layerMode) {
            if (settings_.layerMode == LayerMode::DynamicDesktop) {
                boxesVisible_ = true;
                boxesRaised_ = false;
                for (auto& b : boxes_) {
                    if (b && b->GetHwnd()) ShowWindow(b->GetHwnd(), SW_SHOWNOACTIVATE);
                }
                ReattachBoxesToDesktop(true);
            }
        } else if (settings_.layerMode == LayerMode::DynamicDesktop &&
                   prevDynamicZOrder && !settings_.dynamicZOrder &&
                   boxesVisible_ && !animDriver_.IsAnimating()) {
            boxesRaised_ = false;
            ReattachBoxesToDesktop(true);
        }
        ScheduleSettingsSave();
    };

    cb.onHotkeyChanged = [this](const HotkeyConfig& hk, std::wstring& outMessage) -> bool {
        hotkeySuspendedForRecording_ = false;
        if (hk.vk == 0) {
            hotkeyTray_.UnregisterHotkey();
            settings_.hotkey = hk;
            UpdateTrayTooltip();
            ScheduleSettingsSave();
            outMessage = L"已清除快捷键";
            return true;
        }
        if (!IsValidGlobalHotkey(hk)) {
            if (settings_.hotkey.vk != 0) {
                UpdateHotkey(settings_.hotkey, false);
            }
            outMessage = L"快捷键需包含 Win/Ctrl/Alt/Shift 修饰键，或使用 F1–F24 功能键";
            return false;
        }

        std::wstring err;
        if (hotkeyTray_.SetHotkey(hk, &err)) {
            settings_.hotkey = hk;
            UpdateTrayTooltip();
            ScheduleSettingsSave();
            outMessage = L"快捷键已生效：" + FormatHotkeyText(hk);
            return true;
        }

        // RegisterHotKey failure after unregister leaves hotkey unbound; restore the previous one.
        if (!hotkeySuspendedForRecording_ && settings_.hotkey.vk != 0) {
            UpdateHotkey(settings_.hotkey, false);
        }
        outMessage = FormatHotkeyText(hk) + L" 已被其他程序占用，请换一个组合";
        return false;
    };

    cb.onPreviewAnimation = [this]() {
        HandlePreviewAnimation();
    };

    cb.onAutoStartChanged = [this](bool enabled, bool silent) {
        AutoStart::SetEnabled(enabled, silent);
        settings_.autoStart = AutoStart::IsEnabled();
        settings_.autoStartSilent = silent;
        SaveAllConfigs();
    };

    cb.onHotkeyRecordingChanged = [this](bool recording) {
        hotkeySuspendedForRecording_ = recording;
        if (recording) {
            hotkeyTray_.UnregisterHotkey();
        } else if (settings_.hotkey.vk != 0) {
            UpdateHotkey(settings_.hotkey, false);
        }
    };

    cb.onCreateBox = [this]() {
        if (HWND host = hotkeyTray_.GetHostHwnd()) {
            PostMessageW(host, WM_APP_BOX_REQUEST, kReqCreateBox, 0);
        }
    };

    cb.onMapFolder = [this]() {
        if (HWND host = hotkeyTray_.GetHostHwnd()) {
            PostMessageW(host, WM_APP_BOX_REQUEST, kReqMapFolder, 0);
        }
    };

    cb.onClearCaches = [this]() {
        iconCache_.ClearAll();
        SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    };

    cb.onGetCacheSummary = [this]() -> std::wstring {
        const auto st = iconCache_.GetStats();
        std::wstring s = L"已缓存图标 " + std::to_wstring(st.iconCount) +
                         L" 项、缩略图 " + std::to_wstring(st.thumbCount) + L" 项（约 " +
                         dbl::fs::FormatFileSize(static_cast<uint64_t>(st.approxBytes)) + L"）";
        return s;
    };

    cb.onModalStateChanged = [this](bool active) {
        externalModalDepth_ = std::max(0, externalModalDepth_ + (active ? 1 : -1));
    };

    const uint64_t myGen = ++settingsGen_;
    cb.onClosed = [this, myGen]() {
        if (HWND host = hotkeyTray_.GetHostHwnd()) {
            PostMessageW(host, WM_APP_BOX_REQUEST, kReqSettingsClosed, static_cast<LPARAM>(myGen));
        }
    };

    settingsWin_ = std::make_unique<ui::SettingsWindow>(settings_, &sharedD2D_, std::move(cb));
    settingsWin_->CreateAndShow(hInstance_, nullptr);
}

void AppController::HandleSettingsClosed(uint64_t expectedGen) {
    if (expectedGen != settingsGen_) {
        return; // Stale close notification from an earlier SettingsWindow instance.
    }
    settingsWin_.reset();
    FlushPendingSettingsSave();
    iconCache_.TrimThumbnails();
    if (settings_.performanceMode != PerformanceMode::BestExperience) {
        if (settings_.performanceMode == PerformanceMode::ResourceSaver) {
            sharedD2D_.DiscardScratchDC();
        }
        HeapCompact(GetProcessHeap(), 0);
        SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
    }
}

void AppController::HandlePreviewAnimation() {
    auto list = BuildAnimatedWindowList();
    if (list.empty()) return;

    const bool hadSettingsOpen = settingsWin_ && settingsWin_->IsOpen();

    // Ensure boxes animate cleanly ABOVE the settings window during preview.
    for (const auto& item : list) {
        dbl::win::DetachAndRaise(item.hwnd, true);
    }

    auto restoreAfterPreview = [this, hadSettingsOpen]() {
        boxesVisible_ = true;
        boxesRaised_ = (settings_.layerMode == LayerMode::QuickReveal);
        if (settings_.layerMode == LayerMode::DynamicDesktop) {
            ReattachBoxesToDesktop(true);
        }
        if (hadSettingsOpen && settingsWin_ && settingsWin_->IsOpen()) {
            settingsWin_->BringToFront();
        }
    };

    if (!boxesVisible_) {
        boxesVisible_ = true;
        boxesRaised_ = true;
        animDriver_.StartBatch(
            list,
            true,
            settings_.animEffect,
            settings_.slideDirection,
            settings_.animSpeed,
            [restoreAfterPreview](bool) {
                restoreAfterPreview();
            });
        return;
    }

    animDriver_.StartBatch(
        list,
        false,
        settings_.animEffect,
        settings_.slideDirection,
        settings_.animSpeed,
        [this, restoreAfterPreview](bool finishedShowing) {
            if (!finishedShowing) {
                auto showList = BuildAnimatedWindowList();
                for (const auto& item : showList) {
                    dbl::win::DetachAndRaise(item.hwnd, true);
                }
                animDriver_.StartBatch(
                    showList,
                    true,
                    settings_.animEffect,
                    settings_.slideDirection,
                    settings_.animSpeed,
                    [restoreAfterPreview](bool) {
                        restoreAfterPreview();
                    });
            }
        });
}

} // namespace dbl::app
