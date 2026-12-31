#include "ui/BoxWindow.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>

#include "fs/FileOperations.h"
#include "ui/FluentPopupMenu.h"
#include "win/Backdrop.h"
#include "win/DesktopLayer.h"

namespace dbl::ui {

namespace {

template <typename T>
inline void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

constexpr float kHeaderHeight = 38.0f;
constexpr float kPadX = 6.0f;
constexpr float kPadY = 6.0f;
constexpr float kBaseGridCellW = 72.0f;
constexpr float kBaseGridCellH = 82.0f;
constexpr float kGridIconSize = 40.0f;
constexpr float kBaseListRowH = 28.0f;
constexpr float kListIconSize = 20.0f;
constexpr float kBtnSize = 26.0f;
constexpr float kBtnGap = 2.0f;
constexpr float kScrollbarW = 6.0f;
constexpr float kWheelStep = 48.0f;
constexpr int kMinWindowW = 220;
constexpr int kMinWindowH = 180;

constexpr UINT_PTR kRenameSubclassId = 1;

// Box context menu IDs
enum BoxMenuCmd : UINT {
    kCmdRefresh = 1001,
    kCmdNewFolder = 1002,
    kCmdPaste = 1003,
    kCmdViewGrid = 1010,
    kCmdViewList = 1011,
    kCmdSortName = 1020,
    kCmdSortDate = 1021,
    kCmdSortSize = 1022,
    kCmdSortType = 1023,
    kCmdSortAsc = 1024,
    kCmdSortDesc = 1025,
    kCmdSortCustom = 1026,
    kCmdOpenExplorer = 1030,
    kCmdRenameBox = 1040,
    kCmdChangeFolder = 1041,
    kCmdLockPosition = 1042,
    kCmdLockSize = 1043,
    kCmdCreateBox = 1050,
    kCmdMapFolder = 1051,
    kCmdOpenSettings = 1052,
    kCmdHideBox = 1059,
    kCmdDeleteBox = 1060,
    // Fast two-tier item context menu IDs
    kCmdItemOpen = 1101,
    kCmdItemShowInExplorer = 1102,
    kCmdItemCut = 1103,
    kCmdItemCopy = 1104,
    kCmdItemCopyPath = 1105,
    kCmdItemRename = 1106,
    kCmdItemDelete = 1107,
    kCmdItemProperties = 1108,
    kCmdItemShowMore = 1109,
    kCmdItemEmptyRecycleBin = 1110,
};

std::wstring ToLowerCopy(std::wstring s) {
    for (wchar_t& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return s;
}

bool ClipboardHasMoveEffect() {
    if (!IsClipboardFormatAvailable(CF_HDROP)) {
        return false;
    }
    static UINT fmt = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    if (fmt == 0 || !IsClipboardFormatAvailable(fmt)) {
        return false;
    }
    if (!OpenClipboard(nullptr)) {
        return false;
    }
    bool isMove = false;
    HANDLE hEffect = GetClipboardData(fmt);
    if (hEffect && GlobalSize(hEffect) >= sizeof(DWORD)) {
        const auto* eff = static_cast<const DWORD*>(GlobalLock(hEffect));
        if (eff) {
            isMove = (*eff & DROPEFFECT_MOVE) != 0 && (*eff & DROPEFFECT_COPY) == 0;
            GlobalUnlock(hEffect);
        }
    }
    CloseClipboard();
    return isMove;
}

std::wstring JoinPathsForClipboard(const std::vector<std::wstring>& paths) {
    std::wstring joined;
    for (size_t i = 0; i < paths.size(); ++i) {
        if (i > 0) {
            joined.append(L"\r\n");
        }
        joined.append(paths[i]);
    }
    return joined;
}

bool PtInRectF(const D2D1_RECT_F& r, float x, float y) {
    return x >= r.left && x < r.right && y >= r.top && y < r.bottom;
}

bool SnapMatchChanged(
    const std::optional<dbl::win::SnapMatch>& a,
    const std::optional<dbl::win::SnapMatch>& b) {
    if (a.has_value() != b.has_value()) return true;
    if (!a.has_value()) return false;
    return a->sourceEdge != b->sourceEdge ||
           a->targetEdge != b->targetEdge ||
           a->targetHwnd != b->targetHwnd ||
           a->coordinate != b->coordinate;
}

D2D1_COLOR_F TextPrimary(bool isDark, float alpha = 1.0f) {
    return isDark
        ? D2D1::ColorF(244.0f / 255.0f, 244.0f / 255.0f, 246.0f / 255.0f, alpha)
        : D2D1::ColorF(26.0f / 255.0f, 26.0f / 255.0f, 30.0f / 255.0f, alpha);
}

D2D1_COLOR_F TextMuted(bool isDark, float alpha = 0.72f) {
    return isDark
        ? D2D1::ColorF(210.0f / 255.0f, 212.0f / 255.0f, 220.0f / 255.0f, alpha)
        : D2D1::ColorF(72.0f / 255.0f, 76.0f / 255.0f, 84.0f / 255.0f, alpha);
}

D2D1_COLOR_F HoverFill(bool isDark) {
    return isDark
        ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.075f)
        : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.048f);
}

D2D1_COLOR_F DividerColor(bool isDark) {
    return isDark
        ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.09f)
        : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.08f);
}

IDWriteTextFormat* CreateTextFormat(
    IDWriteFactory* dw,
    float size,
    DWRITE_FONT_WEIGHT weight,
    DWRITE_TEXT_ALIGNMENT hAlign,
    DWRITE_PARAGRAPH_ALIGNMENT vAlign,
    bool singleLine,
    bool withEllipsis) {
    IDWriteTextFormat* fmt = nullptr;
    HRESULT hr = dw->CreateTextFormat(
        L"Microsoft YaHei UI",
        nullptr,
        weight,
        DWRITE_FONT_STYLE_NORMAL,
        DWRITE_FONT_STRETCH_NORMAL,
        size,
        L"zh-CN",
        &fmt);
    if (FAILED(hr) || !fmt) {
        hr = dw->CreateTextFormat(
            L"Segoe UI",
            nullptr,
            weight,
            DWRITE_FONT_STYLE_NORMAL,
            DWRITE_FONT_STRETCH_NORMAL,
            size,
            L"zh-CN",
            &fmt);
    }
    if (!fmt) return nullptr;

    fmt->SetTextAlignment(hAlign);
    fmt->SetParagraphAlignment(vAlign);
    fmt->SetWordWrapping(singleLine ? DWRITE_WORD_WRAPPING_NO_WRAP : DWRITE_WORD_WRAPPING_WRAP);

    if (withEllipsis) {
        DWRITE_TRIMMING trimming{};
        trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
        IDWriteInlineObject* ellipsis = nullptr;
        if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(fmt, &ellipsis)) && ellipsis) {
            fmt->SetTrimming(&trimming, ellipsis);
            ellipsis->Release();
        }
    }
    return fmt;
}

} // namespace

// ============================================================================
// SharedD2D
// ============================================================================

bool SharedD2D::Initialize() {
    Shutdown();
    HRESULT hr = D2D1CreateFactory(
        D2D1_FACTORY_TYPE_SINGLE_THREADED,
        &d2dFactory);
    if (FAILED(hr) || !d2dFactory) {
        Shutdown();
        return false;
    }

    hr = DWriteCreateFactory(
        DWRITE_FACTORY_TYPE_SHARED,
        __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(&dwriteFactory));
    if (FAILED(hr) || !dwriteFactory) {
        Shutdown();
        return false;
    }

    fmtTitle = CreateTextFormat(
        dwriteFactory, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true, true);
    fmtItemGrid = CreateTextFormat(
        dwriteFactory, 11.5f, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, false, true);
    fmtItemList = CreateTextFormat(
        dwriteFactory, 12.5f, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true, true);
    fmtMeta = CreateTextFormat(
        dwriteFactory, 11.0f, DWRITE_FONT_WEIGHT_NORMAL,
        DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true, false);
    fmtBadge = CreateTextFormat(
        dwriteFactory, 12.0f, DWRITE_FONT_WEIGHT_MEDIUM,
        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);

    return fmtTitle && fmtItemGrid && fmtItemList && fmtMeta && fmtBadge;
}

void SharedD2D::DiscardScratchDC() {
    if (scratchDc) {
        if (scratchOldBmp) {
            SelectObject(scratchDc, scratchOldBmp);
            scratchOldBmp = nullptr;
        }
        if (scratchBmp) {
            DeleteObject(scratchBmp);
            scratchBmp = nullptr;
        }
        DeleteDC(scratchDc);
        scratchDc = nullptr;
    }
    scratchW = 0;
    scratchH = 0;
}

bool SharedD2D::EnsureScratchDC(HWND hwnd, int w, int h) {
    if (w <= 0 || h <= 0) return false;
    if (!scratchDc) {
        HDC screenDc = GetDC(hwnd);
        scratchDc = CreateCompatibleDC(screenDc);
        ReleaseDC(hwnd, screenDc);
        if (!scratchDc) return false;
    }
    if (!scratchBmp || scratchW < w || scratchH < h) {
        const int newW = std::max(scratchW, w);
        const int newH = std::max(scratchH, h);
        if (scratchOldBmp) {
            SelectObject(scratchDc, scratchOldBmp);
            scratchOldBmp = nullptr;
        }
        if (scratchBmp) {
            DeleteObject(scratchBmp);
            scratchBmp = nullptr;
        }

        BITMAPINFO bmi{};
        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bmi.bmiHeader.biWidth = newW;
        bmi.bmiHeader.biHeight = -newH; // top-down DIB
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void* bits = nullptr;
        scratchBmp = CreateDIBSection(scratchDc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!scratchBmp) {
            scratchW = 0;
            scratchH = 0;
            return false;
        }
        scratchOldBmp = static_cast<HBITMAP>(SelectObject(scratchDc, scratchBmp));
        scratchW = newW;
        scratchH = newH;
    }
    return true;
}

void SharedD2D::Shutdown() {
    DiscardScratchDC();
    SafeRelease(fmtTitle);
    SafeRelease(fmtItemGrid);
    SafeRelease(fmtItemList);
    SafeRelease(fmtMeta);
    SafeRelease(fmtBadge);
    SafeRelease(dwriteFactory);
    SafeRelease(d2dFactory);
}

// ============================================================================
// BoxWindow Lifecycle
// ============================================================================

bool BoxWindow::RegisterWindowClass(HINSTANCE hInstance) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &BoxWindow::WndProcStatic;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kWindowClassName;
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    return true;
}

BoxWindow::BoxWindow(
    const BoxConfig& cfg,
    SharedD2D* d2d,
    dbl::fs::IconCache* iconCache,
    BoxWindowCallbacks callbacks)
    : config_(cfg),
      d2d_(d2d),
      iconCache_(iconCache),
      callbacks_(std::move(callbacks)),
      currentDir_(dbl::fs::NormalizePath(cfg.folderPath)) {
}

BoxWindow::~BoxWindow() {
    Destroy();
}

bool BoxWindow::Create(HINSTANCE hInstance, const AppSettings& settings, bool initiallyVisible) {
    hInstance_ = hInstance;
    settings_ = settings;

    if (!RegisterWindowClass(hInstance)) {
        return false;
    }

    RECT rc{
        config_.x,
        config_.y,
        config_.x + std::max(config_.width, kMinWindowW),
        config_.y + std::max(config_.height, kMinWindowH)
    };
    rc = dbl::win::ClampRectToWorkArea(rc);
    config_.x = rc.left;
    config_.y = rc.top;
    config_.width = rc.right - rc.left;
    config_.height = rc.bottom - rc.top;

    hwnd_ = CreateWindowExW(
        WS_EX_TOOLWINDOW,
        kWindowClassName,
        config_.title.c_str(),
        WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
        config_.x,
        config_.y,
        config_.width,
        config_.height,
        nullptr,
        nullptr,
        hInstance,
        this);
    if (!hwnd_) {
        return false;
    }

    dpi_ = GetDpiForWindow(hwnd_);
    if (dpi_ == 0) dpi_ = 96;

    dbl::win::EnsureToolWindowExStyle(hwnd_);
    dbl::win::SetTransitionsDisabled(hwnd_, true);

    bool isDark = ResolveIsDark(settings_.themeMode);
    dbl::win::ApplyWindowBackdrop(
        hwnd_, settings_.material, settings_.cornerStyle,
        isDark, settings_.showBorder, settings_.backgroundOpacity,
        true, GetEffectiveAccentRgb(settings_));
    ApplyPerformanceAndFileSettings();

    // Drag-and-drop target
    dropTarget_ = new dbl::fs::BoxDropTarget(
        currentDir_,
        hwnd_,
        [this](bool hovering, DWORD effect) {
            const bool sameDir = dropTarget_ && dropTarget_->IsSameDirBlocked();
            if (dragHoverActive_ != hovering || dragHoverEffect_ != effect || dragHoverSameDirBlocked_ != sameDir) {
                dragHoverActive_ = hovering;
                dragHoverEffect_ = effect;
                dragHoverSameDirBlocked_ = sameDir;
                Invalidate();
            }
        },
        [this](DWORD /*effect*/) {
            dragHoverActive_ = false;
            dragHoverSameDirBlocked_ = false;
            dragHoverEffect_ = DROPEFFECT_NONE;
            RefreshDirectory();
        });
    dropTarget_->SetBlurBlockCallback([this](bool active) {
        if (active) {
            ++blurBlockDepth_;
        } else {
            if (blurBlockDepth_ > 0) --blurBlockDepth_;
            CheckDeferredDeactivation();
        }
    });
    dropTarget_->SetDropResultCallback([this](dbl::fs::FileOpResult result) {
        if (result == dbl::fs::FileOpResult::Failed) {
            ShowToast(L"拖入失败，请检查目标目录权限或磁盘空间");
        } else if (result == dbl::fs::FileOpResult::NoOp) {
            ShowToast(L"文件已在当前文件夹（按 Ctrl 复制）");
        }
    });
    RegisterDragDrop(hwnd_, dropTarget_);

    RefreshDirectory();

    if (initiallyVisible) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        UpdateWindow(hwnd_);
    }

    return true;
}

void BoxWindow::Destroy() {
    StopTooltipTimer(true);
    DestroyInlineEdit();
    CleanupShellMenuProcess(true);
    watcher_.Stop();
    ReleaseGraphicsOnHide();

    if (hwnd_) {
        RevokeDragDrop(hwnd_);
        KillTimer(hwnd_, kTimerHoverAnim);
        KillTimer(hwnd_, kTimerTooltip);
        KillTimer(hwnd_, kTimerHeaderTooltipFade);
        KillTimer(hwnd_, kTimerIconBatch);
        KillTimer(hwnd_, kTimerToastHide);
        KillTimer(hwnd_, kTimerReorderAutoScroll);
        KillTimer(hwnd_, kTimerShellMenuWatch);
        HWND h = hwnd_;
        hwnd_ = nullptr;
        DestroyWindow(h);
    }
    iconBatchPending_ = false;
    reorderScrollVelocity_ = 0;
    toastText_.clear();

    if (dropTarget_) {
        dropTarget_->Release();
        dropTarget_ = nullptr;
    }
}

void BoxWindow::UpdateConfig(const BoxConfig& cfg, bool reloadDir) {
    bool pathChanged = !dbl::fs::ArePathsEqual(config_.folderPath, cfg.folderPath);
    config_ = cfg;
    if (hwnd_) {
        SetWindowTextW(hwnd_, config_.title.c_str());
    }
    if (reloadDir || pathChanged) {
        currentDir_ = dbl::fs::NormalizePath(config_.folderPath);
        if (pathChanged) {
            selected_.clear();
            anchorIndex_ = -1;
            focusedIndex_ = -1;
            hoveredIndex_ = -1;
        }
        scrollOffset_ = 0.0f;
        UpdateDropTargetDir();
        RefreshDirectory();
    } else {
        dbl::fs::SortEntries(entries_, config_.sortField, config_.sortAscending, &config_.customOrder);
        Invalidate();
    }
}

void BoxWindow::ApplySettings(const AppSettings& settings, bool forceRedraw) {
    bool showThumbsChanged = (settings.showImageThumbnails != settings_.showImageThumbnails);
    bool spacingChanged = (settings.itemSpacing != settings_.itemSpacing);
    bool backdropChanged =
        (settings.material != settings_.material) ||
        (settings.cornerStyle != settings_.cornerStyle) ||
        (settings.themeMode != settings_.themeMode) ||
        (settings.showBorder != settings_.showBorder) ||
        (settings.backgroundOpacity != settings_.backgroundOpacity) ||
        (settings.accentColorMode != settings_.accentColorMode) ||
        (settings.customAccentColor != settings_.customAccentColor);
    settings_ = settings;
    if (!hwnd_) return;
    bool isDark = ResolveIsDark(settings_.themeMode);
    if (backdropChanged) {
        dbl::win::ApplyWindowBackdrop(
            hwnd_, settings_.material, settings_.cornerStyle,
            isDark, settings_.showBorder, settings_.backgroundOpacity,
            true, GetEffectiveAccentRgb(settings_));
    }
    ApplyPerformanceAndFileSettings();
    if (showThumbsChanged) {
        DiscardBitmaps();
    }
    if (spacingChanged) {
        LayoutMetrics lm = ComputeLayout();
        scrollOffset_ = std::clamp(scrollOffset_, 0.0f, lm.maxScroll);
    }
    if (renameEditHwnd_ && backdropChanged) {
        if (renameBgBrush_) {
            DeleteObject(renameBgBrush_);
            renameBgBrush_ = nullptr;
        }
        renameBgBrush_ = CreateSolidBrush(isDark ? RGB(42, 42, 50) : RGB(252, 252, 254));
        InvalidateRect(renameEditHwnd_, nullptr, TRUE);
    }
    if (forceRedraw) {
        Invalidate();
    }
}

void BoxWindow::ApplyPerformanceAndFileSettings() {
    if (dropTarget_) {
        dropTarget_->SetDropAction(settings_.dropAction);
    }
    if (iconCache_) {
        iconCache_->SetThumbnailsEnabled(settings_.showImageThumbnails);
        switch (settings_.performanceMode) {
            case PerformanceMode::BestExperience:
                iconCache_->SetCacheLimits(512, 160);
                break;
            case PerformanceMode::Balanced:
                iconCache_->SetCacheLimits(256, 64);
                break;
            case PerformanceMode::ResourceSaver:
            default:
                iconCache_->SetCacheLimits(128, 32);
                break;
        }
    }
    if (!settings_.showHeaderActions && headerActionsTargetShow_) {
        headerActionsTargetShow_ = false;
        headerActionsAlpha_ = 0.0f;
        if (hoveredBtn_ != HeaderButton::None) {
            hoveredBtn_ = HeaderButton::None;
        }
    }
}

void BoxWindow::RefreshDirectory() {
    std::unordered_set<std::wstring> prevSelected;
    for (int idx : selected_) {
        if (idx >= 0 && idx < static_cast<int>(entries_.size())) {
            prevSelected.insert(entries_[idx].fullPath);
        }
    }

    entries_ = dbl::fs::EnumerateDirectory(currentDir_, config_.sortField, config_.sortAscending, &config_.customOrder);
    SyncCutPathsFromClipboard();

    selected_.clear();
    for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
        if (prevSelected.count(entries_[i].fullPath)) {
            selected_.insert(i);
        }
    }
    if (hoveredIndex_ >= static_cast<int>(entries_.size())) hoveredIndex_ = -1;
    if (focusedIndex_ >= static_cast<int>(entries_.size())) focusedIndex_ = entries_.empty() ? -1 : 0;
    if (anchorIndex_ >= static_cast<int>(entries_.size())) anchorIndex_ = -1;

    if (hwnd_) {
        if (!watcher_.IsWatching() || !dbl::fs::ArePathsEqual(watcher_.GetDirectory(), currentDir_)) {
            watcher_.Start(currentDir_, hwnd_);
        }
    }

    // Clamp scroll offset to new content size
    LayoutMetrics lm = ComputeLayout();
    scrollOffset_ = std::clamp(scrollOffset_, 0.0f, lm.maxScroll);

    // Prune unused bitmaps when cache grows large; clear if still over budget
    if (bitmaps_.size() > 256) {
        if (iconCache_ && entries_.size() <= 512) {
            const int iconPx = (config_.viewMode == ViewMode::IconGrid)
                ? std::clamp(ToPx(kGridIconSize), 16, dbl::fs::IconCache::kMaxThumbSizePx)
                : std::clamp(ToPx(kListIconSize), 16, 48);
            std::unordered_set<std::wstring> keepKeys;
            keepKeys.reserve(entries_.size());
            std::shared_ptr<const dbl::fs::IconCache::CachedImage> img;
            std::wstring key;
            for (const auto& entry : entries_) {
                if (iconCache_->TryGetImagePtr(entry, iconPx, img, key) && img) {
                    auto it = bitmaps_.find(key);
                    if (it != bitmaps_.end() && it->second.generation == img->generation) {
                        keepKeys.insert(std::move(key));
                    }
                }
            }
            for (auto it = bitmaps_.begin(); it != bitmaps_.end(); ) {
                if (keepKeys.count(it->first) == 0) {
                    SafeRelease(it->second.bmp);
                    it = bitmaps_.erase(it);
                } else {
                    ++it;
                }
            }
        }
        if (bitmaps_.size() > 256) {
            DiscardBitmaps();
        }
    }

    Invalidate();
}

