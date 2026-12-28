#include "ui/FluentPopupMenu.h"

#include <d2d1.h>
#include <dwrite.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>

#include "ui/BoxWindow.h"
#include "win/Backdrop.h"
#include "win/DesktopLayer.h"

namespace dbl::ui {

namespace {

constexpr wchar_t kMenuClassName[] = L"DeskBoxLite_FluentMenuWndClass";
constexpr UINT_PTR kTimerSubmenuOpen = 9101;
constexpr UINT_PTR kTimerSubmenuClose = 9102;
constexpr int kMaxRtRecreateRetries = 3;
constexpr DWORD kSubmenuOpenDelayMs = 180;
constexpr DWORD kSubmenuOpenSafeDelayMs = 300;
constexpr DWORD kSubmenuCloseDelayMs = 220;
constexpr DWORD kSubmenuCloseSafeDelayMs = 360;
constexpr DWORD kSafeTriangleMaxMs = 600;
constexpr DWORD kPairedUpDrainTimeoutMs = 150;
constexpr float kScrollStepDip = 32.0f;

std::atomic<int> g_activeMenuSessions{0};

bool IsMouseClickMessage(UINT message) {
    switch (message) {
        case WM_LBUTTONDOWN:
        case WM_RBUTTONDOWN:
        case WM_MBUTTONDOWN:
        case WM_XBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDBLCLK:
        case WM_MBUTTONDBLCLK:
        case WM_XBUTTONDBLCLK:
        case WM_NCLBUTTONDOWN:
        case WM_NCRBUTTONDOWN:
        case WM_NCMBUTTONDOWN:
        case WM_NCXBUTTONDOWN:
        case WM_NCLBUTTONDBLCLK:
        case WM_NCRBUTTONDBLCLK:
        case WM_NCMBUTTONDBLCLK:
        case WM_NCXBUTTONDBLCLK:
            return true;
        default:
            return false;
    }
}

UINT PairedButtonUpMessage(UINT downMsg) {
    switch (downMsg) {
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:   return WM_LBUTTONUP;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:   return WM_RBUTTONUP;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK:   return WM_MBUTTONUP;
        case WM_XBUTTONDOWN:
        case WM_XBUTTONDBLCLK:   return WM_XBUTTONUP;
        case WM_NCLBUTTONDOWN:
        case WM_NCLBUTTONDBLCLK: return WM_NCLBUTTONUP;
        case WM_NCRBUTTONDOWN:
        case WM_NCRBUTTONDBLCLK: return WM_NCRBUTTONUP;
        case WM_NCMBUTTONDOWN:
        case WM_NCMBUTTONDBLCLK: return WM_NCMBUTTONUP;
        case WM_NCXBUTTONDOWN:
        case WM_NCXBUTTONDBLCLK: return WM_NCXBUTTONUP;
        default:                 return 0;
    }
}

int VirtualKeyForButtonMsg(UINT msg) {
    switch (msg) {
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_NCLBUTTONDOWN:
        case WM_NCLBUTTONDBLCLK: return VK_LBUTTON;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
        case WM_NCRBUTTONDOWN:
        case WM_NCRBUTTONDBLCLK: return VK_RBUTTON;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK:
        case WM_NCMBUTTONDOWN:
        case WM_NCMBUTTONDBLCLK: return VK_MBUTTON;
        default:                 return 0;
    }
}

void DrainPairedButtonUp(HWND targetHwnd, UINT downMsg) {
    const UINT upMsg = PairedButtonUpMessage(downMsg);
    if (upMsg == 0 || !targetHwnd) return;

    // Immediately strip any already-queued paired UP message.
    MSG m{};
    if (PeekMessageW(&m, targetHwnd, upMsg, upMsg, PM_REMOVE)) {
        return;
    }

    const int vk = VirtualKeyForButtonMsg(downMsg);
    if (vk == 0 || (GetAsyncKeyState(vk) & 0x8000) == 0) {
        return;
    }

    // Wait briefly (bounded) while the button is still held so quick clicks don't leak a stray UP.
    const ULONGLONG deadline = GetTickCount64() + kPairedUpDrainTimeoutMs;
    while (GetTickCount64() < deadline) {
        if (PeekMessageW(&m, targetHwnd, upMsg, upMsg, PM_REMOVE)) {
            return;
        }
        if ((GetAsyncKeyState(vk) & 0x8000) == 0) {
            // Button released; wait one tiny tick for the queued UP to arrive.
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 12, QS_MOUSEBUTTON);
            while (PeekMessageW(&m, targetHwnd, upMsg, upMsg, PM_REMOVE)) {}
            return;
        }
        const ULONGLONG now = GetTickCount64();
        const DWORD waitMs = (now < deadline) ? static_cast<DWORD>(std::min<ULONGLONG>(15, deadline - now)) : 0;
        if (waitMs > 0) {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, waitMs, QS_MOUSEBUTTON);
        }
    }
}

bool IsPointInTriangle(POINT p, POINT a, POINT b, POINT c) {
    auto sign = [](POINT p1, POINT p2, POINT p3) -> double {
        return static_cast<double>(p1.x - p3.x) * static_cast<double>(p2.y - p3.y) -
               static_cast<double>(p2.x - p3.x) * static_cast<double>(p1.y - p3.y);
    };
    const double d1 = sign(p, a, b);
    const double d2 = sign(p, b, c);
    const double d3 = sign(p, c, a);
    const bool hasNeg = (d1 < 0.0) || (d2 < 0.0) || (d3 < 0.0);
    const bool hasPos = (d1 > 0.0) || (d2 > 0.0) || (d3 > 0.0);
    return !(hasNeg && hasPos);
}

constexpr float kMenuPadX = 5.0f;
constexpr float kMenuPadY = 5.0f;
constexpr float kRowH = 32.0f;
constexpr float kSepH = 9.0f;
constexpr float kMinMenuW = 196.0f;
constexpr float kMaxMenuW = 360.0f;
constexpr float kIconColW = 30.0f;
constexpr float kRowPadRight = 12.0f;
constexpr float kChevronW = 20.0f;
constexpr float kShortcutGap = 24.0f;
constexpr float kRowCorner = 6.0f;
constexpr float kOuterCorner = 8.0f;
constexpr float kSubmenuOverlap = 4.0f;

