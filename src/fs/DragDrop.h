#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <oleidl.h>

#include <atomic>
#include <functional>
#include <string>
#include <vector>

#include "core/Types.h"
#include "fs/FileOperations.h"

namespace dbl::fs {

class BoxDropTarget final : public IDropTarget {
public:
    using HoverCallback = std::function<void(bool isHovering, DWORD effect)>;
    using DroppedCallback = std::function<void(DWORD effect)>;
    using DropResultCallback = std::function<void(FileOpResult result)>;
    using BlurBlockCallback = std::function<void(bool active)>;

    BoxDropTarget(
        std::wstring destDir,
        HWND ownerHwnd,
        HoverCallback onHover,
        DroppedCallback onDropped);

    void SetDestDir(const std::wstring& destDir);
    void SetDropAction(DropAction action);
    void SetDropResultCallback(DropResultCallback onDropResult);
    void SetBlurBlockCallback(BlurBlockCallback onBlurBlock);
    bool IsSameDirBlocked() const { return sameDirBlocked_; }

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    IFACEMETHODIMP_(ULONG) AddRef() override;
    IFACEMETHODIMP_(ULONG) Release() override;

    // IDropTarget
    IFACEMETHODIMP DragEnter(
        IDataObject* pDataObj,
        DWORD grfKeyState,
        POINTL pt,
        DWORD* pdwEffect) override;
    IFACEMETHODIMP DragOver(
        DWORD grfKeyState,
        POINTL pt,
        DWORD* pdwEffect) override;
    IFACEMETHODIMP DragLeave() override;
    IFACEMETHODIMP Drop(
        IDataObject* pDataObj,
        DWORD grfKeyState,
        POINTL pt,
        DWORD* pdwEffect) override;

private:
    ~BoxDropTarget() = default;

    static std::vector<std::wstring> ExtractDropPaths(IDataObject* pDataObj);
    void NotifyHover(bool hovering, DWORD effect);

    std::atomic<ULONG> refCount_{1};
    std::wstring destDir_;
    DropAction dropAction_ = DropAction::WindowsDefault;
    HWND ownerHwnd_ = nullptr;
    HoverCallback onHover_;
    DroppedCallback onDropped_;
    DropResultCallback onDropResult_;
    BlurBlockCallback onBlurBlock_;
    std::vector<std::wstring> draggedPaths_;
    bool hasFiles_ = false;
    bool sameDirBlocked_ = false;
    bool lastHoverState_ = false;
    DWORD lastEffect_ = DROPEFFECT_NONE;
};

bool StartFileDrag(
    HWND owner,
    const std::vector<std::wstring>& paths,
    DWORD* outEffect = nullptr);

} // namespace dbl::fs