void BoxWindow::SyncConfigFromWindowRect() {
    if (!hwnd_ || !IsWindow(hwnd_)) return;
    RECT rc{};
    if (GetWindowRect(hwnd_, &rc)) {
        config_.x = rc.left;
        config_.y = rc.top;
        config_.width = std::max(static_cast<int>(rc.right - rc.left), kMinWindowW);
        config_.height = std::max(static_cast<int>(rc.bottom - rc.top), kMinWindowH);
    }
}

void BoxWindow::ReleaseGraphicsOnHide() {
    DiscardRenderTarget();
}

void BoxWindow::OnBoxesHidden(PerformanceMode mode) {
    switch (mode) {
        case PerformanceMode::BestExperience:
            // Keep render target and bitmaps warm for instant re-show.
            break;
        case PerformanceMode::Balanced:
            DiscardBitmaps();
            break;
        case PerformanceMode::ResourceSaver:
        default:
            ReleaseGraphicsOnHide();
            break;
    }
}

void BoxWindow::Invalidate() {
    if (hwnd_ && IsWindow(hwnd_)) {
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void BoxWindow::UpdateDropTargetDir() {
    if (dropTarget_) {
        dropTarget_->SetDestDir(currentDir_);
    }
}

void BoxWindow::CheckDeferredDeactivation() {
    if (!hwnd_ || !IsWindow(hwnd_)) return;
    HWND fg = GetForegroundWindow();
    if (fg != hwnd_ && !IsChild(hwnd_, fg) && callbacks_.onDeactivated) {
        callbacks_.onDeactivated(this);
    }
}

void BoxWindow::StopReorderAutoScroll() {
    reorderScrollVelocity_ = 0;
    if (hwnd_ && IsWindow(hwnd_)) {
        KillTimer(hwnd_, kTimerReorderAutoScroll);
    }
}

void BoxWindow::UpdateReorderAutoScroll(int py) {
    if (!reorderDragActive_ || !hwnd_) {
        StopReorderAutoScroll();
        return;
    }
    const LayoutMetrics lm = ComputeLayout();
    if (lm.maxScroll <= 0.0f) {
        StopReorderAutoScroll();
        return;
    }
    const float dipY = ToDip(py);
    const float edgeZone = 28.0f;
    int vel = 0;
    if (dipY < lm.viewportTop + edgeZone) {
        const float ratio = std::clamp((lm.viewportTop + edgeZone - dipY) / edgeZone, 0.0f, 1.0f);
        vel = -std::max(4, static_cast<int>(std::lround(6.0f + ratio * 14.0f)));
    } else if (dipY > lm.viewportBottom - edgeZone) {
        const float ratio = std::clamp((dipY - (lm.viewportBottom - edgeZone)) / edgeZone, 0.0f, 1.0f);
        vel = std::max(4, static_cast<int>(std::lround(6.0f + ratio * 14.0f)));
    }
    if (vel != 0) {
        if (reorderScrollVelocity_ == 0) {
            SetTimer(hwnd_, kTimerReorderAutoScroll, 30, nullptr);
        }
        reorderScrollVelocity_ = vel;
    } else {
        StopReorderAutoScroll();
    }
}

bool BoxWindow::IsCutEntry(const FileEntry& entry) const {
    if (cutPathsLower_.empty()) {
        return false;
    }
    return cutPathsLower_.count(ToLowerCopy(dbl::fs::NormalizePath(entry.fullPath))) > 0;
}

void BoxWindow::SyncCutPathsFromClipboard() {
    if (cutPathsLower_.empty()) {
        return;
    }
    if (!ClipboardHasMoveEffect()) {
        cutPathsLower_.clear();
    }
}

// ============================================================================
// Graphics Helpers
// ============================================================================

void BoxWindow::DiscardBitmaps() {
    for (auto& kv : bitmaps_) {
        SafeRelease(kv.second.bmp);
    }
    std::unordered_map<std::wstring, LocalBitmap>().swap(bitmaps_);
}

void BoxWindow::DiscardRenderTarget() {
    DiscardBitmaps();
    SafeRelease(brush_);
    SafeRelease(rt_);
}

bool BoxWindow::EnsureRenderTarget(int w, int h) {
    if (!hwnd_ || !d2d_ || !d2d_->IsValid() || w <= 0 || h <= 0) return false;

    if (!rt_) {
        D2D1_RENDER_TARGET_PROPERTIES rtProps = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi_),
            static_cast<float>(dpi_),
            D2D1_RENDER_TARGET_USAGE_NONE,
            D2D1_FEATURE_LEVEL_DEFAULT);

        HRESULT hr = d2d_->d2dFactory->CreateDCRenderTarget(&rtProps, &rt_);
        if (FAILED(hr) || !rt_) {
            rt_ = nullptr;
            return false;
        }

        rt_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }

    if (!brush_) {
        if (FAILED(rt_->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &brush_)) || !brush_) {
            DiscardRenderTarget();
            return false;
        }
    }

    return d2d_->EnsureScratchDC(hwnd_, w, h);
}

ID2D1Bitmap* BoxWindow::GetOrCreateItemBitmap(const FileEntry& entry, int iconPx) {
    if (!rt_ || !iconCache_) return nullptr;

    std::shared_ptr<const dbl::fs::IconCache::CachedImage> img;
    std::wstring key;
    if (!iconCache_->TryGetImagePtr(entry, iconPx, img, key) || !img) {
        iconCache_->RequestImage(entry, iconPx, hwnd_);
        return nullptr;
    }

    if (img->width <= 0 || img->height <= 0 || img->bgra.empty()) {
        return nullptr;
    }

    auto it = bitmaps_.find(key);
    if (it != bitmaps_.end() && it->second.bmp && it->second.generation == img->generation) {
        return it->second.bmp;
    }

    if (it != bitmaps_.end()) {
        SafeRelease(it->second.bmp);
    }

    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ID2D1Bitmap* bmp = nullptr;
    HRESULT hr = rt_->CreateBitmap(
        D2D1::SizeU(static_cast<UINT32>(img->width), static_cast<UINT32>(img->height)),
        img->bgra.data(),
        static_cast<UINT32>(img->width * 4),
        props,
        &bmp);
    if (SUCCEEDED(hr) && bmp) {
        bitmaps_[std::move(key)] = LocalBitmap{bmp, img->generation};
        return bmp;
    }
    return nullptr;
}

// ============================================================================
// Layout & Hit Testing
// ============================================================================

BoxWindow::LayoutMetrics BoxWindow::ComputeLayout() const {
    LayoutMetrics lm{};
    RECT rc{};
    if (hwnd_) {
        GetClientRect(hwnd_, &rc);
    }
    lm.width = ToDip(rc.right - rc.left);
    lm.height = ToDip(rc.bottom - rc.top);
    lm.headerH = kHeaderHeight;
    lm.viewportLeft = kPadX;
    lm.viewportRight = std::max(lm.viewportLeft + 1.0f, lm.width - kPadX);
    lm.viewportTop = lm.headerH + 1.0f + kPadY;
    lm.viewportBottom = std::max(lm.viewportTop + 1.0f, lm.height - kPadY);
    lm.contentW = std::max(1.0f, lm.viewportRight - lm.viewportLeft);
    lm.contentH = std::max(1.0f, lm.viewportBottom - lm.viewportTop);

    // Header buttons (right-aligned: [View] [Sort] [Open] [More] [Lock])
    float btnTop = (lm.headerH - kBtnSize) * 0.5f;
    float rx = lm.width - 8.0f;
    if (settings_.showHeaderActions || config_.positionLocked) {
        lm.btnLockRect = D2D1::RectF(rx - kBtnSize, btnTop, rx, btnTop + kBtnSize);
        rx -= kBtnSize + kBtnGap;
    }
    if (settings_.showHeaderActions) {
        lm.btnMoreRect = D2D1::RectF(rx - kBtnSize, btnTop, rx, btnTop + kBtnSize);
        rx -= kBtnSize + kBtnGap;
        lm.btnOpenRect = D2D1::RectF(rx - kBtnSize, btnTop, rx, btnTop + kBtnSize);
        rx -= kBtnSize + kBtnGap;
        lm.btnSortRect = D2D1::RectF(rx - kBtnSize, btnTop, rx, btnTop + kBtnSize);
        rx -= kBtnSize + kBtnGap;
        lm.btnViewRect = D2D1::RectF(rx - kBtnSize, btnTop, rx, btnTop + kBtnSize);
        rx -= kBtnSize + 4.0f;
    } else if (config_.positionLocked) {
        rx -= 2.0f;
    }

    const float lx = 10.0f;
    float titleRight = (headerActionsAlpha_ > 0.05f)
        ? rx
        : (config_.positionLocked ? (lm.btnLockRect.left - 4.0f) : (lm.width - 12.0f));
    lm.titleRect = D2D1::RectF(lx + 22.0f, 0.0f, std::max(lx + 40.0f, titleRight), lm.headerH);

    // Grid / List content height (scales cleanly with user-configured itemSpacing)
    const float spacing = static_cast<float>(std::clamp(settings_.itemSpacing, 0, 24));
    int count = static_cast<int>(entries_.size());
    if (config_.viewMode == ViewMode::IconGrid) {
        const float targetCellW = kBaseGridCellW + spacing;
        lm.gridCols = std::max(1, static_cast<int>(std::floor(lm.contentW / targetCellW)));
        lm.gridCellW = lm.contentW / static_cast<float>(lm.gridCols);
        lm.gridCellH = kBaseGridCellH + spacing;
        int rows = count > 0 ? (count + lm.gridCols - 1) / lm.gridCols : 0;
        lm.totalContentH = static_cast<float>(rows) * lm.gridCellH;
    } else {
        const float listRowH = kBaseListRowH + spacing;
        lm.gridCols = 1;
        lm.gridCellW = lm.contentW;
        lm.gridCellH = listRowH;
        lm.totalContentH = static_cast<float>(count) * listRowH;
    }

    lm.maxScroll = std::max(0.0f, lm.totalContentH - lm.contentH);
    lm.hasScrollbar = lm.maxScroll > 1.0f;
    if (lm.hasScrollbar) {
        float trackX = lm.width - kScrollbarW - 3.0f;
        float trackTop = lm.headerH + 5.0f;
        float trackBot = lm.height - 5.0f;
        float trackH = std::max(20.0f, trackBot - trackTop);
        lm.scrollbarTrack = D2D1::RectF(trackX, trackTop, trackX + kScrollbarW, trackBot);

        float thumbH = std::max(24.0f, trackH * (lm.contentH / lm.totalContentH));
        float ratio = lm.maxScroll > 0.0f ? (scrollOffset_ / lm.maxScroll) : 0.0f;
        float thumbTop = trackTop + ratio * (trackH - thumbH);
        lm.scrollbarThumb = D2D1::RectF(trackX, thumbTop, trackX + kScrollbarW, thumbTop + thumbH);
    }
    return lm;
}

D2D1_RECT_F BoxWindow::GetItemRect(int index, const LayoutMetrics& lm) const {
    if (index < 0 || index >= static_cast<int>(entries_.size())) {
        return D2D1::RectF(0, 0, 0, 0);
    }
    const float halfGap = static_cast<float>(std::clamp(settings_.itemSpacing, 0, 24)) * 0.5f;
    if (config_.viewMode == ViewMode::IconGrid) {
        int col = index % lm.gridCols;
        int row = index / lm.gridCols;
        float x = lm.viewportLeft + static_cast<float>(col) * lm.gridCellW;
        float y = lm.viewportTop + static_cast<float>(row) * lm.gridCellH - scrollOffset_;
        return D2D1::RectF(x + halfGap, y + halfGap,
                           std::max(x + halfGap + 10.0f, x + lm.gridCellW - halfGap),
                           std::max(y + halfGap + 10.0f, y + lm.gridCellH - halfGap));
    }
    float x = lm.viewportLeft;
    float y = lm.viewportTop + static_cast<float>(index) * lm.gridCellH - scrollOffset_;
    float rightPad = lm.hasScrollbar ? (kScrollbarW + 4.0f) : 0.0f;
    return D2D1::RectF(x, y + halfGap,
                       std::max(x + 10.0f, lm.viewportRight - rightPad),
                       std::max(y + halfGap + 10.0f, y + lm.gridCellH - halfGap));
}

int BoxWindow::HitTestItem(float dipX, float dipY, const LayoutMetrics& lm) const {
    if (dipY < lm.viewportTop || dipY > lm.viewportBottom ||
        dipX < lm.viewportLeft || dipX > lm.viewportRight) {
        return -1;
    }
    if (lm.hasScrollbar && dipX >= lm.scrollbarTrack.left - 3.0f) {
        return -1;
    }
    int count = static_cast<int>(entries_.size());
    if (config_.viewMode == ViewMode::IconGrid) {
        float relX = dipX - lm.viewportLeft;
        float relY = dipY - lm.viewportTop + scrollOffset_;
        if (relX < 0 || relY < 0) return -1;
        int col = static_cast<int>(relX / lm.gridCellW);
        int row = static_cast<int>(relY / lm.gridCellH);
        if (col < 0 || col >= lm.gridCols || row < 0) return -1;
        int idx = row * lm.gridCols + col;
        if (idx < 0 || idx >= count) return -1;
        return PtInRectF(GetItemRect(idx, lm), dipX, dipY) ? idx : -1;
    }
    float relY = dipY - lm.viewportTop + scrollOffset_;
    if (relY < 0) return -1;
    int idx = static_cast<int>(relY / lm.gridCellH);
    if (idx < 0 || idx >= count) return -1;
    return PtInRectF(GetItemRect(idx, lm), dipX, dipY) ? idx : -1;
}

int BoxWindow::ComputeReorderInsertIndex(float dipX, float dipY, const LayoutMetrics& lm) const {
    const int count = static_cast<int>(entries_.size());
    if (count == 0) return 0;

    if (config_.viewMode == ViewMode::IconGrid) {
        const float relX = dipX - lm.viewportLeft;
        const float relY = dipY - lm.viewportTop + scrollOffset_;
        if (relY < 0.0f) return 0;
        const int row = static_cast<int>(std::floor(relY / lm.gridCellH));
        int col = 0;
        float cellLocalX = 0.0f;
        if (relX < 0.0f) {
            col = 0;
            cellLocalX = 0.0f;
        } else if (relX >= static_cast<float>(lm.gridCols) * lm.gridCellW) {
            col = lm.gridCols - 1;
            cellLocalX = lm.gridCellW;
        } else {
            col = static_cast<int>(std::floor(relX / lm.gridCellW));
            cellLocalX = relX - static_cast<float>(col) * lm.gridCellW;
        }
        const int idx = row * lm.gridCols + col;
        if (idx < 0) return 0;
        if (idx >= count) return count;
        const int insert = (cellLocalX < lm.gridCellW * 0.5f) ? idx : (idx + 1);
        return std::clamp(insert, 0, count);
    }

    const float relY = dipY - lm.viewportTop + scrollOffset_;
    if (relY < 0.0f) return 0;
    const int r = static_cast<int>(std::floor(relY / lm.gridCellH));
    if (r < 0) return 0;
    if (r >= count) return count;
    const float rowLocalY = relY - static_cast<float>(r) * lm.gridCellH;
    const int insert = (rowLocalY < lm.gridCellH * 0.5f) ? r : (r + 1);
    return std::clamp(insert, 0, count);
}

void BoxWindow::SnapshotCustomOrderFromEntries() {
    config_.customOrder.clear();
    config_.customOrder.reserve(entries_.size());
    for (const auto& entry : entries_) {
        if (!entry.name.empty()) {
            config_.customOrder.push_back(entry.name);
        }
    }
}

BoxWindow::HeaderButton BoxWindow::HitTestHeaderButton(float dipX, float dipY, const LayoutMetrics& lm) const {
    if (dipY < 0.0f || dipY > lm.headerH) return HeaderButton::None;
    if ((config_.positionLocked || (settings_.showHeaderActions && (mouseInside_ || headerActionsAlpha_ > 0.05f))) &&
        PtInRectF(lm.btnLockRect, dipX, dipY)) {
        return HeaderButton::Lock;
    }
    if (settings_.showHeaderActions && (mouseInside_ || headerActionsAlpha_ > 0.05f)) {
        if (PtInRectF(lm.btnMoreRect, dipX, dipY)) return HeaderButton::More;
        if (PtInRectF(lm.btnOpenRect, dipX, dipY)) return HeaderButton::OpenExplorer;
        if (PtInRectF(lm.btnSortRect, dipX, dipY)) return HeaderButton::Sort;
        if (PtInRectF(lm.btnViewRect, dipX, dipY)) return HeaderButton::ViewToggle;
    }
    return HeaderButton::None;
}

D2D1_RECT_F BoxWindow::GetHeaderButtonRect(HeaderButton btn, const LayoutMetrics& lm) const {
    switch (btn) {
        case HeaderButton::ViewToggle: return lm.btnViewRect;
        case HeaderButton::Sort: return lm.btnSortRect;
        case HeaderButton::OpenExplorer: return lm.btnOpenRect;
        case HeaderButton::More: return lm.btnMoreRect;
        case HeaderButton::Lock: return lm.btnLockRect;
        default: return D2D1::RectF(0, 0, 0, 0);
    }
}

std::wstring BoxWindow::HeaderButtonTooltipText(HeaderButton btn) const {
    switch (btn) {
        case HeaderButton::ViewToggle:
            return config_.viewMode == ViewMode::IconGrid ? L"切换为列表视图" : L"切换为图标视图";
        case HeaderButton::Sort: return L"排序方式";
        case HeaderButton::OpenExplorer: return L"在资源管理器中打开";
        case HeaderButton::More: return L"更多选项";
        case HeaderButton::Lock:
            if (config_.positionLocked && config_.sizeLocked) return L"解锁位置（大小已锁定）";
            if (config_.positionLocked) return L"解锁位置";
            if (config_.sizeLocked) return L"锁定位置（大小已锁定）";
            return L"锁定位置";
        default: return L"";
    }
}

void BoxWindow::EnsureItemVisible(int index) {
    if (index < 0 || index >= static_cast<int>(entries_.size())) return;
    LayoutMetrics lm = ComputeLayout();
    D2D1_RECT_F r = GetItemRect(index, lm);
    if (r.top < lm.viewportTop) {
        scrollOffset_ -= (lm.viewportTop - r.top);
    } else if (r.bottom > lm.viewportBottom) {
        scrollOffset_ += (r.bottom - lm.viewportBottom);
    }
    scrollOffset_ = std::clamp(scrollOffset_, 0.0f, lm.maxScroll);
}

// ============================================================================
// Rendering
// ============================================================================