template <typename T>
void SafeRel(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

D2D1_COLOR_F RgbColor(uint32_t rgb, float a) {
    return D2D1::ColorF(
        static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
        static_cast<float>(rgb & 0xFFu) / 255.0f,
        a);
}

D2D1_COLOR_F MakeAccentTint(uint32_t rgb, bool isDark, float alpha) {
    float r = static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f;
    float g = static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f;
    float b = static_cast<float>(rgb & 0xFFu) / 255.0f;
    if (isDark) {
        r = r + (1.0f - r) * 0.25f;
        g = g + (1.0f - g) * 0.25f;
        b = b + (1.0f - b) * 0.25f;
    }
    return D2D1::ColorF(r, g, b, alpha);
}

const wchar_t* ResolveIconFontFamily() {
    static const wchar_t* fam = dbl::win::IsWin11OrGreater()
        ? L"Segoe Fluent Icons"
        : L"Segoe MDL2 Assets";
    return fam;
}

float MeasureTextWidth(IDWriteFactory* dw, IDWriteTextFormat* fmt, const std::wstring& text) {
    if (!dw || !fmt || text.empty()) return 0.0f;
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dw->CreateTextLayout(
            text.c_str(),
            static_cast<UINT32>(text.size()),
            fmt,
            1000.0f,
            40.0f,
            &layout)) || !layout) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS m{};
    float w = 0.0f;
    if (SUCCEEDED(layout->GetMetrics(&m))) {
        w = m.widthIncludingTrailingWhitespace;
    }
    layout->Release();
    return w;
}

bool RegisterMenuClass(HINSTANCE hInst) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kMenuClassName;
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    return true;
}

struct MenuSession {
    bool active = true;
    bool altPressedDown = false;
    bool altChordUsed = false;
    UINT chosenCmd = 0;
    FluentMenuOptions options{};
    SharedD2D* d2d = nullptr;
    HINSTANCE hInst = nullptr;
    HWND ownerHwnd = nullptr;
    std::vector<struct MenuPopup*> popups;

    IDWriteTextFormat* fmtText = nullptr;
    IDWriteTextFormat* fmtBold = nullptr;
    IDWriteTextFormat* fmtHint = nullptr;
    IDWriteTextFormat* fmtIcon = nullptr;
    IDWriteTextFormat* fmtSmallIcon = nullptr;

    void DestroyAllPopups();
    MenuPopup* FindPopupByHwnd(HWND h) const;

    ~MenuSession() {
        DestroyAllPopups();
        SafeRel(fmtSmallIcon);
        SafeRel(fmtIcon);
        SafeRel(fmtHint);
        SafeRel(fmtBold);
        SafeRel(fmtText);
    }

    bool InitFormats() {
        if (!d2d || !d2d->dwriteFactory) return false;
        auto* dw = d2d->dwriteFactory;
        auto makeFmt = [&](const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight,
                           DWRITE_TEXT_ALIGNMENT hAlign, bool withEllipsis,
                           IDWriteTextFormat** out) -> bool {
            if (FAILED(dw->CreateTextFormat(
                    family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                    DWRITE_FONT_STRETCH_NORMAL, size, L"zh-CN", out)) || !*out) {
                return false;
            }
            (*out)->SetTextAlignment(hAlign);
            (*out)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            (*out)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            if (withEllipsis) {
                DWRITE_TRIMMING trimming{};
                trimming.granularity = DWRITE_TRIMMING_GRANULARITY_CHARACTER;
                IDWriteInlineObject* ellipsis = nullptr;
                if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(*out, &ellipsis)) && ellipsis) {
                    (*out)->SetTrimming(&trimming, ellipsis);
                    ellipsis->Release();
                }
            }
            return true;
        };

        const wchar_t* iconFont = ResolveIconFontFamily();
        bool ok = makeFmt(L"Microsoft YaHei UI", 12.5f, DWRITE_FONT_WEIGHT_NORMAL,
                          DWRITE_TEXT_ALIGNMENT_LEADING, true, &fmtText);
        ok = ok && makeFmt(L"Microsoft YaHei UI", 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                           DWRITE_TEXT_ALIGNMENT_LEADING, true, &fmtBold);
        ok = ok && makeFmt(L"Microsoft YaHei UI", 11.0f, DWRITE_FONT_WEIGHT_NORMAL,
                           DWRITE_TEXT_ALIGNMENT_TRAILING, false, &fmtHint);
        ok = ok && makeFmt(iconFont, 13.5f, DWRITE_FONT_WEIGHT_NORMAL,
                           DWRITE_TEXT_ALIGNMENT_CENTER, false, &fmtIcon);
        ok = ok && makeFmt(iconFont, 10.5f, DWRITE_FONT_WEIGHT_NORMAL,
                           DWRITE_TEXT_ALIGNMENT_CENTER, false, &fmtSmallIcon);
        return ok;
    }

    bool IsMenuHwnd(HWND h) const;
};

struct MenuPopup {
    MenuSession* session = nullptr;
    const std::vector<FluentMenuItem>* items = nullptr;
    int depth = 0;
    HWND hwnd = nullptr;
    UINT dpi = 96;
    float widthDip = kMinMenuW;
    float heightDip = 40.0f;
    float contentHeightDip = 40.0f;
    float scrollOffsetDip = 0.0f;
    float maxScrollDip = 0.0f;
    std::vector<D2D1_RECT_F> itemRects;
    std::vector<float> hintWidths;
    int hoverIndex = -1;
    int pendingSubIndex = -1;
    int openSubIndex = -1;
    bool trackingMouse = false;
    bool hasSubmenuAnchor = false;
    POINT submenuAnchorScreen{};
    ULONGLONG submenuAnchorTick = 0;
    int rtRecreateRetries = 0;

    ID2D1HwndRenderTarget* rt = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;

    ~MenuPopup() {
        Destroy();
    }

    int ToPx(float dip) const {
        return static_cast<int>(std::lround(dip * static_cast<float>(dpi) / 96.0f));
    }
    float ToDip(int px) const {
        return static_cast<float>(px) * 96.0f / static_cast<float>(dpi);
    }

    void DiscardRT() {
        SafeRel(brush);
        SafeRel(rt);
    }

