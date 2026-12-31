#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/Types.h"
#include "fs/DragDrop.h"
#include "fs/FolderWatcher.h"
#include "fs/IconCache.h"
#include "fs/ShellContextMenu.h"
#include "win/SnapCalculator.h"

namespace dbl::ui {

// Shared lightweight Direct2D / DirectWrite factories and text formats.
// Owned once by AppController so N BoxWindows never duplicate factories.
struct SharedD2D {
    ID2D1Factory* d2dFactory = nullptr;
    IDWriteFactory* dwriteFactory = nullptr;
    IDWriteTextFormat* fmtTitle = nullptr;
    IDWriteTextFormat* fmtItemGrid = nullptr;
    IDWriteTextFormat* fmtItemList = nullptr;
    IDWriteTextFormat* fmtMeta = nullptr;
    IDWriteTextFormat* fmtBadge = nullptr;

    // Single shared 32-bit DIB scratch buffer reused by all BoxWindows on the UI thread.
    // Eliminates (N-1) full-window DIB allocations; released cleanly on hide/idle.
    HDC scratchDc = nullptr;
    HBITMAP scratchBmp = nullptr;
    HBITMAP scratchOldBmp = nullptr;
    int scratchW = 0;
    int scratchH = 0;

    bool Initialize();
    void Shutdown();
    bool EnsureScratchDC(HWND hwnd, int w, int h);
    void DiscardScratchDC();
    bool IsValid() const { return d2dFactory != nullptr && dwriteFactory != nullptr; }
};

class BoxWindow;

struct BoxWindowCallbacks {
    std::function<void(BoxWindow* win)> onGeometryChanged;
    std::function<void(BoxWindow* win)> onConfigChanged;
    std::function<void(BoxWindow* win)> onActivated;
    std::function<void(BoxWindow* win)> onDeactivated;
    std::function<void(BoxWindow* win)> onRequestCreateBox;
    std::function<void(BoxWindow* win)> onRequestMapFolder;
    std::function<void(BoxWindow* win)> onRequestHideBox;
    std::function<void(BoxWindow* win)> onRequestDeleteBox;
    std::function<void(BoxWindow* win)> onRequestOpenSettings;
    std::function<void(BoxWindow* win)> onItemLaunched;
    std::function<std::vector<dbl::win::SnapTarget>(BoxWindow* self)> onGetSnapTargets;
};

class BoxWindow {
public:
    BoxWindow(
        const BoxConfig& cfg,
        SharedD2D* d2d,
        dbl::fs::IconCache* iconCache,
        BoxWindowCallbacks callbacks);
    ~BoxWindow();

    BoxWindow(const BoxWindow&) = delete;
    BoxWindow& operator=(const BoxWindow&) = delete;

    bool Create(HINSTANCE hInstance, const AppSettings& settings, bool initiallyVisible);
    void Destroy();

    HWND GetHwnd() const { return hwnd_; }
    const BoxConfig& GetConfig() const { return config_; }
    BoxConfig& GetMutableConfig() { return config_; }
    const std::wstring& GetCurrentDir() const { return currentDir_; }

    void UpdateConfig(const BoxConfig& cfg, bool reloadDir = true);
    void ApplySettings(const AppSettings& settings, bool forceRedraw = true);
    void RefreshDirectory();
    void StartInlineTitleRename();
    void SyncConfigFromWindowRect();

    // Releases cached D2D bitmaps, brushes, and render target when hidden to minimize RAM.
    void ReleaseGraphicsOnHide();
    void OnBoxesHidden(PerformanceMode mode);

    void SetBlurBlocked(bool blocked) { externalBlurBlock_ = blocked; }
    bool IsBlockingBlur() const { return blurBlockDepth_ > 0 || externalBlurBlock_ || shellMenuRunning_; }

    void Invalidate();

    static bool RegisterWindowClass(HINSTANCE hInstance);
    static constexpr const wchar_t* kWindowClassName = L"DeskBoxLite_BoxWndClass";

private:
    struct LocalBitmap {
        ID2D1Bitmap* bmp = nullptr;
        uint64_t generation = 0;
    };