void BoxWindow::Render(HDC targetHdc) {
    RECT rc{};
    if (!hwnd_ || !GetClientRect(hwnd_, &rc)) return;
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) return;

    if (!EnsureRenderTarget(w, h)) return;

    RECT bindRc{0, 0, w, h};
    if (FAILED(rt_->BindDC(d2d_->scratchDc, &bindRc))) {
        DiscardRenderTarget();
        return;
    }
    rt_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));

    LayoutMetrics lm = ComputeLayout();
    bool isDark = ResolveIsDark(settings_.themeMode);

    rt_->BeginDraw();
    rt_->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));

    // DeskBox-aligned material surface (subtle vertical tint gradient, zero resident extra memory)
    const uint32_t accentRgb = GetEffectiveAccentRgb(settings_);
    const dbl::win::MaterialPalette pal = dbl::win::ComputeMaterialPalette(
        settings_.material, isDark, accentRgb, settings_.backgroundOpacity);

    ID2D1GradientStopCollection* bgStops = nullptr;
    ID2D1LinearGradientBrush* bgGrad = nullptr;
    D2D1_GRADIENT_STOP stops[2] = {
        { 0.0f, pal.surfaceTop },
        { 1.0f, pal.surfaceBottom }
    };
    if (SUCCEEDED(rt_->CreateGradientStopCollection(stops, 2, &bgStops)) && bgStops) {
        rt_->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(
                D2D1::Point2F(0.0f, 0.0f),
                D2D1::Point2F(0.0f, lm.height)),
            bgStops,
            &bgGrad);
        SafeRelease(bgStops);
    }
    if (bgGrad) {
        rt_->FillRectangle(D2D1::RectF(0, 0, lm.width, lm.height), bgGrad);
        SafeRelease(bgGrad);
    } else {
        brush_->SetColor(pal.surfaceTop);
        rt_->FillRectangle(D2D1::RectF(0, 0, lm.width, lm.height), brush_);
    }

    // Subtle header wash matching material palette
    brush_->SetColor(pal.headerWash);
    rt_->FillRectangle(D2D1::RectF(0, 0, lm.width, lm.headerH), brush_);

    DrawHeader(lm, isDark);

    // Subtle hairline divider below header
    brush_->SetColor(pal.divider);
    rt_->DrawLine(
        D2D1::Point2F(12.0f, lm.headerH + 0.5f),
        D2D1::Point2F(std::max(12.0f, lm.width - 12.0f), lm.headerH + 0.5f),
        brush_, 1.0f);

    // Clip viewport for file items
    D2D1_RECT_F clipRect = D2D1::RectF(0.0f, lm.headerH + 1.0f, lm.width, lm.height);
    rt_->PushAxisAlignedClip(clipRect, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    if (entries_.empty()) {
        DrawEmptyState(lm, isDark);
    } else {
        DrawItems(lm, isDark);
        DrawReorderIndicator(lm, isDark);
    }

    // Rubber-band marquee selection rectangle
    if (marqueeActive_) {
        float x1 = ToDip(std::min(marqueeStartPt_.x, marqueeCurrPt_.x));
        float y1 = ToDip(std::min(marqueeStartPt_.y, marqueeCurrPt_.y));
        float x2 = ToDip(std::max(marqueeStartPt_.x, marqueeCurrPt_.x));
        float y2 = ToDip(std::max(marqueeStartPt_.y, marqueeCurrPt_.y));
        D2D1_RECT_F mr = D2D1::RectF(x1, y1, x2, y2);
        brush_->SetColor(Accent(0.18f));
        rt_->FillRectangle(mr, brush_);
        brush_->SetColor(Accent(0.72f));
        rt_->DrawRectangle(mr, brush_, 1.0f);
    }

    DrawScrollbar(lm, isDark);
    DrawTooltipPill(lm, isDark);

    // Draw matching rounded Fluent pill around active file/folder inline rename box
    if (renameMode_ == RenameMode::FileEntry && renameEditHwnd_) {
        D2D1_COLOR_F pillBg = isDark
            ? D2D1::ColorF(42.0f / 255.0f, 42.0f / 255.0f, 50.0f / 255.0f, 1.0f)
            : D2D1::ColorF(252.0f / 255.0f, 252.0f / 255.0f, 254.0f / 255.0f, 1.0f);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(renamePillRect_, 5.0f, 5.0f);
        brush_->SetColor(pillBg);
        rt_->FillRoundedRectangle(rr, brush_);
        brush_->SetColor(Accent(0.88f));
        rt_->DrawRoundedRectangle(rr, brush_, 1.25f);
    }
    rt_->PopAxisAlignedClip();

    DrawHeaderButtonTooltip(lm, isDark);
    DrawToastPill(lm, isDark);

    if (dragHoverActive_) {
        DrawDragOverlay(lm, isDark);
    }

    // Single crisp anti-aliased border + subtle top glass specular highlight (no DWM double-border)
    const float rad = settings_.cornerStyle == CornerStyle::Round ? 8.0f
                    : settings_.cornerStyle == CornerStyle::Small ? 4.0f : 0.0f;
    if (settings_.showBorder) {
        brush_->SetColor(pal.topHighlight);
        const float inset = std::max(1.0f, rad);
        if (lm.width > inset * 2.0f + 2.0f) {
            rt_->DrawLine(
                D2D1::Point2F(inset, 1.5f),
                D2D1::Point2F(lm.width - inset, 1.5f),
                brush_, 1.0f);
        }
        brush_->SetColor(pal.border);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(
            D2D1::RectF(0.5f, 0.5f, lm.width - 0.5f, lm.height - 0.5f), rad, rad);
        rt_->DrawRoundedRectangle(rr, brush_, 1.0f);
    }

    // Subtle bottom-right corner indicator when window size is locked
    if (config_.sizeLocked) {
        brush_->SetColor(Accent(0.65f));
        const float cx = lm.width - 6.0f;
        const float cy = lm.height - 6.0f;
        rt_->DrawLine(D2D1::Point2F(cx - 5.0f, cy), D2D1::Point2F(cx, cy), brush_, 1.5f);
        rt_->DrawLine(D2D1::Point2F(cx, cy - 5.0f), D2D1::Point2F(cx, cy), brush_, 1.5f);
    }

    // Visual magnetic snap feedback (crisp 2.5 DIP accent glow line along snapped edges)
    if (stickySnapH_.has_value() || stickySnapV_.has_value()) {
        const float lineW = 2.5f;
        const float half = lineW * 0.5f;
        brush_->SetColor(Accent(0.32f));
        if (stickySnapH_.has_value()) {
            float x = (stickySnapH_->sourceEdge == dbl::win::SnapEdge::Left) ? half : (lm.width - half);
            rt_->DrawLine(D2D1::Point2F(x, 0.0f), D2D1::Point2F(x, lm.height), brush_, 5.0f);
        }
        if (stickySnapV_.has_value()) {
            float y = (stickySnapV_->sourceEdge == dbl::win::SnapEdge::Top) ? half : (lm.height - half);
            rt_->DrawLine(D2D1::Point2F(0.0f, y), D2D1::Point2F(lm.width, y), brush_, 5.0f);
        }
        brush_->SetColor(Accent(0.95f));
        if (stickySnapH_.has_value()) {
            float x = (stickySnapH_->sourceEdge == dbl::win::SnapEdge::Left) ? half : (lm.width - half);
            rt_->DrawLine(D2D1::Point2F(x, 0.0f), D2D1::Point2F(x, lm.height), brush_, lineW);
        }
        if (stickySnapV_.has_value()) {
            float y = (stickySnapV_->sourceEdge == dbl::win::SnapEdge::Top) ? half : (lm.height - half);
            rt_->DrawLine(D2D1::Point2F(0.0f, y), D2D1::Point2F(lm.width, y), brush_, lineW);
        }
    }

    HRESULT hr = rt_->EndDraw();
    if (FAILED(hr)) {
        if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
            DiscardRenderTarget();
            if (rtRecreateRetries_ < 3) {
                ++rtRecreateRetries_;
                Invalidate();
            }
        }
        return;
    }

    rtRecreateRetries_ = 0;

    if (targetHdc && d2d_->scratchDc) {
        BitBlt(targetHdc, 0, 0, w, h, d2d_->scratchDc, 0, 0, SRCCOPY);
    }
}

void BoxWindow::DrawHeader(const LayoutMetrics& lm, bool isDark) {
    const float lx = 12.0f;

    // Folder glyph next to title
    D2D1_RECT_F fRect = D2D1::RectF(lx, (lm.headerH - 14.0f) * 0.5f, lx + 16.0f, (lm.headerH + 14.0f) * 0.5f);
    DrawVectorFolder(fRect, Accent(0.92f), true);

    // Title text (or themed rounded pill behind inline rename edit)
    if (renameMode_ == RenameMode::BoxTitle && renameEditHwnd_) {
        D2D1_COLOR_F pillBg = isDark
            ? D2D1::ColorF(42.0f / 255.0f, 42.0f / 255.0f, 50.0f / 255.0f, 1.0f)
            : D2D1::ColorF(252.0f / 255.0f, 252.0f / 255.0f, 254.0f / 255.0f, 1.0f);
        D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(renamePillRect_, 5.0f, 5.0f);
        brush_->SetColor(pillBg);
        rt_->FillRoundedRectangle(rr, brush_);
        brush_->SetColor(Accent(0.88f));
        rt_->DrawRoundedRectangle(rr, brush_, 1.25f);
    } else if (renameMode_ != RenameMode::BoxTitle) {
        const std::wstring titleText = config_.title.empty() ? L"收纳盒" : config_.title;
        brush_->SetColor(TextPrimary(isDark, 0.95f));
        rt_->DrawTextW(
            titleText.c_str(),
            static_cast<UINT32>(titleText.size()),
            d2d_->fmtTitle,
            lm.titleRect,
            brush_,
            D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    // Lock button stays visible at subtle Accent alpha when pinned; fades in on hover when unlocked.
    if (config_.positionLocked || (settings_.showHeaderActions && headerActionsAlpha_ > 0.01f)) {
        const float lockAlpha = config_.positionLocked
            ? std::max(0.72f, headerActionsAlpha_)
            : headerActionsAlpha_;
        if (hoveredBtn_ == HeaderButton::Lock) {
            D2D1_COLOR_F h = HoverFill(isDark);
            h.a *= lockAlpha;
            brush_->SetColor(h);
            rt_->FillRoundedRectangle(D2D1::RoundedRect(lm.btnLockRect, 5.0f, 5.0f), brush_);
        }
        D2D1_COLOR_F lockCol = config_.positionLocked
            ? Accent(lockAlpha)
            : TextPrimary(isDark, 0.85f * headerActionsAlpha_);
        DrawVectorLock(lm.btnLockRect, lockCol, config_.positionLocked);
    }

    // Right hover actions (fade in on box hover)
    if (settings_.showHeaderActions && headerActionsAlpha_ > 0.01f) {
        D2D1_COLOR_F iconCol = TextPrimary(isDark, 0.85f * headerActionsAlpha_);
        auto drawBtn = [&](const D2D1_RECT_F& r, HeaderButton btn) {
            if (hoveredBtn_ == btn) {
                D2D1_COLOR_F h = HoverFill(isDark);
                h.a *= headerActionsAlpha_;
                brush_->SetColor(h);
                rt_->FillRoundedRectangle(D2D1::RoundedRect(r, 5.0f, 5.0f), brush_);
            }
        };

        drawBtn(lm.btnViewRect, HeaderButton::ViewToggle);
        if (config_.viewMode == ViewMode::IconGrid) {
            DrawVectorList(lm.btnViewRect, iconCol);
        } else {
            DrawVectorGrid(lm.btnViewRect, iconCol);
        }

        drawBtn(lm.btnSortRect, HeaderButton::Sort);
        DrawVectorSort(lm.btnSortRect, iconCol);

        drawBtn(lm.btnOpenRect, HeaderButton::OpenExplorer);
        DrawVectorExternal(lm.btnOpenRect, iconCol);

        drawBtn(lm.btnMoreRect, HeaderButton::More);
        DrawVectorMore(lm.btnMoreRect, iconCol);
    }
}

void BoxWindow::DrawItems(const LayoutMetrics& lm, bool isDark) {
    int count = static_cast<int>(entries_.size());
    for (int i = 0; i < count; ++i) {
        D2D1_RECT_F r = GetItemRect(i, lm);
        if (r.bottom < lm.viewportTop - 8.0f) continue;
        if (r.top > lm.viewportBottom + 8.0f) break;

        if (config_.viewMode == ViewMode::IconGrid) {
            DrawGridItem(i, r, isDark);
        } else {
            DrawListItem(i, r, isDark);
        }
    }
}

void BoxWindow::DrawGridItem(int index, const D2D1_RECT_F& cell, bool isDark) {
    const FileEntry& entry = entries_[index];
    bool isSel = selected_.count(index) > 0;
    bool isHover = (index == hoveredIndex_);
    bool isDragged = reorderDragActive_ && isSel;

    if (isDragged) {
        brush_->SetColor(Accent(isDark ? 0.14f : 0.10f));
        rt_->FillRoundedRectangle(D2D1::RoundedRect(cell, 7.0f, 7.0f), brush_);
        brush_->SetColor(Accent(0.45f));
        rt_->DrawRoundedRectangle(D2D1::RoundedRect(cell, 7.0f, 7.0f), brush_, 1.0f);
    } else if (isSel) {
        brush_->SetColor(Accent(isDark ? 0.26f : 0.18f));
        rt_->FillRoundedRectangle(D2D1::RoundedRect(cell, 7.0f, 7.0f), brush_);
        brush_->SetColor(Accent(0.55f));
        rt_->DrawRoundedRectangle(D2D1::RoundedRect(cell, 7.0f, 7.0f), brush_, 1.0f);
    } else if (isHover && !reorderDragActive_) {
        brush_->SetColor(HoverFill(isDark));
        rt_->FillRoundedRectangle(D2D1::RoundedRect(cell, 7.0f, 7.0f), brush_);
    }

    if (!isSel && index == focusedIndex_ && !reorderDragActive_ && !marqueeActive_ && GetFocus() == hwnd_) {
        brush_->SetColor(Accent(isDark ? 0.52f : 0.45f));
        rt_->DrawRoundedRectangle(D2D1::RoundedRect(cell, 7.0f, 7.0f), brush_, 1.0f);
    }

    float cx = (cell.left + cell.right) * 0.5f;
    float iconTop = cell.top + 4.0f;
    D2D1_RECT_F iconRect = D2D1::RectF(
        cx - kGridIconSize * 0.5f,
        iconTop,
        cx + kGridIconSize * 0.5f,
        iconTop + kGridIconSize);

    int iconPx = std::clamp(ToPx(kGridIconSize), 16, dbl::fs::IconCache::kMaxThumbSizePx);
    const bool isCut = IsCutEntry(entry);
    ID2D1Bitmap* bmp = GetOrCreateItemBitmap(entry, iconPx);
    if (bmp) {
        rt_->DrawBitmap(bmp, iconRect, (isDragged || isCut) ? 0.48f : 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
        DrawPlaceholderIcon(iconRect, entry.isDirectory, isDark);
    }

    if (!(renameMode_ == RenameMode::FileEntry && renameItemIndex_ == index)) {
        D2D1_RECT_F labelRect = D2D1::RectF(
            cell.left + 2.0f,
            iconRect.bottom + 3.0f,
            cell.right - 2.0f,
            cell.bottom - 2.0f);
        std::wstring label = DisplayNameFor(entry);
        float textAlpha = (isDragged || isCut) ? 0.52f : (entry.isHidden ? 0.60f : 0.94f);
        brush_->SetColor(TextPrimary(isDark, textAlpha));
        rt_->DrawTextW(
            label.c_str(),
            static_cast<UINT32>(label.size()),
            d2d_->fmtItemGrid,
            labelRect,
            brush_,
            D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

void BoxWindow::DrawListItem(int index, const D2D1_RECT_F& row, bool isDark) {
    const FileEntry& entry = entries_[index];
    bool isSel = selected_.count(index) > 0;
    bool isHover = (index == hoveredIndex_);
    bool isDragged = reorderDragActive_ && isSel;

    if (isDragged) {
        brush_->SetColor(Accent(isDark ? 0.14f : 0.10f));
        rt_->FillRoundedRectangle(D2D1::RoundedRect(row, 6.0f, 6.0f), brush_);
        brush_->SetColor(Accent(0.45f));
        rt_->DrawRoundedRectangle(D2D1::RoundedRect(row, 6.0f, 6.0f), brush_, 1.0f);
    } else if (isSel) {
        brush_->SetColor(Accent(isDark ? 0.26f : 0.18f));
        rt_->FillRoundedRectangle(D2D1::RoundedRect(row, 6.0f, 6.0f), brush_);
        brush_->SetColor(Accent(0.50f));
        rt_->DrawRoundedRectangle(D2D1::RoundedRect(row, 6.0f, 6.0f), brush_, 1.0f);
    } else if (isHover && !reorderDragActive_) {
        brush_->SetColor(HoverFill(isDark));
        rt_->FillRoundedRectangle(D2D1::RoundedRect(row, 6.0f, 6.0f), brush_);
    }

    if (!isSel && index == focusedIndex_ && !reorderDragActive_ && !marqueeActive_ && GetFocus() == hwnd_) {
        brush_->SetColor(Accent(isDark ? 0.52f : 0.45f));
        rt_->DrawRoundedRectangle(D2D1::RoundedRect(row, 6.0f, 6.0f), brush_, 1.0f);
    }

    float cy = (row.top + row.bottom) * 0.5f;
    D2D1_RECT_F iconRect = D2D1::RectF(
        row.left + 8.0f,
        cy - kListIconSize * 0.5f,
        row.left + 8.0f + kListIconSize,
        cy + kListIconSize * 0.5f);

    int iconPx = std::clamp(ToPx(kListIconSize), 16, 48);
    const bool isCut = IsCutEntry(entry);
    ID2D1Bitmap* bmp = GetOrCreateItemBitmap(entry, iconPx);
    if (bmp) {
        rt_->DrawBitmap(bmp, iconRect, (isDragged || isCut) ? 0.48f : 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    } else {
        DrawPlaceholderIcon(iconRect, entry.isDirectory, isDark);
    }

    float rowW = row.right - row.left;
    bool showMeta = rowW >= 240.0f;
    bool showDate = rowW >= 290.0f;
    float metaReserve = showDate ? 128.0f : (showMeta ? 64.0f : 8.0f);

    if (!(renameMode_ == RenameMode::FileEntry && renameItemIndex_ == index)) {
        D2D1_RECT_F nameRect = D2D1::RectF(
            iconRect.right + 8.0f,
            row.top,
            std::max(iconRect.right + 24.0f, row.right - metaReserve),
            row.bottom);
        std::wstring label = DisplayNameFor(entry);
        float textAlpha = (isDragged || isCut) ? 0.52f : (entry.isHidden ? 0.60f : 0.94f);
        brush_->SetColor(TextPrimary(isDark, textAlpha));
        rt_->DrawTextW(
            label.c_str(),
            static_cast<UINT32>(label.size()),
            d2d_->fmtItemList,
            nameRect,
            brush_,
            D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    if (showMeta) {
        brush_->SetColor(TextMuted(isDark, isDragged ? 0.40f : 0.72f));
        std::wstring sizeText = entry.isDirectory ? L"文件夹" : dbl::fs::FormatFileSize(entry.sizeBytes);
        if (showDate) {
            D2D1_RECT_F sizeRect = D2D1::RectF(row.right - 124.0f, row.top, row.right - 68.0f, row.bottom);
            rt_->DrawTextW(sizeText.c_str(), static_cast<UINT32>(sizeText.size()), d2d_->fmtMeta, sizeRect, brush_);
            std::wstring dateText = FormatCompactDate(entry.lastWriteTime);
            D2D1_RECT_F dateRect = D2D1::RectF(row.right - 64.0f, row.top, row.right - 8.0f, row.bottom);
            rt_->DrawTextW(dateText.c_str(), static_cast<UINT32>(dateText.size()), d2d_->fmtMeta, dateRect, brush_);
        } else {
            D2D1_RECT_F sizeRect = D2D1::RectF(row.right - 62.0f, row.top, row.right - 8.0f, row.bottom);
            rt_->DrawTextW(sizeText.c_str(), static_cast<UINT32>(sizeText.size()), d2d_->fmtMeta, sizeRect, brush_);
        }
    }
}

void BoxWindow::DrawScrollbar(const LayoutMetrics& lm, bool isDark) {
    if (!lm.hasScrollbar) return;
    if (!mouseInside_ && !draggingScrollbar_) return;

    brush_->SetColor(isDark
        ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.08f)
        : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.06f));
    rt_->FillRoundedRectangle(D2D1::RoundedRect(lm.scrollbarTrack, 3.0f, 3.0f), brush_);

    brush_->SetColor(isDark
        ? D2D1::ColorF(1.0f, 1.0f, 1.0f, draggingScrollbar_ ? 0.44f : 0.24f)
        : D2D1::ColorF(0.0f, 0.0f, 0.0f, draggingScrollbar_ ? 0.38f : 0.20f));
    rt_->FillRoundedRectangle(D2D1::RoundedRect(lm.scrollbarThumb, 3.0f, 3.0f), brush_);
}

void BoxWindow::DrawEmptyState(const LayoutMetrics& lm, bool isDark) {
    const wchar_t* msg = L"拖入文件到此收纳盒\n或右键在资源管理器中打开";
    D2D1_RECT_F r = D2D1::RectF(lm.viewportLeft + 12.0f, lm.viewportTop, lm.viewportRight - 12.0f, lm.viewportBottom);
    brush_->SetColor(TextMuted(isDark, 0.65f));
    rt_->DrawTextW(msg, static_cast<UINT32>(wcslen(msg)), d2d_->fmtBadge, r, brush_);
}

void BoxWindow::DrawReorderIndicator(const LayoutMetrics& lm, bool /*isDark*/) {
    if (!reorderDragActive_ || reorderInsertIndex_ < 0 || entries_.empty()) {
        return;
    }

    const int count = static_cast<int>(entries_.size());
    const int idx = std::clamp(reorderInsertIndex_, 0, count);
    const float capRadius = 3.5f;

    if (config_.viewMode == ViewMode::IconGrid) {
        D2D1_RECT_F cell = (idx < count) ? GetItemRect(idx, lm) : GetItemRect(count - 1, lm);
        float x = (idx < count) ? (cell.left - 2.0f) : (cell.right + 2.0f);
        x = std::clamp(x, lm.viewportLeft + 2.0f, lm.viewportRight - 2.0f);
        const float y1 = cell.top + 6.0f;
        const float y2 = std::max(y1 + 8.0f, cell.bottom - 6.0f);

        brush_->SetColor(Accent(0.32f));
        rt_->DrawLine(D2D1::Point2F(x, y1), D2D1::Point2F(x, y2), brush_, 7.0f);
        brush_->SetColor(Accent(0.98f));
        rt_->DrawLine(D2D1::Point2F(x, y1), D2D1::Point2F(x, y2), brush_, 3.0f);
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y1), capRadius, capRadius), brush_);
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y2), capRadius, capRadius), brush_);
    } else {
        D2D1_RECT_F row = (idx < count) ? GetItemRect(idx, lm) : GetItemRect(count - 1, lm);
        float y = (idx < count) ? (row.top - 1.0f) : (row.bottom + 1.0f);
        y = std::clamp(y, lm.viewportTop + 2.0f, lm.viewportBottom - 2.0f);
        const float x1 = row.left + 4.0f;
        const float x2 = std::max(x1 + 8.0f, row.right - 4.0f);

        brush_->SetColor(Accent(0.32f));
        rt_->DrawLine(D2D1::Point2F(x1, y), D2D1::Point2F(x2, y), brush_, 7.0f);
        brush_->SetColor(Accent(0.98f));
        rt_->DrawLine(D2D1::Point2F(x1, y), D2D1::Point2F(x2, y), brush_, 3.0f);
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x1, y), capRadius, capRadius), brush_);
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x2, y), capRadius, capRadius), brush_);
    }
}