    void Destroy() {
        DiscardRT();
        if (hwnd) {
            HWND h = hwnd;
            hwnd = nullptr;
            if (IsWindow(h)) {
                KillTimer(h, kTimerSubmenuOpen);
                KillTimer(h, kTimerSubmenuClose);
                SetWindowLongPtrW(h, GWLP_USERDATA, 0);
                SetWindowLongPtrW(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&DefWindowProcW));
                DestroyWindow(h);
            }
        }
    }

    void ComputeLayout() {
        itemRects.clear();
        hintWidths.clear();
        if (!items || items->empty()) return;

        auto* dw = session->d2d->dwriteFactory;
        float maxTextW = 0.0f;
        float maxHintW = 0.0f;
        bool anySubmenu = false;

        hintWidths.assign(items->size(), 0.0f);
        for (size_t i = 0; i < items->size(); ++i) {
            const auto& it = (*items)[i];
            if (it.separator) continue;
            auto* f = it.isDefault ? session->fmtBold : session->fmtText;
            maxTextW = std::max(maxTextW, MeasureTextWidth(dw, f, it.text));
            if (!it.submenu.empty()) {
                anySubmenu = true;
            } else if (!it.shortcut.empty()) {
                const float hw = MeasureTextWidth(dw, session->fmtHint, it.shortcut);
                hintWidths[i] = hw;
                maxHintW = std::max(maxHintW, hw);
            }
        }

        float rightExtra = kRowPadRight;
        if (maxHintW > 0.0f) {
            rightExtra += kShortcutGap + maxHintW;
        }
        if (anySubmenu) {
            rightExtra = std::max(rightExtra, kRowPadRight + kChevronW);
        }

        widthDip = std::clamp(kMenuPadX * 2.0f + kIconColW + 8.0f + maxTextW + rightExtra,
                              kMinMenuW, kMaxMenuW);

        float y = kMenuPadY;
        itemRects.reserve(items->size());
        for (const auto& it : *items) {
            float h = it.separator ? kSepH : kRowH;
            itemRects.push_back(D2D1::RectF(kMenuPadX, y, widthDip - kMenuPadX, y + h));
            y += h;
        }
        contentHeightDip = y + kMenuPadY;
        heightDip = contentHeightDip;
        scrollOffsetDip = 0.0f;
        maxScrollDip = 0.0f;
    }

    void ApplyMaxHeightDip(float maxH) {
        if (maxH > 0.0f && contentHeightDip > maxH) {
            heightDip = std::max(kMenuPadY * 2.0f + kRowH, maxH);
            maxScrollDip = std::max(0.0f, contentHeightDip - heightDip);
            scrollOffsetDip = std::clamp(scrollOffsetDip, 0.0f, maxScrollDip);
        } else {
            heightDip = contentHeightDip;
            maxScrollDip = 0.0f;
            scrollOffsetDip = 0.0f;
        }
    }

    void ScrollByDip(float deltaDip) {
        if (maxScrollDip <= 0.0f) return;
        const float next = std::clamp(scrollOffsetDip + deltaDip, 0.0f, maxScrollDip);
        if (std::abs(next - scrollOffsetDip) > 0.1f) {
            scrollOffsetDip = next;
            if (hwnd && IsWindow(hwnd)) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
    }

    void EnsureItemVisible(int index) {
        if (maxScrollDip <= 0.0f || index < 0 || index >= static_cast<int>(itemRects.size())) return;
        const auto& r = itemRects[static_cast<size_t>(index)];
        const float viewTop = scrollOffsetDip + kMenuPadY;
        const float viewBottom = scrollOffsetDip + heightDip - kMenuPadY;
        if (r.top < viewTop) {
            scrollOffsetDip = std::clamp(r.top - kMenuPadY, 0.0f, maxScrollDip);
        } else if (r.bottom > viewBottom) {
            scrollOffsetDip = std::clamp(r.bottom - heightDip + kMenuPadY, 0.0f, maxScrollDip);
        }
    }

    int HitTest(POINT clientPt) const {
        if (!items) return -1;
        float dx = ToDip(clientPt.x);
        float rawDy = ToDip(clientPt.y);
        if (rawDy < kMenuPadY || rawDy > heightDip - kMenuPadY) {
            return -1;
        }
        float dy = rawDy + scrollOffsetDip;
        for (size_t i = 0; i < itemRects.size(); ++i) {
            if ((*items)[i].separator) continue;
            const auto& r = itemRects[i];
            if (dx >= r.left && dx <= r.right && dy >= r.top && dy <= r.bottom) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    bool EnsureRT() {
        if (rt && brush) return true;
        if (!session || !session->d2d || !session->d2d->d2dFactory || !hwnd) return false;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        D2D1_SIZE_U sz = D2D1::SizeU(
            static_cast<UINT32>(std::max<LONG>(1, rc.right - rc.left)),
            static_cast<UINT32>(std::max<LONG>(1, rc.bottom - rc.top)));
        D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_DEFAULT,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(dpi),
            static_cast<float>(dpi));
        D2D1_HWND_RENDER_TARGET_PROPERTIES hwndProps = D2D1::HwndRenderTargetProperties(
            hwnd, sz, D2D1_PRESENT_OPTIONS_IMMEDIATELY);
        if (FAILED(session->d2d->d2dFactory->CreateHwndRenderTarget(props, hwndProps, &rt)) || !rt) {
            return false;
        }
        if (FAILED(rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush)) || !brush) {
            DiscardRT();
            return false;
        }
        return true;
    }

    void Render() {
        if (!EnsureRT() || !items) return;
        const bool isDark = session->options.isDark;
        const uint32_t accentRgb = session->options.accentRgb;
        const BackdropMaterial mat = session->options.material;

        const auto pal = dbl::win::ComputeMaterialPalette(mat, isDark, accentRgb, session->options.opacity);
        const bool useSolid = (mat == BackdropMaterial::Solid) || !dbl::win::IsWin11OrGreater();

        rt->BeginDraw();
        if (useSolid) {
            const D2D1_COLOR_F bg = isDark
                ? D2D1::ColorF(0.145f, 0.145f, 0.165f, 1.0f)
                : D2D1::ColorF(0.975f, 0.975f, 0.985f, 1.0f);
            rt->Clear(bg);
        } else {
            rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        }

        // DeskBox-style backdrop wash honoring options.opacity (clamped >= 0.72f for legibility)
        const float opT = std::clamp(static_cast<float>(session->options.opacity) / 255.0f, 0.0f, 1.0f);
        const float palDelta = std::max(0.0f, pal.surfaceBottom.a - pal.surfaceTop.a);
        const float topAlpha = useSolid
            ? 1.0f
            : std::clamp(std::max(pal.surfaceTop.a, 0.72f + opT * 0.22f), 0.72f, 0.96f);
        const float botAlpha = useSolid
            ? 1.0f
            : std::clamp(std::max(pal.surfaceBottom.a, topAlpha + palDelta), 0.72f, 0.98f);
        D2D1_GRADIENT_STOP stops[2]{
            { 0.0f, D2D1::ColorF(pal.surfaceTop.r, pal.surfaceTop.g, pal.surfaceTop.b, topAlpha) },
            { 1.0f, D2D1::ColorF(pal.surfaceBottom.r, pal.surfaceBottom.g, pal.surfaceBottom.b, botAlpha) },
        };
        ID2D1GradientStopCollection* gsc = nullptr;
        ID2D1LinearGradientBrush* grad = nullptr;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &gsc)) && gsc) {
            rt->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, heightDip)),
                gsc,
                &grad);
        }
        const D2D1_RECT_F full = D2D1::RectF(0.0f, 0.0f, widthDip, heightDip);
        if (grad) {
            rt->FillRectangle(full, grad);
            grad->Release();
        }
        if (gsc) {
            gsc->Release();
        }

        const D2D1_COLOR_F textColor = isDark
            ? D2D1::ColorF(0.96f, 0.96f, 0.98f, 0.96f)
            : D2D1::ColorF(0.10f, 0.10f, 0.12f, 0.96f);
        const D2D1_COLOR_F mutedColor = isDark
            ? D2D1::ColorF(0.76f, 0.76f, 0.82f, 0.72f)
            : D2D1::ColorF(0.32f, 0.32f, 0.38f, 0.74f);
        const D2D1_COLOR_F disabledColor = isDark
            ? D2D1::ColorF(0.65f, 0.65f, 0.70f, 0.40f)
            : D2D1::ColorF(0.45f, 0.45f, 0.50f, 0.45f);
        const D2D1_COLOR_F sepColor = isDark
            ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f)
            : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.09f);
        const D2D1_COLOR_F hoverBg = isDark
            ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.085f)
            : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.055f);
        const D2D1_COLOR_F dangerHoverBg = isDark
            ? D2D1::ColorF(0.88f, 0.24f, 0.28f, 0.22f)
            : D2D1::ColorF(0.82f, 0.18f, 0.22f, 0.12f);
        const D2D1_COLOR_F dangerText = isDark
            ? D2D1::ColorF(1.0f, 0.54f, 0.56f, 0.98f)
            : D2D1::ColorF(0.74f, 0.14f, 0.18f, 0.98f);
        const D2D1_COLOR_F accentFg = isDark
            ? MakeAccentTint(accentRgb, true, 0.98f)
            : RgbColor(accentRgb, 0.98f);

        const bool useScrollClip = (maxScrollDip > 0.0f);
        if (useScrollClip) {
            rt->PushAxisAlignedClip(
                D2D1::RectF(0.0f, kMenuPadY, widthDip, heightDip - kMenuPadY),
                D2D1_ANTIALIAS_MODE_ALIASED);
        }

        for (size_t i = 0; i < items->size(); ++i) {
            const auto& it = (*items)[i];
            const auto& rawR = itemRects[i];
            const D2D1_RECT_F r = D2D1::RectF(
                rawR.left, rawR.top - scrollOffsetDip,
                rawR.right, rawR.bottom - scrollOffsetDip);
            if (r.bottom < 0.0f || r.top > heightDip) {
                continue;
            }
            if (it.separator) {
                const float midY = std::floor((r.top + r.bottom) * 0.5f) + 0.5f;
                brush->SetColor(sepColor);
                rt->DrawLine(D2D1::Point2F(r.left + 8.0f, midY),
                             D2D1::Point2F(r.right - 8.0f, midY),
                             brush, 1.0f);
                continue;
            }

            const bool isHot = (static_cast<int>(i) == hoverIndex || static_cast<int>(i) == openSubIndex) && it.enabled;
            if (isHot) {
                brush->SetColor(it.destructive ? dangerHoverBg : hoverBg);
                rt->FillRoundedRectangle(D2D1::RoundedRect(r, kRowCorner, kRowCorner), brush);
            }

            const D2D1_COLOR_F itemFg = !it.enabled
                ? disabledColor
                : ((isHot && it.destructive) ? dangerText : textColor);

            // Left icon / checkmark / radio dot
            const D2D1_RECT_F iconRc = D2D1::RectF(r.left + 4.0f, r.top, r.left + 4.0f + kIconColW, r.bottom);
            if (it.checked) {
                if (it.radio) {
                    const float cx = (iconRc.left + iconRc.right) * 0.5f;
                    const float cy = (iconRc.top + iconRc.bottom) * 0.5f;
                    brush->SetColor(it.enabled ? accentFg : disabledColor);
                    rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), 3.2f, 3.2f), brush);
                } else {
                    brush->SetColor(it.enabled ? accentFg : disabledColor);
                    rt->DrawTextW(L"\uE73E", 1, session->fmtSmallIcon, iconRc, brush);
                }
            } else if (!it.glyph.empty()) {
                brush->SetColor(!it.enabled
                    ? disabledColor
                    : ((isHot && it.destructive) ? dangerText
                                                 : (isHot ? textColor : mutedColor)));
                rt->DrawTextW(it.glyph.c_str(), static_cast<UINT32>(it.glyph.size()),
                              session->fmtIcon, iconRc, brush);
            }

            // Label (reserve chevron or shortcut hint width + gap so long text ellipsizes cleanly)
            const float labelLeft = iconRc.right + 4.0f;
            float rightReserve = kRowPadRight;
            const bool hasSubmenu = !it.submenu.empty();
            const bool hasShortcut = !hasSubmenu && !it.shortcut.empty();
            const float hintW = (hasShortcut && i < hintWidths.size()) ? hintWidths[i] : 0.0f;
            if (hasSubmenu) {
                rightReserve += kChevronW;
            } else if (hasShortcut) {
                rightReserve += hintW + kShortcutGap;
            }
            const float labelRight = std::max(labelLeft, r.right - rightReserve);
            const D2D1_RECT_F labelRc = D2D1::RectF(labelLeft, r.top, labelRight, r.bottom);
            brush->SetColor(itemFg);
            rt->DrawTextW(it.text.c_str(), static_cast<UINT32>(it.text.size()),
                          it.isDefault ? session->fmtBold : session->fmtText,
                          labelRc, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);

            // Right shortcut hint or submenu chevron
            if (hasSubmenu) {
                const D2D1_RECT_F chevRc = D2D1::RectF(r.right - 22.0f, r.top, r.right - 4.0f, r.bottom);
                brush->SetColor(it.enabled ? mutedColor : disabledColor);
                rt->DrawTextW(L"\uE76C", 1, session->fmtSmallIcon, chevRc, brush);
            } else if (hasShortcut) {
                const float hintRight = r.right - kRowPadRight;
                const float hintLeft = std::max(labelRight + kShortcutGap * 0.5f, hintRight - hintW - 4.0f);
                if (hintRight > hintLeft) {
                    const D2D1_RECT_F hintRc = D2D1::RectF(hintLeft, r.top, hintRight, r.bottom);
                    brush->SetColor(it.enabled ? mutedColor : disabledColor);
                    rt->DrawTextW(it.shortcut.c_str(), static_cast<UINT32>(it.shortcut.size()),
                                  session->fmtHint, hintRc, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
        }

        if (useScrollClip) {
            rt->PopAxisAlignedClip();
            // Subtle overflow scroll indicator chevrons at top/bottom edge.
            if (scrollOffsetDip > 0.5f) {
                const D2D1_RECT_F topInd = D2D1::RectF(0.0f, 1.0f, widthDip, kMenuPadY + 6.0f);
                brush->SetColor(mutedColor);
                rt->DrawTextW(L"\uE70E", 1, session->fmtSmallIcon, topInd, brush);
            }
            if (scrollOffsetDip < maxScrollDip - 0.5f) {
                const D2D1_RECT_F botInd = D2D1::RectF(0.0f, heightDip - kMenuPadY - 6.0f, widthDip, heightDip - 1.0f);
                brush->SetColor(mutedColor);
                rt->DrawTextW(L"\uE70D", 1, session->fmtSmallIcon, botInd, brush);
            }
        }

        // Single crisp outer hairline border + top specular highlight
        const D2D1_RECT_F borderRc = D2D1::RectF(0.5f, 0.5f, widthDip - 0.5f, heightDip - 0.5f);
        brush->SetColor(pal.border);
        rt->DrawRoundedRectangle(D2D1::RoundedRect(borderRc, kOuterCorner, kOuterCorner), brush, 1.0f);
        if (isDark && !useSolid) {
            brush->SetColor(pal.topHighlight);
            rt->DrawLine(D2D1::Point2F(kOuterCorner, 1.25f),
                         D2D1::Point2F(widthDip - kOuterCorner, 1.25f),
                         brush, 1.0f);
        }

        HRESULT hr = rt->EndDraw();
        if (hr == static_cast<HRESULT>(D2DERR_RECREATE_TARGET)) {
            DiscardRT();
            if (hwnd && IsWindow(hwnd) && rtRecreateRetries < kMaxRtRecreateRetries) {
                ++rtRecreateRetries;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        } else if (SUCCEEDED(hr)) {
            rtRecreateRetries = 0;
        }
    }

    void CloseChildSubmenus();
    void OpenSubmenuAt(int index);
    void MoveHover(int delta);
    void MoveToEdge(bool first);
    void ActivateIndex(int index);
    void SetHover(int index);
    bool IsCursorMovingTowardSubmenu(POINT curScreenPt) const;
};

void MenuSession::DestroyAllPopups() {
    while (!popups.empty()) {
        MenuPopup* p = popups.back();
        popups.pop_back();
        delete p;
    }
}

MenuPopup* MenuSession::FindPopupByHwnd(HWND h) const {
    if (!h) return nullptr;
    for (auto* p : popups) {
        if (p && p->hwnd == h) return p;
    }
    return nullptr;
}

bool MenuSession::IsMenuHwnd(HWND h) const {
    return FindPopupByHwnd(h) != nullptr;
}

MenuPopup* CreateMenuPopup(
    MenuSession* session,
    const std::vector<FluentMenuItem>* items,
    int depth,
    POINT anchorPt,
    bool alignBottom,
    const RECT* parentItemScreenRect);

void MenuPopup::CloseChildSubmenus() {
    if (!session) return;
    while (static_cast<int>(session->popups.size()) > depth + 1) {
        MenuPopup* child = session->popups.back();
        session->popups.pop_back();
        delete child;
    }
    openSubIndex = -1;
    pendingSubIndex = -1;
    hasSubmenuAnchor = false;
    if (hwnd) {
        KillTimer(hwnd, kTimerSubmenuOpen);
        KillTimer(hwnd, kTimerSubmenuClose);
        // Clear stale hover highlight if cursor is no longer inside this popup window.
        POINT cur{};
        RECT wrc{};
        if (!trackingMouse || (GetCursorPos(&cur) && GetWindowRect(hwnd, &wrc) && !PtInRect(&wrc, cur))) {
            hoverIndex = -1;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

void MenuPopup::OpenSubmenuAt(int index) {
    if (!session || !items || index < 0 || index >= static_cast<int>(items->size())) return;
    const auto& it = (*items)[index];
    if (it.submenu.empty() || !it.enabled) return;
    if (openSubIndex == index) return;

    CloseChildSubmenus();

    RECT itemWinRc{};
    GetWindowRect(hwnd, &itemWinRc);
    const auto& r = itemRects[static_cast<size_t>(index)];
    RECT parentItemScreen{
        itemWinRc.left + ToPx(r.left),
        itemWinRc.top + ToPx(r.top - scrollOffsetDip),
        itemWinRc.left + ToPx(r.right),
        itemWinRc.top + ToPx(r.bottom - scrollOffsetDip)
    };
    POINT pt{ parentItemScreen.right - ToPx(kSubmenuOverlap), parentItemScreen.top - ToPx(kMenuPadY) };

    MenuPopup* sub = CreateMenuPopup(session, &it.submenu, depth + 1, pt, false, &parentItemScreen);
    if (sub) {
        session->popups.push_back(sub);
        openSubIndex = index;
        if (GetCursorPos(&submenuAnchorScreen)) {
            hasSubmenuAnchor = true;
            submenuAnchorTick = GetTickCount64();
        }
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

bool MenuPopup::IsCursorMovingTowardSubmenu(POINT curScreenPt) const {
    if (!session || openSubIndex < 0 || !hasSubmenuAnchor || !hwnd) return false;
    if (static_cast<int>(session->popups.size()) <= depth + 1) return false;
    if ((GetTickCount64() - submenuAnchorTick) > kSafeTriangleMaxMs) return false;

    MenuPopup* child = session->popups[static_cast<size_t>(depth + 1)];
    if (!child || !child->hwnd || !IsWindow(child->hwnd)) return false;

    RECT parentRc{};
    RECT childRc{};
    if (!GetWindowRect(hwnd, &parentRc) || !GetWindowRect(child->hwnd, &childRc)) return false;

    const int pad = ToPx(12.0f);
    POINT topCorner{};
    POINT botCorner{};
    if (childRc.left >= parentRc.left) {
        topCorner = POINT{ childRc.left, childRc.top - pad };
        botCorner = POINT{ childRc.left, childRc.bottom + pad };
    } else {
        topCorner = POINT{ childRc.right, childRc.top - pad };
        botCorner = POINT{ childRc.right, childRc.bottom + pad };
    }
    return IsPointInTriangle(curScreenPt, submenuAnchorScreen, topCorner, botCorner);
}

void MenuPopup::MoveHover(int delta) {
    if (!items || items->empty()) return;
    const int n = static_cast<int>(items->size());
    int idx = hoverIndex;
    for (int step = 0; step < n; ++step) {
        if (idx < 0) {
            idx = (delta >= 0) ? 0 : (n - 1);
        } else {
            idx = (idx + delta + n) % n;
        }
        if (!(*items)[static_cast<size_t>(idx)].separator && (*items)[static_cast<size_t>(idx)].enabled) {
            SetHover(idx);
            EnsureItemVisible(idx);
            break;
        }
    }
}

void MenuPopup::MoveToEdge(bool first) {
    if (!items || items->empty()) return;
    const int n = static_cast<int>(items->size());
    if (first) {
        for (int i = 0; i < n; ++i) {
            if (!(*items)[static_cast<size_t>(i)].separator && (*items)[static_cast<size_t>(i)].enabled) {
                SetHover(i);
                EnsureItemVisible(i);
                return;
            }
        }
    } else {
        for (int i = n - 1; i >= 0; --i) {
            if (!(*items)[static_cast<size_t>(i)].separator && (*items)[static_cast<size_t>(i)].enabled) {
                SetHover(i);
                EnsureItemVisible(i);
                return;
            }
        }
    }
}

void MenuPopup::ActivateIndex(int index) {
    if (!session || !items || index < 0 || index >= static_cast<int>(items->size())) return;
    const auto& it = (*items)[index];
    if (it.separator || !it.enabled) return;
    if (!it.submenu.empty()) {
        OpenSubmenuAt(index);
        if (static_cast<int>(session->popups.size()) > depth + 1) {
            MenuPopup* sub = session->popups.back();
            sub->MoveHover(1);
        }
        return;
    }
    if (it.id != 0) {
        session->chosenCmd = it.id;
        session->active = false;
    }
}

void MenuPopup::SetHover(int index) {
    POINT curScreen{};
    const bool hasCur = (GetCursorPos(&curScreen) != FALSE);
    const bool inSafeTri = (openSubIndex >= 0 && hasCur && IsCursorMovingTowardSubmenu(curScreen));

    if (hoverIndex == index) {
        if (index == openSubIndex && hasCur) {
            submenuAnchorScreen = curScreen;
            hasSubmenuAnchor = true;
            submenuAnchorTick = GetTickCount64();
        }
        return;
    }

    hoverIndex = index;
    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);

    if (!session || !items) return;
    if (index == openSubIndex) {
        KillTimer(hwnd, kTimerSubmenuOpen);
        KillTimer(hwnd, kTimerSubmenuClose);
        pendingSubIndex = -1;
        if (hasCur) {
            submenuAnchorScreen = curScreen;
            hasSubmenuAnchor = true;
            submenuAnchorTick = GetTickCount64();
        }
        return;
    }

    if (index >= 0 && index < static_cast<int>(items->size()) &&
        !(*items)[static_cast<size_t>(index)].submenu.empty() && (*items)[static_cast<size_t>(index)].enabled) {
        pendingSubIndex = index;
        KillTimer(hwnd, kTimerSubmenuClose);
        SetTimer(hwnd, kTimerSubmenuOpen, inSafeTri ? kSubmenuOpenSafeDelayMs : kSubmenuOpenDelayMs, nullptr);
    } else if (openSubIndex >= 0) {
        KillTimer(hwnd, kTimerSubmenuOpen);
        pendingSubIndex = -1;
        SetTimer(hwnd, kTimerSubmenuClose, inSafeTri ? kSubmenuCloseSafeDelayMs : kSubmenuCloseDelayMs, nullptr);
    } else {
        KillTimer(hwnd, kTimerSubmenuOpen);
        KillTimer(hwnd, kTimerSubmenuClose);
        pendingSubIndex = -1;
    }
}

LRESULT CALLBACK MenuWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<MenuPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self || !self->session) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            BeginPaint(hwnd, &ps);
            self->Render();
            EndPaint(hwnd, &ps);
            return 0;
        }

        case WM_MOUSEMOVE: {
            if (!self->trackingMouse) {
                TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
                TrackMouseEvent(&tme);
                self->trackingMouse = true;
            }
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            self->SetHover(self->HitTest(pt));
            return 0;
        }

        case WM_MOUSELEAVE:
            self->trackingMouse = false;
            if (self->openSubIndex < 0) {
                self->hoverIndex = -1;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;

        case WM_LBUTTONUP: {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            int idx = self->HitTest(pt);
            self->ActivateIndex(idx);
            return 0;
        }

        case WM_RBUTTONUP:
            // Never activate menu items on right-button release (avoids accidental destructive actions).
            return 0;

        case WM_MOUSEWHEEL: {
            const short delta = GET_WHEEL_DELTA_WPARAM(wp);
            if (self->maxScrollDip > 0.0f && delta != 0) {
                const float notches = static_cast<float>(delta) / static_cast<float>(WHEEL_DELTA);
                self->ScrollByDip(-notches * kScrollStepDip * 2.0f);
                POINT cur{};
                if (GetCursorPos(&cur) && ScreenToClient(hwnd, &cur)) {
                    self->SetHover(self->HitTest(cur));
                }
            }
            return 0;
        }

        case WM_TIMER:
            if (wp == kTimerSubmenuOpen) {
                KillTimer(hwnd, kTimerSubmenuOpen);
                if (self->pendingSubIndex >= 0 && self->hoverIndex == self->pendingSubIndex) {
                    self->OpenSubmenuAt(self->pendingSubIndex);
                }
                return 0;
            }
            if (wp == kTimerSubmenuClose) {
                KillTimer(hwnd, kTimerSubmenuClose);
                if (self->openSubIndex >= 0 && self->hoverIndex != self->openSubIndex) {
                    // Keep submenu open if cursor moved into a child submenu window or is crossing the safe triangle.
                    POINT cur{};
                    GetCursorPos(&cur);
                    HWND hit = WindowFromPoint(cur);
                    if (hit && hit != hwnd && self->session->IsMenuHwnd(hit)) {
                        return 0;
                    }
                    if (self->IsCursorMovingTowardSubmenu(cur)) {
                        SetTimer(hwnd, kTimerSubmenuClose, 120, nullptr);
                        return 0;
                    }
                    self->CloseChildSubmenus();
                }
                return 0;
            }
            break;

        case WM_SYSKEYDOWN:
            if (wp == VK_F10) {
                self->session->active = false;
                return 0;
            }
            if (wp == VK_MENU) {
                self->session->altPressedDown = true;
                self->session->altChordUsed = false;
                return 0;
            }
            break;

        case WM_SYSKEYUP:
            if (wp == VK_MENU) {
                const bool closeOnTap = self->session->altPressedDown && !self->session->altChordUsed;
                self->session->altPressedDown = false;
                self->session->altChordUsed = false;
                if (closeOnTap) {
                    self->session->active = false;
                    return 0;
                }
            }
            break;

        case WM_KEYDOWN: {
            MenuPopup* leaf = self->session->popups.empty() ? self : self->session->popups.back();
            if (wp == VK_F10) {
                self->session->active = false;
                return 0;
            }
            if (wp == VK_ESCAPE) {
                if (leaf->depth > 0 && self->session->popups.size() >= 2) {
                    MenuPopup* parent = self->session->popups[self->session->popups.size() - 2];
                    parent->CloseChildSubmenus();
                    if (parent->hwnd && IsWindow(parent->hwnd)) {
                        SetForegroundWindow(parent->hwnd);
                        SetFocus(parent->hwnd);
                    }
                } else {
                    self->session->active = false;
                }
                return 0;
            }
            if (wp == VK_HOME) {
                leaf->MoveToEdge(true);
                return 0;
            }
            if (wp == VK_END) {
                leaf->MoveToEdge(false);
                return 0;
            }
            if (wp == VK_DOWN) {
                leaf->MoveHover(1);
                return 0;
            }
            if (wp == VK_UP) {
                leaf->MoveHover(-1);
                return 0;
            }
            if (wp == VK_RIGHT) {
                if (leaf->hoverIndex >= 0 && leaf->items &&
                    leaf->hoverIndex < static_cast<int>(leaf->items->size()) &&
                    !(*leaf->items)[leaf->hoverIndex].submenu.empty()) {
                    leaf->ActivateIndex(leaf->hoverIndex);
                }
                return 0;
            }
            if (wp == VK_LEFT) {
                if (leaf->depth > 0 && self->session->popups.size() >= 2) {
                    MenuPopup* parent = self->session->popups[self->session->popups.size() - 2];
                    parent->CloseChildSubmenus();
                    if (parent->hwnd && IsWindow(parent->hwnd)) {
                        SetForegroundWindow(parent->hwnd);
                        SetFocus(parent->hwnd);
                    }
                }
                return 0;
            }
            if (wp == VK_RETURN || wp == VK_SPACE) {
                if (leaf->hoverIndex >= 0) {
                    leaf->ActivateIndex(leaf->hoverIndex);
                }
                return 0;
            }
            break;
        }

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) {
                HWND next = reinterpret_cast<HWND>(lp);
                if (!self->session->IsMenuHwnd(next)) {
                    self->session->active = false;
                }
            }
            return 0;

        case WM_NCDESTROY:
            self->DiscardRT();
            self->hwnd = nullptr;
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (self->session) {
                self->session->active = false;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);

        default:
            break;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

MenuPopup* CreateMenuPopup(
    MenuSession* session,
    const std::vector<FluentMenuItem>* items,
    int depth,
    POINT anchorPt,
    bool alignBottom,
    const RECT* parentItemScreenRect) {
    if (!session || !items || items->empty()) return nullptr;

    auto popup = std::make_unique<MenuPopup>();
    popup->session = session;
    popup->items = items;
    popup->depth = depth;

    HMONITOR hMon = MonitorFromPoint(anchorPt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMon, &mi)) {
        mi.rcWork = RECT{ 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    }

    UINT dpiX = 96;
    UINT dpiY = 96;
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static auto getDpiForMon = []() -> GetDpiForMonitorFn {
        HMODULE shcore = LoadLibraryW(L"shcore.dll");
        return shcore ? reinterpret_cast<GetDpiForMonitorFn>(
            reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor"))) : nullptr;
    }();
    if (getDpiForMon && SUCCEEDED(getDpiForMon(hMon, 0, &dpiX, &dpiY)) && dpiX > 0) {
        popup->dpi = dpiX;
    } else if (session->ownerHwnd) {
        UINT wDpi = GetDpiForWindow(session->ownerHwnd);
        if (wDpi > 0) popup->dpi = wDpi;
    }

    popup->ComputeLayout();
    const int edgePad = popup->ToPx(6.0f);
    const int maxWorkHPx = std::max<int>(popup->ToPx(kRowH + kMenuPadY * 2.0f),
                                         (mi.rcWork.bottom - mi.rcWork.top) - edgePad * 2);
    popup->ApplyMaxHeightDip(popup->ToDip(maxWorkHPx));
    const int wPx = popup->ToPx(popup->widthDip);
    const int hPx = popup->ToPx(popup->heightDip);

    int x = anchorPt.x;
    int y = alignBottom ? (anchorPt.y - hPx) : anchorPt.y;

    if (parentItemScreenRect) {
        if (x + wPx > mi.rcWork.right - edgePad) {
            x = parentItemScreenRect->left - wPx + popup->ToPx(kSubmenuOverlap);
        }
    } else {
        if (x + wPx > mi.rcWork.right - edgePad) {
            x = std::max<int>(mi.rcWork.left + edgePad, anchorPt.x - wPx);
        }
    }
    if (y + hPx > mi.rcWork.bottom - edgePad) {
        y = std::max<int>(mi.rcWork.top + edgePad,
                          parentItemScreenRect ? (mi.rcWork.bottom - hPx - edgePad) : (anchorPt.y - hPx));
    }
    x = std::clamp<int>(x, mi.rcWork.left + edgePad, std::max<int>(mi.rcWork.left + edgePad, mi.rcWork.right - wPx - edgePad));
    y = std::clamp<int>(y, mi.rcWork.top + edgePad, std::max<int>(mi.rcWork.top + edgePad, mi.rcWork.bottom - hPx - edgePad));

    HWND hwnd = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kMenuClassName,
        L"",
        WS_POPUP | WS_CLIPCHILDREN,
        x, y, wPx, hPx,
        (depth == 0) ? session->ownerHwnd : session->popups[0]->hwnd,
        nullptr,
        session->hInst,
        nullptr);
    if (!hwnd) return nullptr;

    popup->hwnd = hwnd;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(popup.get()));
    SetWindowLongPtrW(hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&MenuWndProc));

    dbl::win::SetWindowCloaked(hwnd, true);
    dbl::win::SetTransitionsDisabled(hwnd, true);
    dbl::win::ApplyWindowBackdrop(
        hwnd, session->options.material, CornerStyle::Round, session->options.isDark, false,
        session->options.opacity, true, session->options.accentRgb);
    dbl::win::ApplyWindowTheme(hwnd, session->options.isDark);

    ShowWindow(hwnd, (depth == 0) ? SW_SHOW : SW_SHOWNOACTIVATE);
    popup->Render();
    dbl::win::SetWindowCloaked(hwnd, false);
    if (depth == 0) {
        SetForegroundWindow(hwnd);
        SetFocus(hwnd);
    }

    return popup.release();
}

} // namespace

