#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "core/ConfigStore.h"
#include "core/Types.h"
#include "fs/IconCache.h"
#include "ui/BoxWindow.h"
#include "ui/SettingsWindow.h"
#include "win/AnimationDriver.h"
#include "win/DesktopDoubleClick.h"
#include "win/HotkeyTray.h"

namespace dbl::app {

class AppController {
public:
    struct LaunchOptions {
        bool silentStartup = false;
        std::wstring dataDirOverride;
        int smokeTestMs = 0;
        bool openSettingsOnStart = false;
    };

    AppController();
    ~AppController();

    AppController(const AppController&) = delete;
    AppController& operator=(const AppController&) = delete;

    bool Initialize(HINSTANCE hInstance, const LaunchOptions& options);
    int RunMessageLoop();
    void Shutdown();

private:
    enum RequestCode : WPARAM {
        kReqCreateBox = 1,
        kReqMapFolder = 2,
        kReqDeleteBox = 3,
        kReqOpenSettings = 4,
        kReqSettingsClosed = 5,
        kReqHideBox = 6
    };

    static constexpr UINT_PTR kTimerDesktopSync = 2001;
    static constexpr UINT_PTR kTimerBlurCheck = 2002;
    static constexpr UINT_PTR kTimerSmokeMid = 2003;
    static constexpr UINT_PTR kTimerSmokeQuit = 2004;
    static constexpr UINT_PTR kTimerSettingsSave = 2005;
    static constexpr UINT_PTR kTimerIdleTrim = 2006;

    void EnsureDefaultBoxIfNeeded();
    bool EnsureDirectoryRecursive(const std::wstring& path);
    void SpawnAllBoxes(bool initiallyVisible);
    ui::BoxWindow* SpawnBox(const BoxConfig& cfg, bool initiallyVisible);
    ui::BoxWindowCallbacks MakeBoxCallbacks();

    void SaveAllConfigs();
    void ScheduleSettingsSave();
    void FlushPendingSettingsSave();
    void ApplySettingsToAllBoxes();
    void ApplyPerformancePolicy();
    void ApplyTrayIconStyle();
    void CleanupAfterBoxesHidden();
    void ScheduleIdleTrim();
    void PerformIdleTrim();
    void UpdateTrayTooltip();
    void UpdateHotkey(const HotkeyConfig& hk, bool showBalloonOnFail);

    void ToggleBoxes(bool fromTrayClick = false);
    void ShowBoxesAnimated(bool raiseTopmost, bool fromTray = false, bool preserveSourceForeground = false);
    void HideBoxesAnimated();
    void ReattachBoxesToDesktop(bool forceBottom = false);
    void RaiseBoxesToForeground(bool fromTray = false);
    void RaiseBoxesAboveWindows(ui::BoxWindow* activeBox);
    void PlaceBoxesDirectlyBelow(HWND anchorHwnd);
    void ClearLaunchPin();
    bool IsSameLaunchedWindow(HWND fg, bool fgIsSettings) const;
    std::vector<HWND> CollectBoxHwnds() const;
    static bool IsExplorerFolderWindow(HWND hwnd);
    static bool IsDesktopBackgroundWindow(HWND hwnd);
    static bool IsTaskbarOnlyWindow(HWND hwnd);
    void RecordDesktopDismiss();
    bool ConsumeDesktopDismissForDoubleClick(POINT pt);
    void SyncSettingsGuestLayer();
    void ReleaseSettingsGuestLayer();
    void ClampBoxesToDisplay();
    void OnForegroundChanged(HWND fg);
    static void CALLBACK WinEventProcStatic(
        HWINEVENTHOOK hook,
        DWORD event,
        HWND hwnd,
        LONG idObject,
        LONG idChild,
        DWORD dwEventThread,
        DWORD dwmsEventTime);
    void ScheduleBlurCheck();
    void PerformBlurCheck();
    bool IsOurWindow(HWND hwnd) const;
    bool IsDesktopOrTaskbarWindow(HWND hwnd) const;
    bool IsForegroundLocal(HWND fg) const;
    bool AnyBoxBlockingBlur() const;
    std::vector<dbl::win::AnimatedWindow> BuildAnimatedWindowList() const;

    void ShowTrayMenu(POINT screenPt);
    void HandleCreateManagedBox();
    void HandleMapExistingFolder();
    void HandleHideBox(ui::BoxWindow* target);
    void HandleDeleteBox(ui::BoxWindow* target);
    void SetBoxHidden(const std::wstring& boxId, bool hidden);
    std::vector<ui::BoxSummary> CollectBoxSummaries() const;
    void NotifySettingsBoxesChanged();
    void HandleOpenSettings();
    void HandleSettingsClosed(uint64_t expectedGen);
    void HandlePreviewAnimation();
    void HandleCustomMessage(UINT msg, WPARAM wp, LPARAM lp);
    void HandleTimer(UINT_PTR timerId);

    void OnSmokeMidTimer();

    HINSTANCE hInstance_ = nullptr;
    HICON appIcon_ = nullptr;
    LaunchOptions options_;

    std::unique_ptr<ConfigStore> configStore_;
    AppSettings settings_;
    std::vector<BoxConfig> boxConfigs_;
    std::vector<std::unique_ptr<ui::BoxWindow>> boxes_;

    ui::SharedD2D sharedD2D_;
    dbl::fs::IconCache iconCache_;
    dbl::win::HotkeyTray hotkeyTray_;
    dbl::win::AnimationDriver animDriver_;
    dbl::win::DesktopDoubleClickWatcher desktopDoubleClick_;
    std::unique_ptr<ui::SettingsWindow> settingsWin_;

    bool boxesVisible_ = false;
    bool boxesRaised_ = false;
    bool raisingBoxes_ = false;
    bool raisedFromTray_ = false;
    bool settingsRaisedGuest_ = false;
    bool trayMenuActive_ = false;
    bool smokeHidOnce_ = false;
    bool shuttingDown_ = false;
    int externalModalDepth_ = 0;
    uint64_t settingsGen_ = 0;
    uint64_t lastSaveFailWarnMs_ = 0;
    bool hotkeySuspendedForRecording_ = false;
    bool settingsSavePending_ = false;
    uint64_t lastTaskbarBlurHideMs_ = 0;
    uint64_t lastDesktopBlurHideMs_ = 0;
    POINT lastDesktopBlurHidePt_{};
    bool hasLastDesktopBlurHide_ = false;
    uint64_t trayRightClickGuardUntilMs_ = 0;
    uint64_t pendingLaunchUntilMs_ = 0;
    uint64_t launchStartedMs_ = 0;
    ui::BoxWindow* launchSourceBox_ = nullptr;
    HWND launchPrevFg_ = nullptr;
    HWND pinnedBelowHwnd_ = nullptr;
    DWORD pinnedBelowPid_ = 0;
    bool previewActive_ = false;
    uint64_t previewGen_ = 0;
    bool previewRestoreWasVisible_ = false;
    bool previewHadSettingsOpen_ = false;
    RECT lastVirtualScreenRect_{};
    int lastMonitorCount_ = 0;
    HWINEVENTHOOK fgEventHook_ = nullptr;
    static AppController* s_instance_;
    HICON colorTrayIcon_ = nullptr;
    HICON monoLightTrayIcon_ = nullptr;
    HICON monoDarkTrayIcon_ = nullptr;
};

} // namespace dbl::app