void BoxWindow::DrawDragOverlay(const LayoutMetrics& lm, bool isDark) {
    // Soft translucent tint + accent border
    brush_->SetColor(Accent(0.14f));
    rt_->FillRectangle(D2D1::RectF(2.0f, 2.0f, lm.width - 2.0f, lm.height - 2.0f), brush_);

    float rad = settings_.cornerStyle == CornerStyle::Round ? 8.0f
              : settings_.cornerStyle == CornerStyle::Small ? 4.0f : 0.0f;
    brush_->SetColor(Accent(0.90f));
    rt_->DrawRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(3.0f, 3.0f, lm.width - 3.0f, lm.height - 3.0f), rad, rad),
        brush_, 2.0f);

    const wchar_t* label = L"放置到此处";
    float pillW = 136.0f;
    if (dragHoverEffect_ & DROPEFFECT_LINK) label = L"创建快捷方式";
    else if (dragHoverEffect_ & DROPEFFECT_COPY) label = L"复制至此";
    else if (dragHoverEffect_ & DROPEFFECT_MOVE) label = L"移动至此";
    else if (dragHoverEffect_ == DROPEFFECT_NONE) {
        if (dragHoverSameDirBlocked_) {
            label = L"已在当前文件夹（按 Ctrl 复制）";
            pillW = std::min(220.0f, std::max(140.0f, lm.width - 16.0f));
        } else {
            label = L"无法放置到此处";
        }
    }

    float pillH = 34.0f;
    float cx = lm.width * 0.5f;
    float cy = lm.headerH + (lm.height - lm.headerH) * 0.5f;
    D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
        D2D1::RectF(cx - pillW * 0.5f, cy - pillH * 0.5f, cx + pillW * 0.5f, cy + pillH * 0.5f),
        17.0f, 17.0f);
    brush_->SetColor(isDark
        ? D2D1::ColorF(24.0f / 255.0f, 24.0f / 255.0f, 30.0f / 255.0f, 0.90f)
        : D2D1::ColorF(255.0f / 255.0f, 255.0f / 255.0f, 255.0f / 255.0f, 0.92f));
    rt_->FillRoundedRectangle(pill, brush_);
    brush_->SetColor(Accent(0.85f));
    rt_->DrawRoundedRectangle(pill, brush_, 1.2f);
    brush_->SetColor(TextPrimary(isDark, 0.96f));
    rt_->DrawTextW(label, static_cast<UINT32>(wcslen(label)), d2d_->fmtBadge, pill.rect, brush_);
}

void BoxWindow::DrawTooltipPill(const LayoutMetrics& lm, bool isDark) {
    if (!tooltipVisible_ || tooltipIndex_ < 0 || tooltipIndex_ >= static_cast<int>(entries_.size())) return;
    if (renameMode_ != RenameMode::None || dragHoverActive_ || marqueeActive_ || reorderDragActive_) return;
    if (!toastText_.empty()) return;
    if (!d2d_ || !d2d_->dwriteFactory || !d2d_->fmtBadge) return;

    const std::wstring name = DisplayNameFor(entries_[tooltipIndex_]);
    if (name.empty()) return;

    const D2D1_RECT_F itemRect = GetItemRect(tooltipIndex_, lm);
    bool isTruncated = false;

    DWRITE_TRIMMING noTrim{};
    noTrim.granularity = DWRITE_TRIMMING_GRANULARITY_NONE;

    if (config_.viewMode == ViewMode::IconGrid) {
        const float labelW = std::max(1.0f, (itemRect.right - 2.0f) - (itemRect.left + 2.0f));
        const float labelH = std::max(1.0f, (itemRect.bottom - 2.0f) - (itemRect.top + 4.0f + kGridIconSize + 3.0f));
        IDWriteTextLayout* measureLayout = nullptr;
        if (d2d_->fmtItemGrid &&
            SUCCEEDED(d2d_->dwriteFactory->CreateTextLayout(
                name.c_str(), static_cast<UINT32>(name.size()),
                d2d_->fmtItemGrid, labelW, 400.0f, &measureLayout)) && measureLayout) {
            measureLayout->SetTrimming(&noTrim, nullptr);
            DWRITE_TEXT_METRICS mtm{};
            if (SUCCEEDED(measureLayout->GetMetrics(&mtm))) {
                isTruncated = (mtm.height > labelH + 0.5f) || (mtm.width > labelW + 0.5f);
            }
            measureLayout->Release();
        }
    } else {
        const float rowW = itemRect.right - itemRect.left;
        const bool showMeta = rowW >= 240.0f;
        const bool showDate = rowW >= 290.0f;
        const float metaReserve = showDate ? 128.0f : (showMeta ? 64.0f : 8.0f);
        const float labelLeft = itemRect.left + 8.0f + kListIconSize + 8.0f;
        const float labelRight = std::max(itemRect.left + 8.0f + kListIconSize + 24.0f, itemRect.right - metaReserve);
        const float labelW = std::max(1.0f, labelRight - labelLeft);
        const float labelH = std::max(1.0f, itemRect.bottom - itemRect.top);
        IDWriteTextLayout* measureLayout = nullptr;
        if (d2d_->fmtItemList &&
            SUCCEEDED(d2d_->dwriteFactory->CreateTextLayout(
                name.c_str(), static_cast<UINT32>(name.size()),
                d2d_->fmtItemList, 10000.0f, labelH, &measureLayout)) && measureLayout) {
            measureLayout->SetTrimming(&noTrim, nullptr);
            DWRITE_TEXT_METRICS mtm{};
            if (SUCCEEDED(measureLayout->GetMetrics(&mtm))) {
                isTruncated = (mtm.width > labelW + 0.5f);
            }
            measureLayout->Release();
        }
    }

    if (!isTruncated) return;

    float maxW = std::max(120.0f, lm.width - 16.0f);
    float maxTextW = std::max(80.0f, maxW - 18.0f);
    float pillW = maxW;
    float pillH = 26.0f;

    IDWriteTextLayout* layout = nullptr;
    if (SUCCEEDED(d2d_->dwriteFactory->CreateTextLayout(
            name.c_str(),
            static_cast<UINT32>(name.size()),
            d2d_->fmtBadge,
            maxTextW,
            120.0f,
            &layout)) && layout) {
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(layout->GetMetrics(&tm))) {
            pillW = std::clamp(tm.widthIncludingTrailingWhitespace + 20.0f, 60.0f, maxW);
            pillH = std::max(26.0f, std::ceil(tm.height) + 10.0f);
        }
        layout->SetMaxWidth(std::max(1.0f, pillW - 16.0f));
        layout->SetMaxHeight(pillH);
    }

    const float cx = (itemRect.left + itemRect.right) * 0.5f;
    const float left = std::clamp(cx - pillW * 0.5f, 8.0f, std::max(8.0f, lm.width - 8.0f - pillW));
    const float minTop = lm.headerH + 5.0f;
    const float maxTop = std::max(minTop, lm.height - 8.0f - pillH);
    float top = itemRect.bottom + 4.0f;
    if (top > maxTop) {
        top = itemRect.top - pillH - 4.0f;
    }
    top = std::clamp(top, minTop, maxTop);

    D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
        D2D1::RectF(left, top, left + pillW, top + pillH), 6.0f, 6.0f);

    brush_->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, isDark ? 0.28f : 0.12f));
    rt_->FillRoundedRectangle(
        D2D1::RoundedRect(
            D2D1::RectF(pill.rect.left - 0.5f, pill.rect.top + 1.5f, pill.rect.right + 0.5f, pill.rect.bottom + 3.0f),
            7.0f, 7.0f),
        brush_);

    brush_->SetColor(isDark
        ? D2D1::ColorF(28.0f / 255.0f, 28.0f / 255.0f, 34.0f / 255.0f, 0.95f)
        : D2D1::ColorF(255.0f / 255.0f, 255.0f / 255.0f, 255.0f / 255.0f, 0.97f));
    rt_->FillRoundedRectangle(pill, brush_);
    brush_->SetColor(DividerColor(isDark));
    rt_->DrawRoundedRectangle(pill, brush_, 1.0f);
    brush_->SetColor(TextPrimary(isDark, 0.95f));
    if (layout) {
        rt_->DrawTextLayout(
            D2D1::Point2F(pill.rect.left + 8.0f, pill.rect.top),
            layout,
            brush_,
            D2D1_DRAW_TEXT_OPTIONS_CLIP);
        layout->Release();
    } else {
        D2D1_RECT_F tr = D2D1::RectF(pill.rect.left + 8.0f, pill.rect.top, pill.rect.right - 8.0f, pill.rect.bottom);
        rt_->DrawTextW(name.c_str(), static_cast<UINT32>(name.size()), d2d_->fmtBadge, tr, brush_, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

void BoxWindow::ShowToast(const std::wstring& message, UINT durationMs) {
    toastText_ = message;
    if (hwnd_ && IsWindow(hwnd_)) {
        KillTimer(hwnd_, kTimerToastHide);
        if (!toastText_.empty()) {
            SetTimer(hwnd_, kTimerToastHide, std::max<UINT>(durationMs, 400u), nullptr);
        }
        Invalidate();
    }
}

void BoxWindow::DrawToastPill(const LayoutMetrics& lm, bool isDark) {
    if (toastText_.empty() || !d2d_ || !d2d_->dwriteFactory || !d2d_->fmtBadge) return;

    const float maxW = std::max(120.0f, lm.width - 24.0f);
    const float maxTextW = std::max(80.0f, maxW - 24.0f);
    float pillW = std::min(maxW, 200.0f);
    float pillH = 28.0f;

    IDWriteTextLayout* layout = nullptr;
    if (SUCCEEDED(d2d_->dwriteFactory->CreateTextLayout(
            toastText_.c_str(),
            static_cast<UINT32>(toastText_.size()),
            d2d_->fmtBadge,
            maxTextW,
            80.0f,
            &layout)) && layout) {
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        DWRITE_TEXT_METRICS tm{};
        if (SUCCEEDED(layout->GetMetrics(&tm))) {
            pillW = std::clamp(tm.widthIncludingTrailingWhitespace + 26.0f, 84.0f, maxW);
            pillH = std::max(28.0f, std::ceil(tm.height) + 12.0f);
        }
        layout->SetMaxWidth(std::max(1.0f, pillW - 20.0f));
        layout->SetMaxHeight(pillH);
    }

    const float left = (lm.width - pillW) * 0.5f;
    const float bottom = std::max(lm.headerH + pillH + 6.0f, lm.height - 12.0f);
    const float top = bottom - pillH;
    const float radius = std::min(14.0f, pillH * 0.5f);
    D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
        D2D1::RectF(left, top, left + pillW, bottom), radius, radius);

    // Subtle elevation shadow
    brush_->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, isDark ? 0.30f : 0.14f));
    rt_->FillRoundedRectangle(
        D2D1::RoundedRect(
            D2D1::RectF(pill.rect.left - 1.0f, pill.rect.top + 1.5f, pill.rect.right + 1.0f, pill.rect.bottom + 3.5f),
            radius + 1.0f, radius + 1.0f),
        brush_);

    brush_->SetColor(isDark
        ? D2D1::ColorF(40.0f / 255.0f, 40.0f / 255.0f, 46.0f / 255.0f, 0.96f)
        : D2D1::ColorF(252.0f / 255.0f, 252.0f / 255.0f, 254.0f / 255.0f, 0.97f));
    rt_->FillRoundedRectangle(pill, brush_);

    brush_->SetColor(Accent(0.55f));
    rt_->DrawRoundedRectangle(pill, brush_, 1.0f);

    brush_->SetColor(TextPrimary(isDark, 0.96f));
    if (layout) {
        rt_->DrawTextLayout(
            D2D1::Point2F(pill.rect.left + 10.0f, pill.rect.top),
            layout,
            brush_,
            D2D1_DRAW_TEXT_OPTIONS_CLIP);
        layout->Release();
    } else {
        D2D1_RECT_F tr = D2D1::RectF(pill.rect.left + 10.0f, pill.rect.top, pill.rect.right - 10.0f, pill.rect.bottom);
        rt_->DrawTextW(toastText_.c_str(), static_cast<UINT32>(toastText_.size()), d2d_->fmtBadge, tr, brush_, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

void BoxWindow::DrawHeaderButtonTooltip(const LayoutMetrics& lm, bool isDark) {
    if (!headerTooltipVisible_ || headerTooltipBtn_ == HeaderButton::None || headerTooltipAlpha_ <= 0.01f) return;
    if (renameMode_ != RenameMode::None || dragHoverActive_ || marqueeActive_ || draggingScrollbar_) return;
    if (!d2d_ || !d2d_->dwriteFactory || !d2d_->fmtBadge) return;

    const std::wstring text = HeaderButtonTooltipText(headerTooltipBtn_);
    if (text.empty()) return;

    const D2D1_RECT_F btnRect = GetHeaderButtonRect(headerTooltipBtn_, lm);
    if (btnRect.right <= btnRect.left || btnRect.bottom <= btnRect.top) return;

    IDWriteTextLayout* layout = nullptr;
    if (FAILED(d2d_->dwriteFactory->CreateTextLayout(
            text.c_str(),
            static_cast<UINT32>(text.size()),
            d2d_->fmtBadge,
            600.0f,
            40.0f,
            &layout)) || !layout) {
        return;
    }

    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    DWRITE_TEXT_METRICS tm{};
    float pillW = 64.0f;
    float pillH = 28.0f;
    if (SUCCEEDED(layout->GetMetrics(&tm))) {
        pillW = std::clamp(tm.widthIncludingTrailingWhitespace + 22.0f, 48.0f, std::max(48.0f, lm.width - 16.0f));
        pillH = std::max(28.0f, std::ceil(tm.height) + 12.0f);
    }

    const float cx = (btnRect.left + btnRect.right) * 0.5f;
    const float left = std::clamp(cx - pillW * 0.5f, 8.0f, std::max(8.0f, lm.width - 8.0f - pillW));
    const float top = btnRect.bottom + 7.0f;
    const D2D1_RECT_F pillRect = D2D1::RectF(left, top, left + pillW, top + pillH);
    const float radius = 6.0f;
    const float a = std::clamp(headerTooltipAlpha_, 0.0f, 1.0f);

    // 2-layer soft drop shadow
    brush_->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, (isDark ? 0.24f : 0.10f) * a));
    rt_->FillRoundedRectangle(
        D2D1::RoundedRect(
            D2D1::RectF(pillRect.left - 1.5f, pillRect.top + 2.0f, pillRect.right + 1.5f, pillRect.bottom + 5.5f),
            radius + 2.0f, radius + 2.0f),
        brush_);

    brush_->SetColor(D2D1::ColorF(0.0f, 0.0f, 0.0f, (isDark ? 0.34f : 0.14f) * a));
    rt_->FillRoundedRectangle(
        D2D1::RoundedRect(
            D2D1::RectF(pillRect.left - 0.5f, pillRect.top + 1.0f, pillRect.right + 0.5f, pillRect.bottom + 2.5f),
            radius + 0.8f, radius + 0.8f),
        brush_);

    // Elevated rounded pill body (#2B2B2E @ 0.97 dark / #FCFCFE @ 0.98 light)
    brush_->SetColor(isDark
        ? D2D1::ColorF(43.0f / 255.0f, 43.0f / 255.0f, 46.0f / 255.0f, 0.97f * a)
        : D2D1::ColorF(252.0f / 255.0f, 252.0f / 255.0f, 254.0f / 255.0f, 0.98f * a));
    rt_->FillRoundedRectangle(D2D1::RoundedRect(pillRect, radius, radius), brush_);

    // Crisp 1px subtle border
    brush_->SetColor(isDark
        ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.11f * a)
        : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.10f * a));
    rt_->DrawRoundedRectangle(
        D2D1::RoundedRect(
            D2D1::RectF(pillRect.left + 0.5f, pillRect.top + 0.5f, pillRect.right - 0.5f, pillRect.bottom - 0.5f),
            radius - 0.5f, radius - 0.5f),
        brush_, 1.0f);

    // Crisp centered label
    layout->SetMaxWidth(std::max(1.0f, pillW - 12.0f));
    layout->SetMaxHeight(pillH);
    brush_->SetColor(TextPrimary(isDark, 0.96f * a));
    rt_->DrawTextLayout(
        D2D1::Point2F(pillRect.left + 6.0f, pillRect.top),
        layout,
        brush_,
        D2D1_DRAW_TEXT_OPTIONS_CLIP);

    layout->Release();
}

void BoxWindow::DrawPlaceholderIcon(const D2D1_RECT_F& rect, bool isDir, bool isDark) {
    if (isDir) {
        DrawVectorFolder(rect, Accent(0.72f), true);
    } else {
        float pad = (rect.right - rect.left) * 0.16f;
        D2D1_ROUNDED_RECT doc = D2D1::RoundedRect(
            D2D1::RectF(rect.left + pad, rect.top + pad * 0.5f, rect.right - pad, rect.bottom - pad * 0.5f),
            3.0f, 3.0f);
        brush_->SetColor(isDark
            ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.18f)
            : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.12f));
        rt_->FillRoundedRectangle(doc, brush_);
        brush_->SetColor(TextMuted(isDark, 0.55f));
        rt_->DrawRoundedRectangle(doc, brush_, 1.0f);
    }
}

void BoxWindow::DrawVectorLock(const D2D1_RECT_F& r, const D2D1_COLOR_F& col, bool locked) {
    float cx = (r.left + r.right) * 0.5f;
    float cy = (r.top + r.bottom) * 0.5f;
    brush_->SetColor(col);

    D2D1_ROUNDED_RECT body = D2D1::RoundedRect(
        D2D1::RectF(cx - 4.6f, cy - 0.5f, cx + 4.6f, cy + 5.8f), 1.6f, 1.6f);
    if (locked) {
        rt_->FillRoundedRectangle(body, brush_);
    } else {
        rt_->DrawRoundedRectangle(body, brush_, 1.3f);
    }

    if (d2d_ && d2d_->d2dFactory) {
        ID2D1PathGeometry* path = nullptr;
        if (SUCCEEDED(d2d_->d2dFactory->CreatePathGeometry(&path)) && path) {
            ID2D1GeometrySink* sink = nullptr;
            if (SUCCEEDED(path->Open(&sink)) && sink) {
                float leftX = cx - 2.6f;
                float rightX = cx + 2.6f;
                float arcY = locked ? (cy - 2.8f) : (cy - 4.6f);
                sink->BeginFigure(D2D1::Point2F(leftX, cy - 0.5f), D2D1_FIGURE_BEGIN_HOLLOW);
                sink->AddLine(D2D1::Point2F(leftX, arcY));
                sink->AddArc(D2D1::ArcSegment(
                    D2D1::Point2F(rightX, arcY),
                    D2D1::SizeF(2.6f, 2.6f),
                    0.0f,
                    D2D1_SWEEP_DIRECTION_CLOCKWISE,
                    D2D1_ARC_SIZE_SMALL));
                if (locked) {
                    sink->AddLine(D2D1::Point2F(rightX, cy - 0.5f));
                }
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->Close();
                sink->Release();
                rt_->DrawGeometry(path, brush_, 1.35f);
            }
            path->Release();
        }
    }
}