UINT ShowFluentPopupMenu(
    HWND ownerHwnd,
    SharedD2D* d2d,
    const std::vector<FluentMenuItem>& items,
    POINT screenPt,
    const FluentMenuOptions& options) {
    if (!d2d || items.empty()) return 0;

    HINSTANCE hInst = GetModuleHandleW(nullptr);
    if (!RegisterMenuClass(hInst)) return 0;

    struct SessionGuard {
        SessionGuard() { ++g_activeMenuSessions; }
        ~SessionGuard() { --g_activeMenuSessions; }
    } sessionGuard;

    MenuSession session{};
    session.options = options;
    session.d2d = d2d;
    session.hInst = hInst;
    session.ownerHwnd = ownerHwnd;
    if (!session.InitFormats()) return 0;

    MenuPopup* root = CreateMenuPopup(&session, &items, 0, screenPt, options.alignBottom, nullptr);
    if (!root) return 0;
    session.popups.push_back(root);

    MSG msg{};
    while (session.active) {
        BOOL gm = GetMessageW(&msg, nullptr, 0, 0);
        if (gm <= 0) {
            session.active = false;
            session.DestroyAllPopups();
            if (gm == 0) PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        // Handle F10 / SC_KEYMENU immediately; allow Alt+Tab and other Alt chords to pass through cleanly.
        if ((msg.message == WM_KEYDOWN && msg.wParam == VK_F10) ||
            (msg.message == WM_SYSCOMMAND && (msg.wParam & 0xFFF0u) == static_cast<WPARAM>(SC_KEYMENU))) {
            session.active = false;
            session.DestroyAllPopups();
            break;
        }
        if (msg.message == WM_SYSKEYDOWN) {
            if (msg.wParam == VK_F10) {
                session.active = false;
                session.DestroyAllPopups();
                break;
            }
            if (msg.wParam == VK_MENU) {
                if ((msg.lParam & (1 << 30)) == 0) {
                    session.altPressedDown = true;
                    session.altChordUsed = false;
                }
                continue;
            }
            // Alt chord (e.g. Alt+Tab, Alt+F4): dismiss menu and forward message to system.
            if (session.altPressedDown || (msg.lParam & (1 << 29)) != 0) {
                session.altChordUsed = true;
                session.active = false;
                session.DestroyAllPopups();
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                break;
            }
        }
        if (msg.message == WM_SYSKEYUP && msg.wParam == VK_MENU) {
            const bool closeOnTap = session.altPressedDown && !session.altChordUsed;
            session.altPressedDown = false;
            session.altChordUsed = false;
            if (closeOnTap) {
                session.active = false;
                session.DestroyAllPopups();
                break;
            }
            continue;
        }
        // Forward wheel events to the menu popup under the cursor; swallow wheel outside menu windows.
        if (msg.message == WM_MOUSEWHEEL || msg.message == WM_MOUSEHWHEEL) {
            POINT pt{ GET_X_LPARAM(msg.lParam), GET_Y_LPARAM(msg.lParam) };
            HWND hit = WindowFromPoint(pt);
            if (MenuPopup* target = session.FindPopupByHwnd(hit)) {
                SendMessageW(target->hwnd, msg.message, msg.wParam, msg.lParam);
            }
            continue;
        }
        // Forward navigation/activation/escape keys to the root popup even if focus sits on a child/owner.
        if (msg.message == WM_KEYDOWN &&
            (msg.wParam == VK_UP || msg.wParam == VK_DOWN ||
             msg.wParam == VK_LEFT || msg.wParam == VK_RIGHT ||
             msg.wParam == VK_HOME || msg.wParam == VK_END ||
             msg.wParam == VK_RETURN || msg.wParam == VK_SPACE ||
             msg.wParam == VK_ESCAPE)) {
            if (!session.popups.empty() && session.popups.front()->hwnd &&
                IsWindow(session.popups.front()->hwnd)) {
                SendMessageW(session.popups.front()->hwnd, WM_KEYDOWN, msg.wParam, msg.lParam);
            }
            continue;
        }
        // Dismiss and destroy all popups before returning, swallowing the outside click AND
        // its paired BUTTONUP so clicking a header button/tray/other window never causes half-clicks.
        if (IsMouseClickMessage(msg.message) && !session.IsMenuHwnd(msg.hwnd)) {
            const HWND clickedHwnd = msg.hwnd;
            const UINT clickedMsg = msg.message;
            session.active = false;
            session.DestroyAllPopups();
            DrainPairedButtonUp(clickedHwnd, clickedMsg);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    session.DestroyAllPopups();

    if (ownerHwnd && IsWindow(ownerHwnd)) {
        PostMessageW(ownerHwnd, WM_NULL, 0, 0);
    }
    return session.chosenCmd;
}

void CleanupFluentPopupMenuResources() {
    if (g_activeMenuSessions.load() != 0) return;
    if (HINSTANCE hInst = GetModuleHandleW(nullptr)) {
        UnregisterClassW(kMenuClassName, hInst);
    }
}

} // namespace dbl::ui