    enum class HeaderButton {
        None,
        Lock,
        ViewToggle,
        Sort,
        OpenExplorer,
        More
    };

    enum class RenameMode {
        None,
        BoxTitle,
        FileEntry
    };

    struct LayoutMetrics {
        float width = 0.0f;
        float height = 0.0f;
        float headerH = 38.0f;
        float viewportTop = 39.0f;
        float viewportBottom = 0.0f;
        float viewportLeft = 0.0f;
        float viewportRight = 0.0f;
        float contentW = 0.0f;
        float contentH = 0.0f;
        int gridCols = 1;
        float gridCellW = 84.0f;
        float gridCellH = 92.0f;
        float totalContentH = 0.0f;
        float maxScroll = 0.0f;
        D2D1_RECT_F titleRect{};
        D2D1_RECT_F btnLockRect{};
        D2D1_RECT_F btnViewRect{};
        D2D1_RECT_F btnSortRect{};
        D2D1_RECT_F btnOpenRect{};
        D2D1_RECT_F btnMoreRect{};
        D2D1_RECT_F scrollbarTrack{};
        D2D1_RECT_F scrollbarThumb{};
        bool hasScrollbar = false;
    };

    static LRESULT CALLBACK WndProcStatic(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    static LRESULT CALLBACK RenameEditSubclassProc(
        HWND hwnd,
        UINT msg,
        WPARAM wp,
        LPARAM lp,
        UINT_PTR subclassId,
        DWORD_PTR refData);

    bool EnsureRenderTarget(int w, int h);
    void DiscardRenderTarget();
    void DiscardBitmaps();
    ID2D1Bitmap* GetOrCreateItemBitmap(const FileEntry& entry, int iconPx);
    D2D1_COLOR_F Accent(float alpha = 1.0f) const;
    std::wstring DisplayNameFor(const FileEntry& entry) const;
    void ActivateEntry(int index);
    void ApplyPerformanceAndFileSettings();

    LayoutMetrics ComputeLayout() const;
    int HitTestItem(float dipX, float dipY, const LayoutMetrics& lm) const;
    int ComputeReorderInsertIndex(float dipX, float dipY, const LayoutMetrics& lm) const;
    void SnapshotCustomOrderFromEntries();
    HeaderButton HitTestHeaderButton(float dipX, float dipY, const LayoutMetrics& lm) const;
    D2D1_RECT_F GetItemRect(int index, const LayoutMetrics& lm) const;
    D2D1_RECT_F GetHeaderButtonRect(HeaderButton btn, const LayoutMetrics& lm) const;
    std::wstring HeaderButtonTooltipText(HeaderButton btn) const;
    struct ScopedBlurBlock {
        BoxWindow* self = nullptr;
        explicit ScopedBlurBlock(BoxWindow* s) : self(s) {
            if (self) ++self->blurBlockDepth_;
        }
        ~ScopedBlurBlock() {
            if (self && self->blurBlockDepth_ > 0) --self->blurBlockDepth_;
        }
        ScopedBlurBlock(const ScopedBlurBlock&) = delete;
        ScopedBlurBlock& operator=(const ScopedBlurBlock&) = delete;
    };

    void CheckDeferredDeactivation();
    void StopReorderAutoScroll();
    void UpdateReorderAutoScroll(int py);
    bool IsCutEntry(const FileEntry& entry) const;
    void SyncCutPathsFromClipboard();
    void EnsureItemVisible(int index);

    void Render(HDC targetHdc);
    void DrawHeader(const LayoutMetrics& lm, bool isDark);
    void DrawItems(const LayoutMetrics& lm, bool isDark);
    void DrawGridItem(int index, const D2D1_RECT_F& cell, bool isDark);
    void DrawListItem(int index, const D2D1_RECT_F& row, bool isDark);
    void DrawScrollbar(const LayoutMetrics& lm, bool isDark);
    void DrawEmptyState(const LayoutMetrics& lm, bool isDark);
    void DrawReorderIndicator(const LayoutMetrics& lm, bool isDark);
    void DrawDragOverlay(const LayoutMetrics& lm, bool isDark);
    void DrawTooltipPill(const LayoutMetrics& lm, bool isDark);
    void DrawHeaderButtonTooltip(const LayoutMetrics& lm, bool isDark);
    void DrawPlaceholderIcon(const D2D1_RECT_F& rect, bool isDir, bool isDark);
    void DrawVectorLock(const D2D1_RECT_F& r, const D2D1_COLOR_F& col, bool locked);
    void DrawVectorFolder(const D2D1_RECT_F& r, const D2D1_COLOR_F& col, bool filled);
    void DrawVectorGrid(const D2D1_RECT_F& r, const D2D1_COLOR_F& col);
    void DrawVectorList(const D2D1_RECT_F& r, const D2D1_COLOR_F& col);
    void DrawVectorSort(const D2D1_RECT_F& r, const D2D1_COLOR_F& col);
    void DrawVectorExternal(const D2D1_RECT_F& r, const D2D1_COLOR_F& col);
    void DrawVectorMore(const D2D1_RECT_F& r, const D2D1_COLOR_F& col);

    void OnMouseMove(int px, int py);
    void OnNcMouseMove(int screenX, int screenY);
    void UpdateHoverState(int px, int py);
    void OnMouseLeave();
    void OnLButtonDown(int px, int py, WPARAM keys);
    void OnLButtonUp(int px, int py);
    void OnLButtonDblClk(int px, int py);
    void OnRButtonUp(int px, int py);
    void OnMouseWheel(int delta);
    void OnKeyDown(WPARAM vk);
    void OnTimer(UINT_PTR timerId);

    void HandleHeaderButtonClick(HeaderButton btn);
    void ShowSortMenu(POINT screenPt);
    void ShowMoreMenu(POINT screenPt);
    void ShowEmptyContextMenu(POINT screenPt);
    void ShowItemContextMenu(POINT screenPt);
    void LaunchShellContextMenuProcess(const std::vector<std::wstring>& paths, POINT screenPt, bool extended);
    void PollShellMenuProcess();
    void CleanupShellMenuProcess(bool terminateIfRunning);
    void BuildCommonBoxMenuItems(HMENU menu);
    void HandleCommonBoxMenuCommand(UINT cmdId);

    void OpenSelectedItems();
    void DeleteSelectedItems();
    void CopyOrCutSelected(bool cut);
    void PasteIntoCurrentDir();
    void SelectAllItems();
    void SelectRange(int from, int to);
    std::vector<std::wstring> GetSelectedPaths() const;
    std::vector<int> GetOrderedSelection() const;

    void StartInlineFileRename(int index);
    void BeginInlineEdit(const D2D1_RECT_F& dipRect, const std::wstring& initialText, bool selectBaseName);
    void CommitInlineRename();
    void CancelInlineRename();
    void DestroyInlineEdit();

    void StartHoverAnim(bool show);
    void StartTooltipTimer(UINT delayMs = 480);
    void StopTooltipTimer(bool resetGrace = true);

    void UpdateDropTargetDir();
    float ToDip(int px) const { return static_cast<float>(px) * 96.0f / static_cast<float>(dpi_ > 0 ? dpi_ : 96); }
    int ToPx(float dip) const { return static_cast<int>(std::lround(dip * static_cast<float>(dpi_ > 0 ? dpi_ : 96) / 96.0f)); }
    std::wstring FormatCompactDate(uint64_t fileTimeTicks) const;

    static constexpr UINT_PTR kTimerHoverAnim = 3001;
    static constexpr UINT_PTR kTimerTooltip = 3002;
    static constexpr UINT_PTR kTimerHeaderTooltipFade = 3003;
    static constexpr UINT_PTR kTimerIconBatch = 3004;
    static constexpr UINT_PTR kTimerToastHide = 3005;
    static constexpr UINT_PTR kTimerReorderAutoScroll = 3006;
    static constexpr UINT_PTR kTimerShellMenuWatch = 3007;

    void ShowToast(const std::wstring& message, UINT durationMs = 2200);
    void DrawToastPill(const LayoutMetrics& lm, bool isDark);

    std::wstring toastText_;
    bool iconBatchPending_ = false;
    int rtRecreateRetries_ = 0;

    BoxConfig config_;
    AppSettings settings_;
    SharedD2D* d2d_ = nullptr;
    dbl::fs::IconCache* iconCache_ = nullptr;
    BoxWindowCallbacks callbacks_;

    HINSTANCE hInstance_ = nullptr;
    HWND hwnd_ = nullptr;
    UINT dpi_ = 96;

    std::wstring currentDir_;
    std::vector<FileEntry> entries_;
    std::unordered_set<int> selected_;
    int anchorIndex_ = -1;
    int focusedIndex_ = -1;
    int hoveredIndex_ = -1;
    HeaderButton hoveredBtn_ = HeaderButton::None;

    float scrollOffset_ = 0.0f;
    bool mouseInside_ = false;
    bool trackingLeave_ = false;
    bool trackingNcLeave_ = false;
    float headerActionsAlpha_ = 0.0f;
    bool headerActionsTargetShow_ = false;

    bool draggingScrollbar_ = false;
    float scrollbarDragOffset_ = 0.0f;

    bool mouseDownOnItem_ = false;
    int mouseDownItemIndex_ = -1;
    POINT mouseDownPt_{};

    bool reorderDragActive_ = false;
    int reorderInsertIndex_ = -1;

    bool marqueeActive_ = false;
    POINT marqueeStartPt_{};
    POINT marqueeCurrPt_{};
    std::unordered_set<int> marqueeBaseSelection_;

    bool dragHoverActive_ = false;
    bool dragHoverSameDirBlocked_ = false;
    DWORD dragHoverEffect_ = DROPEFFECT_NONE;
    std::unordered_set<std::wstring> cutPathsLower_;
    int reorderScrollVelocity_ = 0;

    std::vector<dbl::win::SnapTarget> snapTargets_;
    POINT dragStartCursor_{};
    RECT dragStartRect_{};
    std::optional<dbl::win::SnapMatch> stickySnapH_;
    std::optional<dbl::win::SnapMatch> stickySnapV_;

    int blurBlockDepth_ = 0;
    bool renameHoldingBlur_ = false;
    bool externalBlurBlock_ = false;

    bool tooltipVisible_ = false;
    int tooltipIndex_ = -1;
    bool headerTooltipVisible_ = false;
    HeaderButton headerTooltipBtn_ = HeaderButton::None;
    float headerTooltipAlpha_ = 0.0f;
    uint64_t lastHeaderTooltipHideMs_ = 0;

    RenameMode renameMode_ = RenameMode::None;
    int renameItemIndex_ = -1;
    std::wstring renameOldPath_;
    HWND renameEditHwnd_ = nullptr;
    HBRUSH renameBgBrush_ = nullptr;
    D2D1_RECT_F renamePillRect_{};
    bool renameFinalizing_ = false;

    // Graphics resources (Software D2D DC render target sharing SharedD2D's single DIBSection)
    ID2D1DCRenderTarget* rt_ = nullptr;
    ID2D1SolidColorBrush* brush_ = nullptr;
    std::unordered_map<std::wstring, LocalBitmap> bitmaps_;

    // File system integration
    dbl::fs::FolderWatcher watcher_;
    dbl::fs::ShellContextMenu shellMenu_;
    HANDLE shellMenuChildProc_ = nullptr;
    HANDLE shellMenuReadyEvent_ = nullptr;
    uint64_t shellMenuStartMs_ = 0;
    bool shellMenuShown_ = false;
    bool shellMenuRunning_ = false;
    dbl::fs::BoxDropTarget* dropTarget_ = nullptr;
};

} // namespace dbl::ui