void BoxWindow::DrawVectorFolder(const D2D1_RECT_F& r, const D2D1_COLOR_F& col, bool filled) {
    float w = r.right - r.left;
    float h = r.bottom - r.top;
    float tabW = w * 0.42f;
    float tabH = h * 0.22f;
    D2D1_ROUNDED_RECT body = D2D1::RoundedRect(
        D2D1::RectF(r.left, r.top + tabH, r.right, r.bottom), 2.5f, 2.5f);
    D2D1_ROUNDED_RECT tab = D2D1::RoundedRect(
        D2D1::RectF(r.left, r.top + tabH * 0.15f, r.left + tabW, r.top + tabH + 2.5f), 2.0f, 2.0f);
    brush_->SetColor(col);
    if (filled) {
        rt_->FillRoundedRectangle(tab, brush_);
        rt_->FillRoundedRectangle(body, brush_);
    } else {
        rt_->DrawRoundedRectangle(tab, brush_, 1.3f);
        rt_->DrawRoundedRectangle(body, brush_, 1.3f);
    }
}

void BoxWindow::DrawVectorGrid(const D2D1_RECT_F& r, const D2D1_COLOR_F& col) {
    float cx = (r.left + r.right) * 0.5f;
    float cy = (r.top + r.bottom) * 0.5f;
    float s = 4.5f;
    float g = 1.5f;
    brush_->SetColor(col);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - g - s, cy - g - s, cx - g, cy - g), 1.0f, 1.0f), brush_, 1.2f);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + g, cy - g - s, cx + g + s, cy - g), 1.0f, 1.0f), brush_, 1.2f);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx - g - s, cy + g, cx - g, cy + g + s), 1.0f, 1.0f), brush_, 1.2f);
    rt_->DrawRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(cx + g, cy + g, cx + g + s, cy + g + s), 1.0f, 1.0f), brush_, 1.2f);
}

void BoxWindow::DrawVectorList(const D2D1_RECT_F& r, const D2D1_COLOR_F& col) {
    float cx = (r.left + r.right) * 0.5f;
    float cy = (r.top + r.bottom) * 0.5f;
    brush_->SetColor(col);
    for (int i = -1; i <= 1; ++i) {
        float y = cy + static_cast<float>(i) * 4.0f;
        rt_->DrawLine(D2D1::Point2F(cx - 5.5f, y), D2D1::Point2F(cx - 4.0f, y), brush_, 1.5f);
        rt_->DrawLine(D2D1::Point2F(cx - 1.5f, y), D2D1::Point2F(cx + 5.5f, y), brush_, 1.3f);
    }
}

void BoxWindow::DrawVectorSort(const D2D1_RECT_F& r, const D2D1_COLOR_F& col) {
    float cx = (r.left + r.right) * 0.5f;
    float cy = (r.top + r.bottom) * 0.5f;
    brush_->SetColor(col);
    // Up/down arrows
    rt_->DrawLine(D2D1::Point2F(cx - 3.0f, cy + 5.0f), D2D1::Point2F(cx - 3.0f, cy - 5.0f), brush_, 1.3f);
    rt_->DrawLine(D2D1::Point2F(cx - 3.0f, cy - 5.0f), D2D1::Point2F(cx - 5.5f, cy - 2.2f), brush_, 1.3f);
    rt_->DrawLine(D2D1::Point2F(cx + 3.0f, cy - 5.0f), D2D1::Point2F(cx + 3.0f, cy + 5.0f), brush_, 1.3f);
    rt_->DrawLine(D2D1::Point2F(cx + 3.0f, cy + 5.0f), D2D1::Point2F(cx + 5.5f, cy + 2.2f), brush_, 1.3f);
}

void BoxWindow::DrawVectorExternal(const D2D1_RECT_F& r, const D2D1_COLOR_F& col) {
    float cx = (r.left + r.right) * 0.5f;
    float cy = (r.top + r.bottom) * 0.5f;
    brush_->SetColor(col);
    rt_->DrawLine(D2D1::Point2F(cx - 5.0f, cy - 4.0f), D2D1::Point2F(cx - 1.0f, cy - 4.0f), brush_, 1.3f);
    rt_->DrawLine(D2D1::Point2F(cx - 5.0f, cy - 4.0f), D2D1::Point2F(cx - 5.0f, cy + 5.0f), brush_, 1.3f);
    rt_->DrawLine(D2D1::Point2F(cx - 5.0f, cy + 5.0f), D2D1::Point2F(cx + 4.0f, cy + 5.0f), brush_, 1.3f);
    rt_->DrawLine(D2D1::Point2F(cx + 4.0f, cy + 5.0f), D2D1::Point2F(cx + 4.0f, cy + 1.0f), brush_, 1.3f);
    rt_->DrawLine(D2D1::Point2F(cx - 1.0f, cy + 1.0f), D2D1::Point2F(cx + 5.0f, cy - 5.0f), brush_, 1.3f);
    rt_->DrawLine(D2D1::Point2F(cx + 1.5f, cy - 5.0f), D2D1::Point2F(cx + 5.0f, cy - 5.0f), brush_, 1.3f);
    rt_->DrawLine(D2D1::Point2F(cx + 5.0f, cy - 5.0f), D2D1::Point2F(cx + 5.0f, cy - 1.5f), brush_, 1.3f);
}

void BoxWindow::DrawVectorMore(const D2D1_RECT_F& r, const D2D1_COLOR_F& col) {
    float cx = (r.left + r.right) * 0.5f;
    float cy = (r.top + r.bottom) * 0.5f;
    brush_->SetColor(col);
    for (int i = -1; i <= 1; ++i) {
        rt_->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx + static_cast<float>(i) * 4.5f, cy), 1.35f, 1.35f), brush_);
    }
}

// ============================================================================
// Input & Interactions
// ============================================================================

void BoxWindow::StartHoverAnim(bool show) {
    if (!settings_.showHeaderActions) show = false;
    headerActionsTargetShow_ = show;
    if (hwnd_) {
        SetTimer(hwnd_, kTimerHoverAnim, 16, nullptr);
    }
}

void BoxWindow::StartTooltipTimer(UINT delayMs) {
    if (hwnd_) {
        KillTimer(hwnd_, kTimerTooltip);
        SetTimer(hwnd_, kTimerTooltip, delayMs, nullptr);
    }
}

void BoxWindow::StopTooltipTimer(bool resetGrace) {
    if (hwnd_) {
        KillTimer(hwnd_, kTimerTooltip);
        KillTimer(hwnd_, kTimerHeaderTooltipFade);
    }
    if (resetGrace) {
        lastHeaderTooltipHideMs_ = 0;
    }
    bool needRedraw = false;
    if (tooltipVisible_) {
        tooltipVisible_ = false;
        tooltipIndex_ = -1;
        needRedraw = true;
    }
    if (headerTooltipVisible_ || headerTooltipBtn_ != HeaderButton::None || headerTooltipAlpha_ > 0.0f) {
        headerTooltipVisible_ = false;
        headerTooltipBtn_ = HeaderButton::None;
        headerTooltipAlpha_ = 0.0f;
        needRedraw = true;
    }
    if (needRedraw) {
        Invalidate();
    }
}

void BoxWindow::OnTimer(UINT_PTR timerId) {
    if (timerId == kTimerHoverAnim) {
        float target = headerActionsTargetShow_ ? 1.0f : 0.0f;
        float step = headerActionsTargetShow_ ? 0.16f : 0.12f;
        if (headerActionsAlpha_ < target) {
            headerActionsAlpha_ = std::min(target, headerActionsAlpha_ + step);
        } else if (headerActionsAlpha_ > target) {
            headerActionsAlpha_ = std::max(target, headerActionsAlpha_ - step);
        }
        if (std::fabs(headerActionsAlpha_ - target) < 0.005f) {
            headerActionsAlpha_ = target;
            KillTimer(hwnd_, kTimerHoverAnim);
        }
        Invalidate();
        return;
    }

    if (timerId == kTimerTooltip) {
        KillTimer(hwnd_, kTimerTooltip);
        if (!mouseInside_ || marqueeActive_ || dragHoverActive_ ||
            draggingScrollbar_ || renameMode_ != RenameMode::None) {
            return;
        }
        if (hoveredBtn_ != HeaderButton::None) {
            headerTooltipVisible_ = true;
            headerTooltipBtn_ = hoveredBtn_;
            headerTooltipAlpha_ = 0.0f;
            SetTimer(hwnd_, kTimerHeaderTooltipFade, 16, nullptr);
            Invalidate();
            return;
        }
        if (hoveredIndex_ >= 0 && hoveredIndex_ < static_cast<int>(entries_.size())) {
            tooltipVisible_ = true;
            tooltipIndex_ = hoveredIndex_;
            Invalidate();
        }
        return;
    }

    if (timerId == kTimerHeaderTooltipFade) {
        if (!headerTooltipVisible_ || !mouseInside_ || hoveredBtn_ != headerTooltipBtn_) {
            KillTimer(hwnd_, kTimerHeaderTooltipFade);
            return;
        }
        headerTooltipAlpha_ = std::min(1.0f, headerTooltipAlpha_ + 0.18f);
        if (headerTooltipAlpha_ >= 1.0f) {
            headerTooltipAlpha_ = 1.0f;
            KillTimer(hwnd_, kTimerHeaderTooltipFade);
        }
        Invalidate();
        return;
    }

    if (timerId == kTimerIconBatch) {
        KillTimer(hwnd_, kTimerIconBatch);
        iconBatchPending_ = false;
        Invalidate();
        return;
    }

    if (timerId == kTimerToastHide) {
        KillTimer(hwnd_, kTimerToastHide);
        if (!toastText_.empty()) {
            toastText_.clear();
            Invalidate();
        }
        return;
    }

    if (timerId == kTimerShellMenuWatch) {
        PollShellMenuProcess();
        return;
    }

    if (timerId == kTimerReorderAutoScroll) {
        if (!reorderDragActive_ || reorderScrollVelocity_ == 0) {
            StopReorderAutoScroll();
            return;
        }
        const LayoutMetrics lm = ComputeLayout();
        if (lm.maxScroll <= 0.0f) {
            StopReorderAutoScroll();
            return;
        }
        const float nextScroll = std::clamp(
            scrollOffset_ + static_cast<float>(reorderScrollVelocity_),
            0.0f,
            lm.maxScroll);
        if (std::fabs(nextScroll - scrollOffset_) > 0.01f) {
            scrollOffset_ = nextScroll;
            POINT cur{};
            if (GetCursorPos(&cur) && ScreenToClient(hwnd_, &cur)) {
                reorderInsertIndex_ = ComputeReorderInsertIndex(ToDip(cur.x), ToDip(cur.y), lm);
            }
            Invalidate();
        }
        return;
    }
}

void BoxWindow::UpdateHoverState(int px, int py) {
    if (!mouseInside_) {
        mouseInside_ = true;
        StartHoverAnim(true);
        Invalidate();
    }

    float dipX = ToDip(px);
    float dipY = ToDip(py);
    LayoutMetrics lm = ComputeLayout();
    HeaderButton newBtn = HitTestHeaderButton(dipX, dipY, lm);
    int newIdx = HitTestItem(dipX, dipY, lm);
    if (newBtn != hoveredBtn_ || newIdx != hoveredIndex_) {
        const bool btnChanged = (newBtn != hoveredBtn_);
        const bool idxChanged = (newIdx != hoveredIndex_);
        if (btnChanged) {
            if (headerTooltipVisible_) {
                lastHeaderTooltipHideMs_ = GetTickCount64();
            }
            hoveredBtn_ = newBtn;
            hoveredIndex_ = newIdx;
            StopTooltipTimer(false);
            if (hoveredBtn_ != HeaderButton::None) {
                const uint64_t now = GetTickCount64();
                const bool quickSwitch = (lastHeaderTooltipHideMs_ != 0 && (now - lastHeaderTooltipHideMs_) <= 350);
                StartTooltipTimer(quickSwitch ? 140 : 500);
            } else if (hoveredIndex_ >= 0) {
                StartTooltipTimer(480);
            }
        } else if (idxChanged) {
            hoveredIndex_ = newIdx;
            if (hoveredBtn_ == HeaderButton::None) {
                StopTooltipTimer(false);
                if (hoveredIndex_ >= 0) {
                    StartTooltipTimer(480);
                }
            }
        }
        Invalidate();
    }
}

void BoxWindow::OnNcMouseMove(int screenX, int screenY) {
    if (!trackingNcLeave_) {
        TRACKMOUSEEVENT tme{};
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE | TME_NONCLIENT;
        tme.hwndTrack = hwnd_;
        TrackMouseEvent(&tme);
        trackingNcLeave_ = true;
    }
    POINT clientPt{screenX, screenY};
    ScreenToClient(hwnd_, &clientPt);
    UpdateHoverState(clientPt.x, clientPt.y);
}

void BoxWindow::OnMouseMove(int px, int py) {
    if (!trackingLeave_) {
        TRACKMOUSEEVENT tme{};
        tme.cbSize = sizeof(tme);
        tme.dwFlags = TME_LEAVE;
        tme.hwndTrack = hwnd_;
        TrackMouseEvent(&tme);
        trackingLeave_ = true;
    }
    if (!mouseInside_) {
        mouseInside_ = true;
        StartHoverAnim(true);
        Invalidate();
    }

    float dipY = ToDip(py);
    LayoutMetrics lm = ComputeLayout();

    // Scrollbar drag
    if (draggingScrollbar_) {
        if (lm.hasScrollbar) {
            float trackH = lm.scrollbarTrack.bottom - lm.scrollbarTrack.top;
            float thumbH = lm.scrollbarThumb.bottom - lm.scrollbarThumb.top;
            float avail = std::max(1.0f, trackH - thumbH);
            float newThumbTop = dipY - scrollbarDragOffset_ - lm.scrollbarTrack.top;
            float ratio = std::clamp(newThumbTop / avail, 0.0f, 1.0f);
            scrollOffset_ = ratio * lm.maxScroll;
            Invalidate();
        }
        return;
    }

    // Marquee drag selection
    if (marqueeActive_) {
        marqueeCurrPt_ = POINT{px, py};
        float x1 = ToDip(std::min(marqueeStartPt_.x, marqueeCurrPt_.x));
        float y1 = ToDip(std::min(marqueeStartPt_.y, marqueeCurrPt_.y));
        float x2 = ToDip(std::max(marqueeStartPt_.x, marqueeCurrPt_.x));
        float y2 = ToDip(std::max(marqueeStartPt_.y, marqueeCurrPt_.y));

        selected_ = marqueeBaseSelection_;
        for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
            D2D1_RECT_F ir = GetItemRect(i, lm);
            bool intersects = !(ir.right < x1 || ir.left > x2 || ir.bottom < y1 || ir.top > y2);
            if (intersects) {
                selected_.insert(i);
            }
        }
        Invalidate();
        return;
    }

    // Active in-box drag-to-reorder; switch to OLE drag-out only after leaving by a small hysteresis margin
    if (reorderDragActive_) {
        RECT clientRc{};
        GetClientRect(hwnd_, &clientRc);
        const int marginPx = ToPx(14.0f);
        if (px < -marginPx || py < -marginPx ||
            px >= clientRc.right + marginPx || py >= clientRc.bottom + marginPx) {
            reorderDragActive_ = false;
            reorderInsertIndex_ = -1;
            StopReorderAutoScroll();
            ReleaseCapture();
            std::vector<std::wstring> paths = GetSelectedPaths();
            if (!paths.empty()) {
                StopTooltipTimer(true);
                {
                    ScopedBlurBlock guard(this);
                    dbl::fs::StartFileDrag(hwnd_, paths, nullptr);
                }
                RefreshDirectory();
                CheckDeferredDeactivation();
            } else {
                Invalidate();
            }
            return;
        }
        UpdateReorderAutoScroll(py);
        int newInsert = ComputeReorderInsertIndex(ToDip(px), ToDip(py), lm);
        if (newInsert != reorderInsertIndex_) {
            reorderInsertIndex_ = newInsert;
            Invalidate();
        }
        return;
    }

    // Drag detection (> 5px): in-box reorder inside box, OLE drag-out outside box
    if (mouseDownOnItem_ && (GetKeyState(VK_LBUTTON) & 0x8000)) {
        int dx = px - mouseDownPt_.x;
        int dy = py - mouseDownPt_.y;
        if (dx * dx + dy * dy > 25) {
            RECT clientRc{};
            GetClientRect(hwnd_, &clientRc);
            const bool insideBox = (px >= 0 && py >= 0 && px < clientRc.right && py < clientRc.bottom);
            if (insideBox) {
                mouseDownOnItem_ = false;
                reorderDragActive_ = true;
                StopTooltipTimer(true);
                reorderInsertIndex_ = ComputeReorderInsertIndex(ToDip(px), ToDip(py), lm);
                UpdateReorderAutoScroll(py);
                Invalidate();
                return;
            }
            mouseDownOnItem_ = false;
            ReleaseCapture();
            std::vector<std::wstring> paths = GetSelectedPaths();
            if (!paths.empty()) {
                StopTooltipTimer();
                {
                    ScopedBlurBlock guard(this);
                    dbl::fs::StartFileDrag(hwnd_, paths, nullptr);
                }
                RefreshDirectory();
                CheckDeferredDeactivation();
            }
            return;
        }
    }

    UpdateHoverState(px, py);
}

void BoxWindow::OnMouseLeave() {
    // Cursor moving between HTCLIENT and HTCAPTION header triggers leave; ignore if still inside window rect.
    if (hwnd_) {
        POINT cur{};
        RECT wr{};
        if (GetCursorPos(&cur) && GetWindowRect(hwnd_, &wr) && PtInRect(&wr, cur)) {
            return;
        }
    }
    trackingLeave_ = false;
    trackingNcLeave_ = false;
    mouseInside_ = false;
    hoveredIndex_ = -1;
    hoveredBtn_ = HeaderButton::None;
    StopTooltipTimer(true);
    StartHoverAnim(false);
    Invalidate();
}

void BoxWindow::OnLButtonDown(int px, int py, WPARAM keys) {
    SetFocus(hwnd_);
    StopTooltipTimer(true);

    float dipX = ToDip(px);
    float dipY = ToDip(py);
    LayoutMetrics lm = ComputeLayout();

    // Header buttons
    HeaderButton btn = HitTestHeaderButton(dipX, dipY, lm);
    if (btn != HeaderButton::None) {
        HandleHeaderButtonClick(btn);
        return;
    }

    // Scrollbar hit
    if (lm.hasScrollbar && PtInRectF(lm.scrollbarTrack, dipX, dipY)) {
        if (PtInRectF(lm.scrollbarThumb, dipX, dipY)) {
            draggingScrollbar_ = true;
            scrollbarDragOffset_ = dipY - lm.scrollbarThumb.top;
            SetCapture(hwnd_);
        } else {
            float trackH = lm.scrollbarTrack.bottom - lm.scrollbarTrack.top;
            float thumbH = lm.scrollbarThumb.bottom - lm.scrollbarThumb.top;
            float avail = std::max(1.0f, trackH - thumbH);
            float ratio = std::clamp((dipY - thumbH * 0.5f - lm.scrollbarTrack.top) / avail, 0.0f, 1.0f);
            scrollOffset_ = ratio * lm.maxScroll;
            Invalidate();
        }
        return;
    }

    int idx = HitTestItem(dipX, dipY, lm);
    bool ctrl = (keys & MK_CONTROL) != 0;
    bool shift = (keys & MK_SHIFT) != 0;

    if (idx >= 0) {
        mouseDownOnItem_ = true;
        mouseDownItemIndex_ = idx;
        mouseDownPt_ = POINT{px, py};
        SetCapture(hwnd_);

        if (shift && anchorIndex_ >= 0) {
            SelectRange(anchorIndex_, idx);
            focusedIndex_ = idx;
        } else if (ctrl) {
            if (selected_.count(idx)) {
                selected_.erase(idx);
            } else {
                selected_.insert(idx);
            }
            anchorIndex_ = idx;
            focusedIndex_ = idx;
        } else if (!selected_.count(idx)) {
            selected_.clear();
            selected_.insert(idx);
            anchorIndex_ = idx;
            focusedIndex_ = idx;
        } else {
            focusedIndex_ = idx;
            // Defer collapsing multi-selection to WM_LBUTTONUP so multi-drag works!
        }
        Invalidate();
        return;
    }

    // Empty viewport -> start marquee selection
    if (dipY >= lm.headerH) {
        marqueeActive_ = true;
        marqueeStartPt_ = POINT{px, py};
        marqueeCurrPt_ = POINT{px, py};
        marqueeBaseSelection_ = ctrl ? selected_ : std::unordered_set<int>{};
        if (!ctrl) {
            selected_.clear();
            anchorIndex_ = -1;
            focusedIndex_ = -1;
        }
        SetCapture(hwnd_);
        Invalidate();
    }
}

void BoxWindow::OnLButtonUp(int px, int py) {
    if (reorderDragActive_) {
        const int insertIdx = reorderInsertIndex_;
        reorderDragActive_ = false;
        reorderInsertIndex_ = -1;
        mouseDownOnItem_ = false;
        StopReorderAutoScroll();
        ReleaseCapture();

        const std::vector<int> sel = GetOrderedSelection();
        if (insertIdx >= 0 && !sel.empty()) {
            std::vector<std::wstring> beforeNames;
            beforeNames.reserve(entries_.size());
            for (const auto& e : entries_) {
                beforeNames.push_back(e.name);
            }

            std::vector<int> newSel = dbl::fs::ApplyCustomReorder(entries_, sel, insertIdx);

            bool orderChanged = (entries_.size() != beforeNames.size());
            if (!orderChanged) {
                for (size_t i = 0; i < entries_.size(); ++i) {
                    if (entries_[i].name != beforeNames[i]) {
                        orderChanged = true;
                        break;
                    }
                }
            }

            if (orderChanged || config_.sortField == SortField::Custom) {
                const bool switchedToCustom = (config_.sortField != SortField::Custom);
                config_.sortField = SortField::Custom;
                SnapshotCustomOrderFromEntries();

                selected_.clear();
                for (int ni : newSel) {
                    selected_.insert(ni);
                }
                if (!newSel.empty()) {
                    focusedIndex_ = newSel.front();
                    anchorIndex_ = newSel.front();
                }
                if (switchedToCustom) {
                    ShowToast(L"已切换为自定义排序");
                }
                if (callbacks_.onConfigChanged) {
                    callbacks_.onConfigChanged(this);
                }
            }
        }
        Invalidate();
        return;
    }
    if (draggingScrollbar_) {
        draggingScrollbar_ = false;
        ReleaseCapture();
        Invalidate();
        return;
    }
    if (marqueeActive_) {
        marqueeActive_ = false;
        ReleaseCapture();
        if (!selected_.empty()) {
            const int firstSel = GetOrderedSelection().front();
            if (anchorIndex_ < 0 || !selected_.count(anchorIndex_)) {
                anchorIndex_ = firstSel;
            }
            if (focusedIndex_ < 0 || !selected_.count(focusedIndex_)) {
                focusedIndex_ = firstSel;
            }
        }
        Invalidate();
        return;
    }
    if (mouseDownOnItem_) {
        mouseDownOnItem_ = false;
        ReleaseCapture();
        bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        int dx = px - mouseDownPt_.x;
        int dy = py - mouseDownPt_.y;
        if (!ctrl && !shift && dx * dx + dy * dy <= 25 && mouseDownItemIndex_ >= 0) {
            if (selected_.size() > 1 && selected_.count(mouseDownItemIndex_)) {
                selected_.clear();
                selected_.insert(mouseDownItemIndex_);
                anchorIndex_ = mouseDownItemIndex_;
                focusedIndex_ = mouseDownItemIndex_;
                Invalidate();
            } else if (settings_.openOnSingleClick &&
                       mouseDownItemIndex_ < static_cast<int>(entries_.size()) &&
                       selected_.size() == 1 &&
                       selected_.count(mouseDownItemIndex_)) {
                ActivateEntry(mouseDownItemIndex_);
            }
        }
    }
}

void BoxWindow::OnLButtonDblClk(int px, int py) {
    StopTooltipTimer(true);
    float dipX = ToDip(px);
    float dipY = ToDip(py);
    LayoutMetrics lm = ComputeLayout();

    // Double-click anywhere in header (outside buttons) -> inline rename box title (matches WM_NCLBUTTONDBLCLK)
    if (dipY <= lm.headerH && HitTestHeaderButton(dipX, dipY, lm) == HeaderButton::None) {
        StartInlineTitleRename();
        return;
    }

    if (settings_.openOnSingleClick) return;
    int idx = HitTestItem(dipX, dipY, lm);
    if (idx >= 0 && idx < static_cast<int>(entries_.size())) {
        ActivateEntry(idx);
    }
}

void BoxWindow::OnRButtonUp(int px, int py) {
    if (reorderDragActive_) {
        reorderDragActive_ = false;
        reorderInsertIndex_ = -1;
        mouseDownOnItem_ = false;
        StopReorderAutoScroll();
        ReleaseCapture();
        Invalidate();
        return;
    }
    if (renameMode_ != RenameMode::None) {
        CommitInlineRename();
    }
    SetFocus(hwnd_);
    StopTooltipTimer(true);

    float dipX = ToDip(px);
    float dipY = ToDip(py);
    LayoutMetrics lm = ComputeLayout();

    POINT screenPt{px, py};
    ClientToScreen(hwnd_, &screenPt);

    if (dipY <= lm.headerH) {
        ShowEmptyContextMenu(screenPt);
        return;
    }

    int idx = HitTestItem(dipX, dipY, lm);
    if (idx >= 0 && idx < static_cast<int>(entries_.size())) {
        if (!selected_.count(idx)) {
            selected_.clear();
            selected_.insert(idx);
            anchorIndex_ = idx;
            focusedIndex_ = idx;
            Invalidate();
        }
        ShowItemContextMenu(screenPt);
    } else {
        ShowEmptyContextMenu(screenPt);
    }
}

void BoxWindow::OnMouseWheel(int delta) {
    LayoutMetrics lm = ComputeLayout();
    if (lm.maxScroll <= 0.0f) return;
    float lines = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
    scrollOffset_ = std::clamp(scrollOffset_ - lines * kWheelStep, 0.0f, lm.maxScroll);
    StopTooltipTimer(false);
    if (hwnd_) {
        POINT cur{};
        RECT clientRc{};
        if (GetCursorPos(&cur) && ScreenToClient(hwnd_, &cur) && GetClientRect(hwnd_, &clientRc) &&
            PtInRect(&clientRc, cur)) {
            UpdateHoverState(cur.x, cur.y);
        }
    }
    Invalidate();
}

void BoxWindow::OnKeyDown(WPARAM vk) {
    if (vk == VK_ESCAPE) {
        if (reorderDragActive_) {
            reorderDragActive_ = false;
            reorderInsertIndex_ = -1;
            mouseDownOnItem_ = false;
            StopReorderAutoScroll();
            ReleaseCapture();
            Invalidate();
            return;
        }
        if (renameMode_ != RenameMode::None) return;
        if (!selected_.empty()) {
            selected_.clear();
            anchorIndex_ = -1;
            Invalidate();
            return;
        }
        return;
    }
    if (renameMode_ != RenameMode::None) return;

    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if (ctrl && vk == 'A') {
        SelectAllItems();
        return;
    }
    if (ctrl && shift && vk == 'C') {
        std::vector<std::wstring> paths = GetSelectedPaths();
        if (!paths.empty() && dbl::fs::CopyTextToClipboard(hwnd_, JoinPathsForClipboard(paths))) {
            ShowToast(L"已复制文件路径");
        }
        return;
    }
    if (ctrl && vk == 'C') {
        CopyOrCutSelected(false);
        return;
    }
    if (ctrl && vk == 'X') {
        CopyOrCutSelected(true);
        return;
    }
    if (ctrl && vk == 'V') {
        PasteIntoCurrentDir();
        return;
    }

    switch (vk) {
        case VK_F2:
            if (!selected_.empty()) {
                int idx = (focusedIndex_ >= 0 && selected_.count(focusedIndex_))
                    ? focusedIndex_
                    : GetOrderedSelection().front();
                StartInlineFileRename(idx);
            }
            break;
        case VK_DELETE:
            DeleteSelectedItems();
            break;
        case VK_F5:
            RefreshDirectory();
            break;
        case VK_RETURN:
            OpenSelectedItems();
            break;
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN: {
            int count = static_cast<int>(entries_.size());
            if (count == 0) break;
            LayoutMetrics lm = ComputeLayout();
            int cur = focusedIndex_ >= 0 ? focusedIndex_ : 0;
            int step = 1;
            if (config_.viewMode == ViewMode::IconGrid) {
                if (vk == VK_UP) step = -lm.gridCols;
                else if (vk == VK_DOWN) step = lm.gridCols;
                else if (vk == VK_LEFT) step = -1;
                else step = 1;
            } else {
                if (vk == VK_UP || vk == VK_LEFT) step = -1;
                else step = 1;
            }
            int next = std::clamp(cur + step, 0, count - 1);
            if (shift && anchorIndex_ >= 0) {
                SelectRange(anchorIndex_, next);
            } else if (ctrl) {
                // Move focus cursor without modifying selection.
            } else {
                selected_.clear();
                selected_.insert(next);
                anchorIndex_ = next;
            }
            focusedIndex_ = next;
            EnsureItemVisible(next);
            Invalidate();
            break;
        }
        default:
            break;
    }
}

// ============================================================================
// Selection & File Actions
// ============================================================================

void BoxWindow::SelectAllItems() {
    selected_.clear();
    for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
        selected_.insert(i);
    }
    Invalidate();
}

void BoxWindow::SelectRange(int from, int to) {
    selected_.clear();
    int lo = std::min(from, to);
    int hi = std::max(from, to);
    for (int i = lo; i <= hi; ++i) {
        if (i >= 0 && i < static_cast<int>(entries_.size())) {
            selected_.insert(i);
        }
    }
}

std::vector<int> BoxWindow::GetOrderedSelection() const {
    std::vector<int> out(selected_.begin(), selected_.end());
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<std::wstring> BoxWindow::GetSelectedPaths() const {
    std::vector<std::wstring> paths;
    for (int idx : GetOrderedSelection()) {
        if (idx >= 0 && idx < static_cast<int>(entries_.size())) {
            paths.push_back(entries_[idx].fullPath);
        }
    }
    return paths;
}

void BoxWindow::ActivateEntry(int index) {
    if (index < 0 || index >= static_cast<int>(entries_.size())) return;
    const FileEntry& entry = entries_[index];
    bool launched = false;
    {
        ScopedBlurBlock guard(this);
        if (entry.isDirectory) {
            launched = dbl::fs::OpenInExplorer(entry.fullPath, false) ||
                       dbl::fs::OpenEntry(hwnd_, entry.fullPath);
        } else {
            launched = dbl::fs::OpenEntry(hwnd_, entry.fullPath);
        }
    }
    if (launched) {
        if (callbacks_.onItemLaunched) {
            callbacks_.onItemLaunched(this);
        }
    } else {
        CheckDeferredDeactivation();
    }
}

std::wstring BoxWindow::DisplayNameFor(const FileEntry& entry) const {
    return dbl::fs::FormatEntryDisplayName(
        entry.name, entry.extension, entry.isDirectory, settings_.showFileExtensions);
}

D2D1_COLOR_F BoxWindow::Accent(float alpha) const {
    const uint32_t rgb = GetEffectiveAccentRgb(settings_);
    const bool isDark = ResolveIsDark(settings_.themeMode);
    if (!isDark) {
        return MakeAccentColor(rgb, alpha, 0.0f);
    }
    const float r = static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f;
    const float g = static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f;
    const float b = static_cast<float>(rgb & 0xFFu) / 255.0f;
    const float lum = 0.2126f * r + 0.7152f * g + 0.0722f * b;
    const float lighten = (lum < 0.35f) ? std::max(0.38f, (0.40f - lum) / std::max(0.001f, 1.0f - lum)) : 0.16f;
    return MakeAccentColor(rgb, alpha, lighten);
}

void BoxWindow::OpenSelectedItems() {
    std::vector<int> sel = GetOrderedSelection();
    if (sel.empty()) return;
    if (sel.size() == 1) {
        ActivateEntry(sel[0]);
        return;
    }
    bool anyLaunched = false;
    {
        ScopedBlurBlock guard(this);
        for (int idx : sel) {
            if (idx >= 0 && idx < static_cast<int>(entries_.size())) {
                bool ok = false;
                if (entries_[idx].isDirectory) {
                    ok = dbl::fs::OpenInExplorer(entries_[idx].fullPath, false) ||
                         dbl::fs::OpenEntry(hwnd_, entries_[idx].fullPath);
                } else {
                    ok = dbl::fs::OpenEntry(hwnd_, entries_[idx].fullPath);
                }
                anyLaunched = anyLaunched || ok;
            }
        }
    }
    if (anyLaunched) {
        if (callbacks_.onItemLaunched) {
            callbacks_.onItemLaunched(this);
        }
    } else {
        CheckDeferredDeactivation();
    }
}

void BoxWindow::DeleteSelectedItems() {
    std::vector<std::wstring> paths = GetSelectedPaths();
    if (paths.empty()) return;
    dbl::fs::FileOpResult res = dbl::fs::FileOpResult::Failed;
    {
        ScopedBlurBlock guard(this);
        res = dbl::fs::DeleteToRecycleBinEx(hwnd_, paths);
    }
    if (res == dbl::fs::FileOpResult::Failed) {
        ShowToast(L"删除失败，部分文件可能被占用或无权限");
    }
    if (res != dbl::fs::FileOpResult::Cancelled) {
        RefreshDirectory();
    }
    CheckDeferredDeactivation();
}

void BoxWindow::CopyOrCutSelected(bool cut) {
    std::vector<std::wstring> paths = GetSelectedPaths();
    if (paths.empty()) return;
    if (dbl::fs::CopyOrCutToClipboard(hwnd_, paths, cut)) {
        cutPathsLower_.clear();
        if (cut) {
            for (const auto& p : paths) {
                cutPathsLower_.insert(ToLowerCopy(dbl::fs::NormalizePath(p)));
            }
        }
        Invalidate();
    }
}

void BoxWindow::PasteIntoCurrentDir() {
    if (!dbl::fs::HasClipboardFiles()) return;
    dbl::fs::FileOpResult res = dbl::fs::FileOpResult::Failed;
    {
        ScopedBlurBlock guard(this);
        res = dbl::fs::PasteFromClipboardEx(hwnd_, currentDir_);
    }
    if (res == dbl::fs::FileOpResult::Failed) {
        ShowToast(L"粘贴失败，请检查目标目录权限或磁盘空间");
    } else if (res == dbl::fs::FileOpResult::NoOp) {
        ShowToast(L"文件已在当前文件夹中");
    }
    if (res == dbl::fs::FileOpResult::Succeeded) {
        cutPathsLower_.clear();
        RefreshDirectory();
    } else if (res == dbl::fs::FileOpResult::Failed) {
        RefreshDirectory();
    }
    CheckDeferredDeactivation();
}

// ============================================================================
// Header Buttons & Context Menus
// ============================================================================

void BoxWindow::HandleHeaderButtonClick(HeaderButton btn) {
    LayoutMetrics lm = ComputeLayout();
    auto btnBottomScreen = [&](const D2D1_RECT_F& r) {
        POINT pt{ToPx(r.left), ToPx(r.bottom + 2.0f)};
        ClientToScreen(hwnd_, &pt);
        return pt;
    };

    switch (btn) {
        case HeaderButton::Lock:
            config_.positionLocked = !config_.positionLocked;
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(this);
            Invalidate();
            break;
        case HeaderButton::ViewToggle:
            config_.viewMode = (config_.viewMode == ViewMode::IconGrid) ? ViewMode::List : ViewMode::IconGrid;
            scrollOffset_ = 0.0f;
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(this);
            Invalidate();
            break;
        case HeaderButton::Sort:
            ShowSortMenu(btnBottomScreen(lm.btnSortRect));
            break;
        case HeaderButton::OpenExplorer: {
            bool launched = false;
            {
                ScopedBlurBlock guard(this);
                launched = dbl::fs::OpenInExplorer(currentDir_, false);
            }
            if (launched && callbacks_.onItemLaunched) {
                callbacks_.onItemLaunched(this);
            } else if (!launched) {
                CheckDeferredDeactivation();
            }
            break;
        }
        case HeaderButton::More:
            ShowMoreMenu(btnBottomScreen(lm.btnMoreRect));
            break;
        default:
            break;
    }
}

void BoxWindow::ShowSortMenu(POINT screenPt) {
    const bool isCustom = (config_.sortField == SortField::Custom);
    std::vector<FluentMenuItem> items{
        FluentMenuItem::Radio(kCmdSortName, L"按名称排序", config_.sortField == SortField::Name),
        FluentMenuItem::Radio(kCmdSortDate, L"按修改日期排序", config_.sortField == SortField::DateModified),
        FluentMenuItem::Radio(kCmdSortSize, L"按大小排序", config_.sortField == SortField::Size),
        FluentMenuItem::Radio(kCmdSortType, L"按类型排序", config_.sortField == SortField::Type),
        FluentMenuItem::Radio(kCmdSortCustom, L"自定义排序（拖拽调整）", isCustom),
        FluentMenuItem::Separator(),
        FluentMenuItem::Radio(kCmdSortAsc, L"升序", !isCustom && config_.sortAscending, L"", !isCustom),
        FluentMenuItem::Radio(kCmdSortDesc, L"降序", !isCustom && !config_.sortAscending, L"", !isCustom),
    };

    FluentMenuOptions opts{};
    opts.isDark = ResolveIsDark(settings_.themeMode);
    opts.accentRgb = GetEffectiveAccentRgb(settings_);
    opts.material = settings_.material;
    opts.opacity = settings_.backgroundOpacity;

    UINT cmd = 0;
    {
        ScopedBlurBlock guard(this);
        SetForegroundWindow(hwnd_);
        cmd = ShowFluentPopupMenu(hwnd_, d2d_, items, screenPt, opts);
    }

    if (cmd) HandleCommonBoxMenuCommand(cmd);
    else CheckDeferredDeactivation();
}

void BoxWindow::ShowMoreMenu(POINT screenPt) {
    ShowEmptyContextMenu(screenPt);
}

void BoxWindow::ShowEmptyContextMenu(POINT screenPt) {
    const bool isCustom = (config_.sortField == SortField::Custom);
    std::vector<FluentMenuItem> viewSub{
        FluentMenuItem::Radio(kCmdViewGrid, L"图标网格", config_.viewMode == ViewMode::IconGrid),
        FluentMenuItem::Radio(kCmdViewList, L"详细信息列表", config_.viewMode == ViewMode::List),
    };
    std::vector<FluentMenuItem> sortSub{
        FluentMenuItem::Radio(kCmdSortName, L"名称", config_.sortField == SortField::Name),
        FluentMenuItem::Radio(kCmdSortDate, L"修改日期", config_.sortField == SortField::DateModified),
        FluentMenuItem::Radio(kCmdSortSize, L"大小", config_.sortField == SortField::Size),
        FluentMenuItem::Radio(kCmdSortType, L"类型", config_.sortField == SortField::Type),
        FluentMenuItem::Radio(kCmdSortCustom, L"自定义排序（拖拽调整）", isCustom),
        FluentMenuItem::Separator(),
        FluentMenuItem::Radio(kCmdSortAsc, L"升序", !isCustom && config_.sortAscending, L"", !isCustom),
        FluentMenuItem::Radio(kCmdSortDesc, L"降序", !isCustom && !config_.sortAscending, L"", !isCustom),
    };

    std::vector<FluentMenuItem> items;
    items.push_back(FluentMenuItem::Action(kCmdRefresh, L"刷新", L"\uE72C", L"F5"));
    items.push_back(FluentMenuItem::Action(kCmdNewFolder, L"新建文件夹", L"\uE8F4"));
    if (dbl::fs::HasClipboardFiles()) {
        items.push_back(FluentMenuItem::Action(kCmdPaste, L"粘贴", L"\uE77F", L"Ctrl+V"));
    }
    items.push_back(FluentMenuItem::Separator());
    items.push_back(FluentMenuItem::Submenu(L"视图", std::move(viewSub), L"\uE8A9"));
    items.push_back(FluentMenuItem::Submenu(L"排序方式", std::move(sortSub), L"\uE8CB"));
    items.push_back(FluentMenuItem::Action(kCmdOpenExplorer, L"在资源管理器中打开", L"\uE8DA"));
    items.push_back(FluentMenuItem::Separator());
    items.push_back(FluentMenuItem::Action(kCmdRenameBox, L"重命名收纳盒", L"\uE8AC"));
    items.push_back(FluentMenuItem::Action(kCmdChangeFolder, L"更换映射文件夹...", L"\uE838"));
    items.push_back(FluentMenuItem::Check(kCmdLockPosition, L"锁定位置", config_.positionLocked,
                                            config_.positionLocked ? L"\uE72E" : L"\uE785"));
    items.push_back(FluentMenuItem::Check(kCmdLockSize, L"锁定大小", config_.sizeLocked,
                                            config_.sizeLocked ? L"\uE72E" : L"\uE785"));
    items.push_back(FluentMenuItem::Separator());
    items.push_back(FluentMenuItem::Action(kCmdCreateBox, L"新建收纳盒", L"\uE710"));
    items.push_back(FluentMenuItem::Action(kCmdMapFolder, L"映射新文件夹...", L"\uE8B7"));
    items.push_back(FluentMenuItem::Action(kCmdOpenSettings, L"设置...", L"\uE713"));
    items.push_back(FluentMenuItem::Separator());
    items.push_back(FluentMenuItem::Action(kCmdHideBox, L"隐藏此收纳盒", L"\uED1A"));
    items.push_back(FluentMenuItem::Action(kCmdDeleteBox, L"删除此收纳盒", L"\uE74D", L"", true, false, true));

    FluentMenuOptions opts{};
    opts.isDark = ResolveIsDark(settings_.themeMode);
    opts.accentRgb = GetEffectiveAccentRgb(settings_);
    opts.material = settings_.material;
    opts.opacity = settings_.backgroundOpacity;

    UINT cmd = 0;
    {
        ScopedBlurBlock guard(this);
        SetForegroundWindow(hwnd_);
        cmd = ShowFluentPopupMenu(hwnd_, d2d_, items, screenPt, opts);
    }

    if (cmd) HandleCommonBoxMenuCommand(cmd);
    else CheckDeferredDeactivation();
}

void BoxWindow::ShowItemContextMenu(POINT screenPt) {
    std::vector<int> sel = GetOrderedSelection();
    std::vector<std::wstring> paths = GetSelectedPaths();
    if (sel.empty() || paths.empty()) return;

    auto showFullShellMenu = [&]() {
        const bool extended = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        LaunchShellContextMenuProcess(paths, screenPt, extended);
    };

    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) {
        showFullShellMenu();
        return;
    }

    const bool single = (sel.size() == 1 && paths.size() == 1);
    const bool isDir = single && sel[0] >= 0 && sel[0] < static_cast<int>(entries_.size()) && entries_[sel[0]].isDirectory;
    const bool isRecycleBin = single && dbl::fs::IsRecycleBinShortcut(paths[0]);

    std::vector<FluentMenuItem> items;
    items.push_back(FluentMenuItem::Action(
        kCmdItemOpen, L"打开", isDir ? L"\uE8B7" : L"\uE8A7", L"", true, true));
    if (isRecycleBin) {
        bool hasItems = true;
        const bool queried = dbl::fs::QueryRecycleBinHasItems(hasItems);
        const bool canEmpty = !queried || hasItems;
        items.push_back(FluentMenuItem::Action(
            kCmdItemEmptyRecycleBin, L"清空回收站", L"\uE74D", L"", canEmpty, false, canEmpty));
    }
    if (single) {
        items.push_back(FluentMenuItem::Action(
            kCmdItemShowInExplorer, L"在资源管理器中显示", L"\uE8DA"));
    }
    items.push_back(FluentMenuItem::Separator());
    items.push_back(FluentMenuItem::Action(kCmdItemCut, L"剪切", L"\uE8C6", L"Ctrl+X"));
    items.push_back(FluentMenuItem::Action(kCmdItemCopy, L"复制", L"\uE8C8", L"Ctrl+C"));
    items.push_back(FluentMenuItem::Action(kCmdItemCopyPath, L"复制文件路径", L"\uE71B"));
    items.push_back(FluentMenuItem::Separator());
    if (single) {
        items.push_back(FluentMenuItem::Action(kCmdItemRename, L"重命名", L"\uE8AC", L"F2"));
    }
    items.push_back(FluentMenuItem::Action(kCmdItemDelete, L"删除", L"\uE74D", L"Del", true, false, true));
    if (single) {
        items.push_back(FluentMenuItem::Separator());
        items.push_back(FluentMenuItem::Action(kCmdItemProperties, L"属性", L"\uE90F", L"Alt+Enter"));
    }
    items.push_back(FluentMenuItem::Separator());
    items.push_back(FluentMenuItem::Action(kCmdItemShowMore, L"显示更多选项", L"\uE712", L"Shift+右键"));

    FluentMenuOptions opts{};
    opts.isDark = ResolveIsDark(settings_.themeMode);
    opts.accentRgb = GetEffectiveAccentRgb(settings_);
    opts.material = settings_.material;
    opts.opacity = settings_.backgroundOpacity;

    UINT cmd = 0;
    {
        ScopedBlurBlock guard(this);
        SetForegroundWindow(hwnd_);
        cmd = ShowFluentPopupMenu(hwnd_, d2d_, items, screenPt, opts);
    }

    switch (cmd) {
        case kCmdItemOpen:
            OpenSelectedItems();
            break;
        case kCmdItemEmptyRecycleBin:
            {
                ScopedBlurBlock guard(this);
                dbl::fs::EmptyRecycleBinWithPrompt(hwnd_);
            }
            RefreshDirectory();
            CheckDeferredDeactivation();
            break;
        case kCmdItemShowInExplorer:
            if (!paths.empty()) {
                bool launched = false;
                {
                    ScopedBlurBlock guard(this);
                    launched = dbl::fs::OpenInExplorer(paths[0], true);
                }
                if (launched && callbacks_.onItemLaunched) {
                    callbacks_.onItemLaunched(this);
                } else if (!launched) {
                    CheckDeferredDeactivation();
                }
            }
            break;
        case kCmdItemCut:
            CopyOrCutSelected(true);
            break;
        case kCmdItemCopy:
            CopyOrCutSelected(false);
            break;
        case kCmdItemCopyPath:
            if (dbl::fs::CopyTextToClipboard(hwnd_, JoinPathsForClipboard(paths))) {
                ShowToast(L"已复制文件路径");
            }
            break;
        case kCmdItemRename:
            if (single) {
                StartInlineFileRename(sel[0]);
            }
            break;
        case kCmdItemDelete:
            DeleteSelectedItems();
            break;
        case kCmdItemProperties:
            if (single) {
                bool opened = false;
                {
                    ScopedBlurBlock guard(this);
                    opened = dbl::fs::ShowPropertiesDialog(hwnd_, paths[0]);
                }
                if (opened && callbacks_.onItemLaunched) {
                    callbacks_.onItemLaunched(this);
                } else if (!opened) {
                    CheckDeferredDeactivation();
                }
            }
            break;
        case kCmdItemShowMore:
            showFullShellMenu();
            break;
        default:
            CheckDeferredDeactivation();
            break;
    }
}

void BoxWindow::CleanupShellMenuProcess(bool terminateIfRunning) {
    if (hwnd_ && IsWindow(hwnd_)) {
        KillTimer(hwnd_, kTimerShellMenuWatch);
    }
    if (shellMenuChildProc_) {
        if (terminateIfRunning && WaitForSingleObject(shellMenuChildProc_, 0) == WAIT_TIMEOUT) {
            TerminateProcess(shellMenuChildProc_, 9);
            WaitForSingleObject(shellMenuChildProc_, 300);
        }
        CloseHandle(shellMenuChildProc_);
        shellMenuChildProc_ = nullptr;
    }
    if (shellMenuReadyEvent_) {
        CloseHandle(shellMenuReadyEvent_);
        shellMenuReadyEvent_ = nullptr;
    }
    shellMenuShown_ = false;
    shellMenuRunning_ = false;
    shellMenuStartMs_ = 0;
}

void BoxWindow::LaunchShellContextMenuProcess(
    const std::vector<std::wstring>& paths,
    POINT screenPt,
    bool extended) {
    if (paths.empty()) return;

    CleanupShellMenuProcess(true);

    wchar_t exePath[MAX_PATH * 2]{};
    DWORD len = GetModuleFileNameW(nullptr, exePath, static_cast<DWORD>(sizeof(exePath) / sizeof(exePath[0])));
    if (len == 0) {
        ShowToast(L"无法启动系统右键菜单");
        CheckDeferredDeactivation();
        return;
    }

    const std::wstring eventName =
        L"Local\\DeskBoxLite_ShellMenuReady_" +
        std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64());
    HANDLE readyEvent = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());

    const bool isDark = ResolveIsDark(settings_.themeMode);
    std::wstring cmdLine = dbl::fs::QuoteShellMenuArg(exePath);
    cmdLine += L" --shell-menu";
    cmdLine += L" --x " + std::to_wstring(screenPt.x);
    cmdLine += L" --y " + std::to_wstring(screenPt.y);
    if (readyEvent) {
        cmdLine += L" --event " + dbl::fs::QuoteShellMenuArg(eventName);
    }
    cmdLine += isDark ? L" --dark" : L" --light";
    if (extended) {
        cmdLine += L" --extended";
    }
    cmdLine += L" --";
    for (const auto& p : paths) {
        cmdLine += L" " + dbl::fs::QuoteShellMenuArg(p);
    }

    std::vector<wchar_t> mutableCmd(cmdLine.begin(), cmdLine.end());
    mutableCmd.push_back(L'\0');

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(
        exePath,
        mutableCmd.data(),
        nullptr,
        nullptr,
        FALSE,
        CREATE_NO_WINDOW,
        nullptr,
        nullptr,
        &si,
        &pi);
    if (!ok) {
        if (readyEvent) CloseHandle(readyEvent);
        ShowToast(L"无法启动系统右键菜单");
        CheckDeferredDeactivation();
        return;
    }

    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);

    shellMenuChildProc_ = pi.hProcess;
    shellMenuReadyEvent_ = readyEvent;
    shellMenuStartMs_ = GetTickCount64();
    shellMenuShown_ = false;
    shellMenuRunning_ = true;

    if (hwnd_ && IsWindow(hwnd_)) {
        SetTimer(hwnd_, kTimerShellMenuWatch, 50, nullptr);
    }
}

void BoxWindow::PollShellMenuProcess() {
    if (!shellMenuChildProc_) {
        CleanupShellMenuProcess(false);
        return;
    }

    if (!shellMenuShown_ && shellMenuReadyEvent_ &&
        WaitForSingleObject(shellMenuReadyEvent_, 0) == WAIT_OBJECT_0) {
        shellMenuShown_ = true;
    }

    const DWORD waitRes = WaitForSingleObject(shellMenuChildProc_, 0);
    if (waitRes == WAIT_OBJECT_0) {
        DWORD exitCode = 0;
        GetExitCodeProcess(shellMenuChildProc_, &exitCode);
        CleanupShellMenuProcess(false);
        RefreshDirectory();
        if (exitCode == 1) {
            if (callbacks_.onItemLaunched) {
                callbacks_.onItemLaunched(this);
            }
        } else if (exitCode == 3) {
            ShowToast(L"无法打开系统右键菜单");
            CheckDeferredDeactivation();
        } else if (exitCode != 0 && exitCode != 2) {
            ShowToast(L"第三方右键菜单扩展异常退出");
            CheckDeferredDeactivation();
        } else {
            CheckDeferredDeactivation();
        }
        return;
    }

    // Only enforce timeout while the menu has NOT yet become visible (prevents killing
    // a healthy menu while the user is reading it).
    if (!shellMenuShown_ && (GetTickCount64() - shellMenuStartMs_) > 10000) {
        CleanupShellMenuProcess(true);
        ShowToast(L"系统右键菜单加载超时（第三方扩展无响应）");
        CheckDeferredDeactivation();
    }
}

void BoxWindow::HandleCommonBoxMenuCommand(UINT cmdId) {
    switch (cmdId) {
        case kCmdRefresh:
            RefreshDirectory();
            break;
        case kCmdNewFolder: {
            std::wstring createdPath;
            if (dbl::fs::CreateNewFolder(currentDir_, L"新建文件夹", &createdPath)) {
                RefreshDirectory();
                for (int i = 0; i < static_cast<int>(entries_.size()); ++i) {
                    if (dbl::fs::ArePathsEqual(entries_[i].fullPath, createdPath)) {
                        selected_.clear();
                        selected_.insert(i);
                        focusedIndex_ = i;
                        anchorIndex_ = i;
                        EnsureItemVisible(i);
                        Invalidate();
                        StartInlineFileRename(i);
                        break;
                    }
                }
            } else {
                ShowToast(L"新建文件夹失败，请检查目录权限");
            }
            break;
        }
        case kCmdPaste:
            PasteIntoCurrentDir();
            break;
        case kCmdViewGrid:
            config_.viewMode = ViewMode::IconGrid;
            scrollOffset_ = 0.0f;
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(this);
            Invalidate();
            break;
        case kCmdViewList:
            config_.viewMode = ViewMode::List;
            scrollOffset_ = 0.0f;
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(this);
            Invalidate();
            break;
        case kCmdSortName:
        case kCmdSortDate:
        case kCmdSortSize:
        case kCmdSortType:
            if (cmdId == kCmdSortName) config_.sortField = SortField::Name;
            else if (cmdId == kCmdSortDate) config_.sortField = SortField::DateModified;
            else if (cmdId == kCmdSortSize) config_.sortField = SortField::Size;
            else config_.sortField = SortField::Type;
            dbl::fs::SortEntries(entries_, config_.sortField, config_.sortAscending, &config_.customOrder);
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(this);
            Invalidate();
            break;
        case kCmdSortCustom:
            if (config_.customOrder.empty()) {
                SnapshotCustomOrderFromEntries();
            }
            config_.sortField = SortField::Custom;
            dbl::fs::SortEntries(entries_, config_.sortField, config_.sortAscending, &config_.customOrder);
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(this);
            Invalidate();
            break;
        case kCmdSortAsc:
        case kCmdSortDesc:
            config_.sortAscending = (cmdId == kCmdSortAsc);
            dbl::fs::SortEntries(entries_, config_.sortField, config_.sortAscending, &config_.customOrder);
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(this);
            Invalidate();
            break;
        case kCmdOpenExplorer: {
            bool launched = false;
            {
                ScopedBlurBlock guard(this);
                launched = dbl::fs::OpenInExplorer(currentDir_, false);
            }
            if (launched && callbacks_.onItemLaunched) {
                callbacks_.onItemLaunched(this);
            } else if (!launched) {
                CheckDeferredDeactivation();
            }
            break;
        }
        case kCmdRenameBox:
            StartInlineTitleRename();
            break;
        case kCmdLockPosition:
            config_.positionLocked = !config_.positionLocked;
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(this);
            Invalidate();
            break;
        case kCmdLockSize:
            config_.sizeLocked = !config_.sizeLocked;
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(this);
            Invalidate();
            break;
        case kCmdChangeFolder: {
            std::wstring picked;
            bool ok = false;
            {
                ScopedBlurBlock guard(this);
                ok = dbl::fs::PickFolderDialog(hwnd_, L"选择映射文件夹", picked);
            }
            if (ok && !picked.empty()) {
                config_.folderPath = dbl::fs::NormalizePath(picked);
                config_.isManaged = false;
                config_.customOrder.clear();
                if (config_.sortField == SortField::Custom) {
                    config_.sortField = SortField::Name;
                }
                currentDir_ = config_.folderPath;
                selected_.clear();
                anchorIndex_ = -1;
                focusedIndex_ = -1;
                hoveredIndex_ = -1;
                cutPathsLower_.clear();
                scrollOffset_ = 0.0f;
                UpdateDropTargetDir();
                RefreshDirectory();
                if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(this);
            }
            CheckDeferredDeactivation();
            break;
        }
        case kCmdCreateBox:
            if (callbacks_.onRequestCreateBox) callbacks_.onRequestCreateBox(this);
            break;
        case kCmdMapFolder:
            if (callbacks_.onRequestMapFolder) callbacks_.onRequestMapFolder(this);
            break;
        case kCmdOpenSettings:
            if (callbacks_.onRequestOpenSettings) callbacks_.onRequestOpenSettings(this);
            break;
        case kCmdHideBox:
            if (callbacks_.onRequestHideBox) callbacks_.onRequestHideBox(this);
            break;
        case kCmdDeleteBox:
            if (callbacks_.onRequestDeleteBox) callbacks_.onRequestDeleteBox(this);
            break;
        default:
            break;
    }
}

// ============================================================================
// Inline Rename (Box Title & File Entry)
// ============================================================================

LRESULT CALLBACK BoxWindow::RenameEditSubclassProc(
    HWND hwnd,
    UINT msg,
    WPARAM wp,
    LPARAM lp,
    UINT_PTR /*subclassId*/,
    DWORD_PTR refData) {
    auto* self = reinterpret_cast<BoxWindow*>(refData);
    if (msg == WM_KEYDOWN) {
        if (wp == VK_RETURN) {
            if (self) self->CommitInlineRename();
            return 0;
        }
        if (wp == VK_ESCAPE) {
            if (self) self->CancelInlineRename();
            return 0;
        }
    } else if (msg == WM_KILLFOCUS) {
        if (self && !self->renameFinalizing_) {
            self->CommitInlineRename();
        }
        return 0;
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, &BoxWindow::RenameEditSubclassProc, kRenameSubclassId);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

void BoxWindow::StartInlineTitleRename() {
    CancelInlineRename();
    LayoutMetrics lm = ComputeLayout();
    const float left = std::max(8.0f, lm.titleRect.left - 4.0f);
    float right = lm.width - 10.0f;
    if (settings_.showHeaderActions && lm.btnViewRect.left > left) {
        right = lm.btnViewRect.left - 6.0f;
    } else if (config_.positionLocked && lm.btnLockRect.left > left) {
        right = lm.btnLockRect.left - 6.0f;
    }
    right = std::max(left + 28.0f, right);
    D2D1_RECT_F r = D2D1::RectF(left, 6.0f, right, lm.headerH - 6.0f);
    renameMode_ = RenameMode::BoxTitle;
    renameItemIndex_ = -1;
    renameOldPath_.clear();
    BeginInlineEdit(r, config_.title, false);
}

void BoxWindow::StartInlineFileRename(int index) {
    if (index < 0 || index >= static_cast<int>(entries_.size())) return;
    CancelInlineRename();
    LayoutMetrics lm = ComputeLayout();
    D2D1_RECT_F itemRect = GetItemRect(index, lm);
    D2D1_RECT_F editRect;
    if (config_.viewMode == ViewMode::IconGrid) {
        const float top = itemRect.top + 4.0f + kGridIconSize + 3.0f;
        editRect = D2D1::RectF(
            itemRect.left + 2.0f,
            top,
            itemRect.right - 2.0f,
            std::min(itemRect.bottom - 2.0f, top + 24.0f));
    } else {
        editRect = D2D1::RectF(
            itemRect.left + 8.0f + kListIconSize + 5.0f,
            itemRect.top + 3.0f,
            std::max(itemRect.left + 120.0f, itemRect.right - 10.0f),
            itemRect.bottom - 3.0f);
    }

    renameMode_ = RenameMode::FileEntry;
    renameItemIndex_ = index;
    renameOldPath_ = entries_[index].fullPath;
    const bool isShortcut = !entries_[index].isDirectory &&
                            dbl::fs::IsHiddenShortcutExtension(entries_[index].extension);
    const std::wstring initialText = isShortcut
        ? dbl::fs::FormatEntryDisplayName(entries_[index].name, entries_[index].extension, false, false)
        : entries_[index].name;
    BeginInlineEdit(editRect, initialText, !entries_[index].isDirectory && !isShortcut);
}

void BoxWindow::BeginInlineEdit(const D2D1_RECT_F& dipRect, const std::wstring& initialText, bool selectBaseName) {
    if (!renameHoldingBlur_) {
        ++blurBlockDepth_;
        renameHoldingBlur_ = true;
    }
    renameFinalizing_ = false;
    StopTooltipTimer(true);

    renamePillRect_ = dipRect;
    const bool isDark = ResolveIsDark(settings_.themeMode);
    if (renameBgBrush_) {
        DeleteObject(renameBgBrush_);
        renameBgBrush_ = nullptr;
    }
    renameBgBrush_ = CreateSolidBrush(isDark ? RGB(42, 42, 50) : RGB(252, 252, 254));

    const float padX = 5.0f;
    const float padY = 3.0f;
    const D2D1_RECT_F innerDip = D2D1::RectF(
        dipRect.left + padX,
        dipRect.top + padY,
        std::max(dipRect.left + padX + 24.0f, dipRect.right - padX),
        std::max(dipRect.top + padY + 14.0f, dipRect.bottom - padY));

    DWORD style = WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL;
    if (renameMode_ == RenameMode::FileEntry && config_.viewMode == ViewMode::IconGrid) {
        style |= ES_CENTER;
    }

    renameEditHwnd_ = CreateWindowExW(
        0,
        L"EDIT",
        initialText.c_str(),
        style,
        ToPx(innerDip.left),
        ToPx(innerDip.top),
        std::max(28, ToPx(innerDip.right - innerDip.left)),
        std::max(16, ToPx(innerDip.bottom - innerDip.top)),
        hwnd_,
        nullptr,
        hInstance_,
        nullptr);

    if (!renameEditHwnd_) {
        if (renameBgBrush_) {
            DeleteObject(renameBgBrush_);
            renameBgBrush_ = nullptr;
        }
        renameMode_ = RenameMode::None;
        if (renameHoldingBlur_) {
            renameHoldingBlur_ = false;
            if (blurBlockDepth_ > 0) --blurBlockDepth_;
        }
        return;
    }

    const float fontDip = (renameMode_ == RenameMode::BoxTitle) ? 13.5f
                        : (config_.viewMode == ViewMode::IconGrid ? 11.5f : 12.5f);
    HFONT font = CreateFontW(
        -std::max(11, ToPx(fontDip)),
        0, 0, 0,
        renameMode_ == RenameMode::BoxTitle ? FW_SEMIBOLD : FW_NORMAL,
        FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS,
        L"Microsoft YaHei UI");
    if (font) {
        SendMessageW(renameEditHwnd_, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
        SetPropW(renameEditHwnd_, L"DBL_RenameFont", font);
    }

    SetWindowSubclass(renameEditHwnd_, &BoxWindow::RenameEditSubclassProc, kRenameSubclassId, reinterpret_cast<DWORD_PTR>(this));
    SetFocus(renameEditHwnd_);

    if (selectBaseName) {
        size_t dot = initialText.rfind(L'.');
        if (dot != std::wstring::npos && dot > 0) {
            SendMessageW(renameEditHwnd_, EM_SETSEL, 0, static_cast<LPARAM>(dot));
        } else {
            SendMessageW(renameEditHwnd_, EM_SETSEL, 0, -1);
        }
    } else {
        SendMessageW(renameEditHwnd_, EM_SETSEL, 0, -1);
    }
    Invalidate();
}

void BoxWindow::CommitInlineRename() {
    if (renameFinalizing_ || renameMode_ == RenameMode::None || !renameEditHwnd_) return;
    renameFinalizing_ = true;

    int len = GetWindowTextLengthW(renameEditHwnd_);
    std::wstring newText(static_cast<size_t>(std::max(0, len)) + 1, L'\0');
    GetWindowTextW(renameEditHwnd_, newText.data(), static_cast<int>(newText.size()));
    newText.resize(wcslen(newText.c_str()));

    RenameMode mode = renameMode_;
    std::wstring oldPath = renameOldPath_;
    DestroyInlineEdit();

    // Trim leading/trailing whitespace
    while (!newText.empty() && iswspace(newText.front())) newText.erase(newText.begin());
    while (!newText.empty() && iswspace(newText.back())) newText.pop_back();

    if (!newText.empty()) {
        if (mode == RenameMode::BoxTitle) {
            if (newText != config_.title) {
                config_.title = newText;
                if (hwnd_) SetWindowTextW(hwnd_, config_.title.c_str());
                if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(this);
            }
        } else if (mode == RenameMode::FileEntry) {
            const std::wstring oldName = dbl::fs::GetFileName(oldPath);
            const std::wstring finalName = dbl::fs::RestoreHiddenShortcutExtension(oldName, newText);
            std::wstring newPath;
            if (dbl::fs::RenameEntry(oldPath, finalName, &newPath)) {
                if (config_.sortField == SortField::Custom) {
                    const std::wstring newName = newPath.empty() ? finalName : dbl::fs::GetFileName(newPath);
                    bool updated = false;
                    for (auto& name : config_.customOrder) {
                        if (_wcsicmp(name.c_str(), oldName.c_str()) == 0) {
                            name = newName;
                            updated = true;
                            break;
                        }
                    }
                    if (updated && callbacks_.onConfigChanged) {
                        callbacks_.onConfigChanged(this);
                    }
                }
                RefreshDirectory();
            } else {
                ShowToast(L"重命名失败，名称无效、已存在或文件被占用");
            }
        }
    }
    Invalidate();
}

void BoxWindow::CancelInlineRename() {
    if (renameMode_ == RenameMode::None) return;
    renameFinalizing_ = true;
    DestroyInlineEdit();
    Invalidate();
}

void BoxWindow::DestroyInlineEdit() {
    bool hadEdit = false;
    if (renameEditHwnd_) {
        hadEdit = true;
        HWND h = renameEditHwnd_;
        renameEditHwnd_ = nullptr;
        HFONT font = reinterpret_cast<HFONT>(GetPropW(h, L"DBL_RenameFont"));
        RemovePropW(h, L"DBL_RenameFont");
        DestroyWindow(h);
        if (font) DeleteObject(font);
    }
    if (renameBgBrush_) {
        DeleteObject(renameBgBrush_);
        renameBgBrush_ = nullptr;
    }
    renamePillRect_ = D2D1::RectF(0, 0, 0, 0);
    renameMode_ = RenameMode::None;
    renameItemIndex_ = -1;
    renameOldPath_.clear();
    renameFinalizing_ = false;
    if (renameHoldingBlur_) {
        renameHoldingBlur_ = false;
        if (blurBlockDepth_ > 0) --blurBlockDepth_;
    }
    if (hadEdit && hwnd_ && IsWindow(hwnd_) && GetActiveWindow() == hwnd_) {
        SetFocus(hwnd_);
    }
}

// ============================================================================
// Utilities
// ============================================================================

std::wstring BoxWindow::FormatCompactDate(uint64_t fileTimeTicks) const {
    if (fileTimeTicks == 0) return L"";
    FILETIME ft{};
    ft.dwLowDateTime = static_cast<DWORD>(fileTimeTicks & 0xFFFFFFFFULL);
    ft.dwHighDateTime = static_cast<DWORD>(fileTimeTicks >> 32);
    FILETIME localFt{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &localFt) || !FileTimeToSystemTime(&localFt, &st)) {
        return L"";
    }
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t buf[32]{};
    if (st.wYear == now.wYear) {
        swprintf_s(buf, L"%02u/%02u", st.wMonth, st.wDay);
    } else {
        swprintf_s(buf, L"%04u/%02u", st.wYear, st.wMonth);
    }
    return buf;
}

// ============================================================================
// Window Procedure
// ============================================================================

LRESULT CALLBACK BoxWindow::WndProcStatic(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    BoxWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<BoxWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        if (self) self->hwnd_ = hwnd;
    } else {
        self = reinterpret_cast<BoxWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        return self->WndProc(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT BoxWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    // Forward owner-drawn Explorer context menu messages
    if (shellMenu_.IsActive() &&
        (msg == WM_INITMENUPOPUP || msg == WM_DRAWITEM || msg == WM_MEASUREITEM || msg == WM_MENUCHAR)) {
        LRESULT menuResult = 0;
        if (shellMenu_.HandleWindowMessage(hwnd, msg, wp, lp, &menuResult)) {
            return menuResult;
        }
    }

    switch (msg) {
        case WM_ERASEBKGND:
            return 1; // zero white flash

        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORSTATIC: {
            if (renameEditHwnd_ && reinterpret_cast<HWND>(lp) == renameEditHwnd_) {
                HDC hdcEdit = reinterpret_cast<HDC>(wp);
                const bool isDark = ResolveIsDark(settings_.themeMode);
                SetTextColor(hdcEdit, isDark ? RGB(244, 244, 246) : RGB(26, 26, 30));
                SetBkColor(hdcEdit, isDark ? RGB(42, 42, 50) : RGB(252, 252, 254));
                return reinterpret_cast<LRESULT>(renameBgBrush_ ? renameBgBrush_ : GetStockObject(NULL_BRUSH));
            }
            break;
        }

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC hdc = BeginPaint(hwnd, &ps);
            Render(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_PRINTCLIENT:
            Render(reinterpret_cast<HDC>(wp));
            return 0;

        case WM_SIZE: {
            LayoutMetrics lm = ComputeLayout();
            scrollOffset_ = std::clamp(scrollOffset_, 0.0f, lm.maxScroll);
            Invalidate();
            return 0;
        }

        case WM_WINDOWPOSCHANGING: {
            auto* wpInfo = reinterpret_cast<WINDOWPOS*>(lp);
            if (wpInfo && !(wpInfo->flags & SWP_NOZORDER)) {
                const bool promotingTopmost =
                    wpInfo->hwndInsertAfter == HWND_TOPMOST ||
                    (wpInfo->hwndInsertAfter == HWND_TOP && dbl::win::IsWindowTopMost(hwnd));
                const bool aboveTaskbarTarget =
                    !promotingTopmost &&
                    wpInfo->hwndInsertAfter != nullptr &&
                    wpInfo->hwndInsertAfter != HWND_BOTTOM &&
                    wpInfo->hwndInsertAfter != HWND_NOTOPMOST &&
                    dbl::win::IsWindowAboveTaskbar(wpInfo->hwndInsertAfter);
                if (promotingTopmost || aboveTaskbarTarget) {
                    if (HWND anchor = dbl::win::FindLowestTaskbarAnchor()) {
                        if (anchor != hwnd) {
                            wpInfo->hwndInsertAfter = anchor;
                        }
                    }
                }
            }
            break;
        }

        case WM_GETMINMAXINFO: {
            auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
            mmi->ptMinTrackSize.x = MulDiv(kMinWindowW, static_cast<int>(dpi_), 96);
            mmi->ptMinTrackSize.y = MulDiv(kMinWindowH, static_cast<int>(dpi_), 96);
            return 0;
        }

        case WM_NCHITTEST: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (!config_.sizeLocked) {
                RECT rc{};
                GetWindowRect(hwnd, &rc);
                int border = MulDiv(6, static_cast<int>(dpi_), 96);
                int corner = MulDiv(12, static_cast<int>(dpi_), 96);

                bool left = pt.x < rc.left + border;
                bool right = pt.x >= rc.right - border;
                bool top = pt.y < rc.top + border;
                bool bottom = pt.y >= rc.bottom - border;

                bool cLeft = pt.x < rc.left + corner;
                bool cRight = pt.x >= rc.right - corner;
                bool cTop = pt.y < rc.top + corner;
                bool cBottom = pt.y >= rc.bottom - corner;

                if (cTop && cLeft && (top || left)) return HTTOPLEFT;
                if (cTop && cRight && (top || right)) return HTTOPRIGHT;
                if (cBottom && cLeft && (bottom || left)) return HTBOTTOMLEFT;
                if (cBottom && cRight && (bottom || right)) return HTBOTTOMRIGHT;
                if (left) return HTLEFT;
                if (right) return HTRIGHT;
                if (top) return HTTOP;
                if (bottom) return HTBOTTOM;
            }

            POINT clientPt = pt;
            ScreenToClient(hwnd, &clientPt);
            float dipX = ToDip(clientPt.x);
            float dipY = ToDip(clientPt.y);
            LayoutMetrics lm = ComputeLayout();
            if (!config_.positionLocked && dipY < lm.headerH && renameMode_ != RenameMode::BoxTitle) {
                if (HitTestHeaderButton(dipX, dipY, lm) == HeaderButton::None) {
                    return HTCAPTION;
                }
            }
            return HTCLIENT;
        }

        case WM_NCLBUTTONDBLCLK: {
            // Forward double-click on header caption area to inline box title rename
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            LayoutMetrics lm = ComputeLayout();
            if (ToDip(pt.y) <= lm.headerH &&
                HitTestHeaderButton(ToDip(pt.x), ToDip(pt.y), lm) == HeaderButton::None) {
                StartInlineTitleRename();
                return 0;
            }
            break;
        }

        case WM_NCRBUTTONUP: {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ShowEmptyContextMenu(pt);
            return 0;
        }

        case WM_ENTERSIZEMOVE:
            if (renameMode_ != RenameMode::None) {
                CommitInlineRename();
            }
            StopTooltipTimer(true);
            snapTargets_.clear();
            if (callbacks_.onGetSnapTargets) {
                snapTargets_ = callbacks_.onGetSnapTargets(this);
            }
            GetCursorPos(&dragStartCursor_);
            GetWindowRect(hwnd, &dragStartRect_);
            stickySnapH_.reset();
            stickySnapV_.reset();
            return 0;

        case WM_MOVING: {
            if (settings_.snapEnabled && !(GetKeyState(VK_MENU) & 0x8000)) {
                POINT cur{};
                GetCursorPos(&cur);
                const int dx = cur.x - dragStartCursor_.x;
                const int dy = cur.y - dragStartCursor_.y;
                RECT proposed{
                    dragStartRect_.left + dx,
                    dragStartRect_.top + dy,
                    dragStartRect_.right + dx,
                    dragStartRect_.bottom + dy
                };
                RECT work = dbl::win::GetMonitorWorkAreaForRect(proposed);
                const int spacingPx = ToPx(static_cast<float>(settings_.snapSpacing));
                const int engagePx = ToPx(10.0f);
                const int releasePx = ToPx(14.0f);
                auto res = dbl::win::ResolveMove(
                    proposed, snapTargets_, &work, spacingPx, engagePx, releasePx,
                    stickySnapH_, stickySnapV_);
                *reinterpret_cast<RECT*>(lp) = res.bounds;
                const bool changed = SnapMatchChanged(stickySnapH_, res.horizontal) ||
                                     SnapMatchChanged(stickySnapV_, res.vertical);
                stickySnapH_ = res.horizontal;
                stickySnapV_ = res.vertical;
                if (changed) Invalidate();
                return TRUE;
            }
            if (stickySnapH_.has_value() || stickySnapV_.has_value()) {
                stickySnapH_.reset();
                stickySnapV_.reset();
                Invalidate();
            }
            break;
        }

        case WM_SIZING: {
            if (settings_.snapEnabled && !(GetKeyState(VK_MENU) & 0x8000)) {
                RECT* rc = reinterpret_cast<RECT*>(lp);
                RECT work = dbl::win::GetMonitorWorkAreaForRect(*rc);
                const int spacingPx = ToPx(static_cast<float>(settings_.snapSpacing));
                const int threshPx = ToPx(10.0f);
                const int minW = MulDiv(kMinWindowW, static_cast<int>(dpi_), 96);
                const int minH = MulDiv(kMinWindowH, static_cast<int>(dpi_), 96);

                std::optional<dbl::win::SnapMatch> newH;
                std::optional<dbl::win::SnapMatch> newV;

                if (wp == WMSZ_LEFT || wp == WMSZ_TOPLEFT || wp == WMSZ_BOTTOMLEFT) {
                    newH = dbl::win::ResolveResizeEdge(
                        *rc, dbl::win::SnapEdge::Left, snapTargets_, &work, spacingPx, threshPx, minW);
                    if (newH.has_value()) rc->left = newH->coordinate;
                } else if (wp == WMSZ_RIGHT || wp == WMSZ_TOPRIGHT || wp == WMSZ_BOTTOMRIGHT) {
                    newH = dbl::win::ResolveResizeEdge(
                        *rc, dbl::win::SnapEdge::Right, snapTargets_, &work, spacingPx, threshPx, minW);
                    if (newH.has_value()) rc->right = newH->coordinate;
                }

                if (wp == WMSZ_TOP || wp == WMSZ_TOPLEFT || wp == WMSZ_TOPRIGHT) {
                    newV = dbl::win::ResolveResizeEdge(
                        *rc, dbl::win::SnapEdge::Top, snapTargets_, &work, spacingPx, threshPx, minH);
                    if (newV.has_value()) rc->top = newV->coordinate;
                } else if (wp == WMSZ_BOTTOM || wp == WMSZ_BOTTOMLEFT || wp == WMSZ_BOTTOMRIGHT) {
                    newV = dbl::win::ResolveResizeEdge(
                        *rc, dbl::win::SnapEdge::Bottom, snapTargets_, &work, spacingPx, threshPx, minH);
                    if (newV.has_value()) rc->bottom = newV->coordinate;
                }

                const bool changed = SnapMatchChanged(stickySnapH_, newH) ||
                                     SnapMatchChanged(stickySnapV_, newV);
                stickySnapH_ = newH;
                stickySnapV_ = newV;
                if (changed) Invalidate();
                return TRUE;
            }
            if (stickySnapH_.has_value() || stickySnapV_.has_value()) {
                stickySnapH_.reset();
                stickySnapV_.reset();
                Invalidate();
            }
            break;
        }

        case WM_EXITSIZEMOVE:
            snapTargets_.clear();
            if (stickySnapH_.has_value() || stickySnapV_.has_value()) {
                stickySnapH_.reset();
                stickySnapV_.reset();
                Invalidate();
            }
            SyncConfigFromWindowRect();
            if (callbacks_.onGeometryChanged) callbacks_.onGeometryChanged(this);
            return 0;

        case WM_DPICHANGED: {
            if (renameMode_ != RenameMode::None) {
                CommitInlineRename();
            }
            UINT newDpi = HIWORD(wp);
            if (newDpi > 0) dpi_ = newDpi;
            auto* suggested = reinterpret_cast<RECT*>(lp);
            if (suggested) {
                const int newW = suggested->right - suggested->left;
                const int newH = suggested->bottom - suggested->top;
                SetWindowPos(
                    hwnd, nullptr,
                    suggested->left, suggested->top,
                    newW, newH,
                    SWP_NOZORDER | SWP_NOACTIVATE);
                if (!snapTargets_.empty()) {
                    dragStartRect_.right = dragStartRect_.left + newW;
                    dragStartRect_.bottom = dragStartRect_.top + newH;
                }
            }
            if (rt_) {
                rt_->SetDpi(static_cast<float>(dpi_), static_cast<float>(dpi_));
            }
            DiscardBitmaps();
            {
                const LayoutMetrics lm = ComputeLayout();
                scrollOffset_ = std::clamp(scrollOffset_, 0.0f, lm.maxScroll);
            }
            ApplySettings(settings_, true);
            return 0;
        }

        case WM_MOUSEMOVE:
            trackingNcLeave_ = false;
            OnMouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;

        case WM_NCMOUSEMOVE:
            trackingLeave_ = false;
            OnNcMouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;

        case WM_MOUSELEAVE:
            trackingLeave_ = false;
            OnMouseLeave();
            return 0;

        case WM_NCMOUSELEAVE:
            trackingNcLeave_ = false;
            OnMouseLeave();
            return 0;

        case WM_LBUTTONDOWN:
            OnLButtonDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), wp);
            return 0;

        case WM_LBUTTONUP:
            OnLButtonUp(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;

        case WM_LBUTTONDBLCLK:
            OnLButtonDblClk(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;

        case WM_RBUTTONUP:
            OnRButtonUp(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            return 0;

        case WM_MOUSEWHEEL:
            OnMouseWheel(GET_WHEEL_DELTA_WPARAM(wp));
            return 0;

        case WM_KEYDOWN:
            OnKeyDown(wp);
            return 0;

        case WM_SYSKEYDOWN:
            if (wp == VK_RETURN && renameMode_ == RenameMode::None) {
                std::vector<int> sel = GetOrderedSelection();
                if (sel.size() == 1 && sel[0] >= 0 && sel[0] < static_cast<int>(entries_.size())) {
                    bool opened = false;
                    {
                        ScopedBlurBlock guard(this);
                        opened = dbl::fs::ShowPropertiesDialog(hwnd_, entries_[sel[0]].fullPath);
                    }
                    if (opened && callbacks_.onItemLaunched) {
                        callbacks_.onItemLaunched(this);
                    } else if (!opened) {
                        CheckDeferredDeactivation();
                    }
                    return 0;
                }
            }
            break;

        case WM_TIMER:
            OnTimer(wp);
            return 0;

        case WM_APP_FOLDER_CHANGED:
            RefreshDirectory();
            return 0;

        case WM_APP_ICON_READY:
            if (!iconBatchPending_) {
                if (SetTimer(hwnd, kTimerIconBatch, 40, nullptr) != 0) {
                    iconBatchPending_ = true;
                } else {
                    Invalidate();
                }
            }
            return 0;

        case WM_DESTROY:
            KillTimer(hwnd, kTimerHoverAnim);
            KillTimer(hwnd, kTimerTooltip);
            KillTimer(hwnd, kTimerHeaderTooltipFade);
            KillTimer(hwnd, kTimerIconBatch);
            KillTimer(hwnd, kTimerToastHide);
            KillTimer(hwnd, kTimerReorderAutoScroll);
            KillTimer(hwnd, kTimerShellMenuWatch);
            CleanupShellMenuProcess(true);
            iconBatchPending_ = false;
            reorderScrollVelocity_ = 0;
            toastText_.clear();
            tooltipVisible_ = false;
            tooltipIndex_ = -1;
            headerTooltipVisible_ = false;
            headerTooltipBtn_ = HeaderButton::None;
            headerTooltipAlpha_ = 0.0f;
            watcher_.Stop();
            RevokeDragDrop(hwnd);
            if (hwnd_ == hwnd) {
                hwnd_ = nullptr;
            }
            DestroyInlineEdit();
            ReleaseGraphicsOnHide();
            return 0;

        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (hwnd_ == hwnd) {
                hwnd_ = nullptr;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);

        case WM_ACTIVATE: {
            WORD state = LOWORD(wp);
            if (state == WA_INACTIVE) {
                StopTooltipTimer(true);
                if (callbacks_.onDeactivated) callbacks_.onDeactivated(this);
            } else {
                if (callbacks_.onActivated) callbacks_.onActivated(this);
            }
            return 0;
        }

        case WM_SETTINGCHANGE: {
            bool isDark = ResolveIsDark(settings_.themeMode);
            dbl::win::ApplyAppMenuTheme(settings_.themeMode);
            dbl::win::ApplyWindowBackdrop(
                hwnd, settings_.material, settings_.cornerStyle,
                isDark, settings_.showBorder, settings_.backgroundOpacity,
                true, GetEffectiveAccentRgb(settings_));
            Invalidate();
            return 0;
        }

        case WM_CAPTURECHANGED:
            draggingScrollbar_ = false;
            marqueeActive_ = false;
            mouseDownOnItem_ = false;
            if (reorderDragActive_) {
                reorderDragActive_ = false;
                reorderInsertIndex_ = -1;
                StopReorderAutoScroll();
                Invalidate();
            }
            return 0;

        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace dbl::ui
