#include "fs/DragDrop.h"

#include <ole2.h>
#include <shellapi.h>
#include <shlobj.h>

#include "fs/FileOperations.h"

namespace dbl::fs {
namespace {

struct PidlHolder {
    PIDLIST_ABSOLUTE pidl = nullptr;
    explicit PidlHolder(PIDLIST_ABSOLUTE p = nullptr) : pidl(p) {}
    ~PidlHolder() {
        if (pidl) {
            CoTaskMemFree(pidl);
        }
    }
    PidlHolder(const PidlHolder&) = delete;
    PidlHolder& operator=(const PidlHolder&) = delete;
    PidlHolder(PidlHolder&& o) noexcept : pidl(o.pidl) { o.pidl = nullptr; }
};

class DropSource final : public IDropSource {
public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) {
            return E_POINTER;
        }
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDropSource)) {
            *ppv = static_cast<IDropSource*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override {
        return ++refCount_;
    }

    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG count = --refCount_;
        if (count == 0) {
            delete this;
        }
        return count;
    }

    IFACEMETHODIMP QueryContinueDrag(BOOL fEscapePressed, DWORD grfKeyState) override {
        if (fEscapePressed) {
            return DRAGDROP_S_CANCEL;
        }
        if ((grfKeyState & MK_LBUTTON) == 0 && (grfKeyState & MK_RBUTTON) == 0) {
            return DRAGDROP_S_DROP;
        }
        return S_OK;
    }

    IFACEMETHODIMP GiveFeedback(DWORD dwEffect) override {
        (void)dwEffect;
        return DRAGDROP_S_USEDEFAULTCURSORS;
    }

private:
    ~DropSource() = default;
    std::atomic<ULONG> refCount_{1};
};

// Minimal fallback IDataObject for dragging files that do not share one parent folder.
class HdropDataObject final : public IDataObject {
public:
    explicit HdropDataObject(const std::vector<std::wstring>& paths) {
        std::wstring buf;
        for (const auto& p : paths) {
            buf.append(p);
            buf.push_back(L'\0');
        }
        buf.push_back(L'\0');

        SIZE_T bytes = sizeof(DROPFILES) + buf.size() * sizeof(wchar_t);
        hDrop_ = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, bytes);
        if (hDrop_) {
            void* mem = GlobalLock(hDrop_);
            if (mem) {
                auto* df = static_cast<DROPFILES*>(mem);
                df->pFiles = sizeof(DROPFILES);
                df->fWide = TRUE;
                memcpy(static_cast<BYTE*>(mem) + sizeof(DROPFILES), buf.data(), buf.size() * sizeof(wchar_t));
                GlobalUnlock(hDrop_);
            }
        }
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) {
            return E_POINTER;
        }
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDataObject)) {
            *ppv = static_cast<IDataObject*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return ++refCount_; }

    IFACEMETHODIMP_(ULONG) Release() override {
        ULONG count = --refCount_;
        if (count == 0) {
            delete this;
        }
        return count;
    }

    IFACEMETHODIMP GetData(FORMATETC* pfe, STGMEDIUM* pmed) override {
        if (!pfe || !pmed) {
            return E_INVALIDARG;
        }
        pmed->tymed = TYMED_NULL;
        pmed->hGlobal = nullptr;
        pmed->pUnkForRelease = nullptr;

        if (FAILED(QueryGetData(pfe)) || !hDrop_) {
            return DV_E_FORMATETC;
        }

        SIZE_T sz = GlobalSize(hDrop_);
        HGLOBAL copy = GlobalAlloc(GMEM_MOVEABLE, sz);
        if (!copy) {
            return E_OUTOFMEMORY;
        }
        void* dst = GlobalLock(copy);
        const void* src = GlobalLock(hDrop_);
        if (!dst || !src) {
            if (dst) GlobalUnlock(copy);
            if (src) GlobalUnlock(hDrop_);
            GlobalFree(copy);
            return E_OUTOFMEMORY;
        }
        memcpy(dst, src, sz);
        GlobalUnlock(hDrop_);
        GlobalUnlock(copy);

        pmed->tymed = TYMED_HGLOBAL;
        pmed->hGlobal = copy;
        pmed->pUnkForRelease = nullptr;
        return S_OK;
    }

    IFACEMETHODIMP GetDataHere(FORMATETC*, STGMEDIUM*) override { return E_NOTIMPL; }

    IFACEMETHODIMP QueryGetData(FORMATETC* pfe) override {
        if (!pfe) {
            return E_INVALIDARG;
        }
        if (pfe->cfFormat == CF_HDROP &&
            (pfe->tymed & TYMED_HGLOBAL) != 0 &&
            pfe->dwAspect == DVASPECT_CONTENT) {
            return S_OK;
        }
        return DV_E_FORMATETC;
    }

    IFACEMETHODIMP GetCanonicalFormatEtc(FORMATETC*, FORMATETC* pfeOut) override {
        if (pfeOut) {
            pfeOut->ptd = nullptr;
        }
        return DATA_S_SAMEFORMATETC;
    }

    IFACEMETHODIMP SetData(FORMATETC*, STGMEDIUM*, BOOL) override { return E_NOTIMPL; }
    IFACEMETHODIMP EnumFormatEtc(DWORD, IEnumFORMATETC**) override { return E_NOTIMPL; }
    IFACEMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP DUnadvise(DWORD) override { return OLE_E_ADVISENOTSUPPORTED; }
    IFACEMETHODIMP EnumDAdvise(IEnumSTATDATA**) override { return OLE_E_ADVISENOTSUPPORTED; }

private:
    ~HdropDataObject() {
        if (hDrop_) {
            GlobalFree(hDrop_);
        }
    }

    std::atomic<ULONG> refCount_{1};
    HGLOBAL hDrop_ = nullptr;
};

IDataObject* CreateShellDataObject(HWND owner, const std::vector<std::wstring>& paths) {
    if (paths.empty()) {
        return nullptr;
    }

    std::vector<std::wstring> normPaths;
    normPaths.reserve(paths.size());
    for (const auto& p : paths) {
        std::wstring n = NormalizePath(p);
        if (!n.empty()) {
            normPaths.push_back(std::move(n));
        }
    }
    if (normPaths.empty()) {
        return nullptr;
    }

    // Check if all share the same parent folder so we can use the native Shell IDataObject.
    std::wstring firstParent = GetParentDirectory(normPaths[0]);
    bool sameParent = true;
    for (size_t i = 1; i < normPaths.size(); ++i) {
        if (!ArePathsEqual(GetParentDirectory(normPaths[i]), firstParent)) {
            sameParent = false;
            break;
        }
    }

    if (sameParent) {
        std::vector<PidlHolder> pidls;
        pidls.reserve(normPaths.size());
        for (const auto& p : normPaths) {
            PIDLIST_ABSOLUTE pidl = nullptr;
            if (SUCCEEDED(SHParseDisplayName(p.c_str(), nullptr, &pidl, 0, nullptr)) && pidl) {
                pidls.emplace_back(pidl);
            }
        }
        if (!pidls.empty()) {
            IShellFolder* parentFolder = nullptr;
            PCUITEMID_CHILD firstChild = nullptr;
            if (SUCCEEDED(SHBindToParent(
                    pidls[0].pidl,
                    IID_IShellFolder,
                    reinterpret_cast<void**>(&parentFolder),
                    &firstChild)) &&
                parentFolder) {
                std::vector<PCUITEMID_CHILD> children;
                children.reserve(pidls.size());
                children.push_back(firstChild);
                for (size_t i = 1; i < pidls.size(); ++i) {
                    IShellFolder* otherParent = nullptr;
                    PCUITEMID_CHILD child = nullptr;
                    if (SUCCEEDED(SHBindToParent(
                            pidls[i].pidl,
                            IID_IShellFolder,
                            reinterpret_cast<void**>(&otherParent),
                            &child)) &&
                        child) {
                        children.push_back(child);
                    }
                    if (otherParent) {
                        otherParent->Release();
                    }
                }

                IDataObject* dataObj = nullptr;
                HRESULT hr = parentFolder->GetUIObjectOf(
                    owner,
                    static_cast<UINT>(children.size()),
                    children.data(),
                    IID_IDataObject,
                    nullptr,
                    reinterpret_cast<void**>(&dataObj));
                parentFolder->Release();
                if (SUCCEEDED(hr) && dataObj) {
                    return dataObj;
                }
            }
        }
    }

    return new HdropDataObject(normPaths);
}

} // namespace

BoxDropTarget::BoxDropTarget(
    std::wstring destDir,
    HWND ownerHwnd,
    HoverCallback onHover,
    DroppedCallback onDropped)
    : destDir_(NormalizePath(destDir)),
      ownerHwnd_(ownerHwnd),
      onHover_(std::move(onHover)),
      onDropped_(std::move(onDropped)) {}

void BoxDropTarget::SetDestDir(const std::wstring& destDir) {
    destDir_ = NormalizePath(destDir);
}

void BoxDropTarget::SetDropAction(DropAction action) {
    dropAction_ = action;
}

void BoxDropTarget::SetDropResultCallback(DropResultCallback onDropResult) {
    onDropResult_ = std::move(onDropResult);
}

void BoxDropTarget::SetBlurBlockCallback(BlurBlockCallback onBlurBlock) {
    onBlurBlock_ = std::move(onBlurBlock);
}

IFACEMETHODIMP BoxDropTarget::QueryInterface(REFIID riid, void** ppv) {
    if (!ppv) {
        return E_POINTER;
    }
    if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IDropTarget)) {
        *ppv = static_cast<IDropTarget*>(this);
        AddRef();
        return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
}

IFACEMETHODIMP_(ULONG) BoxDropTarget::AddRef() {
    return ++refCount_;
}

IFACEMETHODIMP_(ULONG) BoxDropTarget::Release() {
    ULONG count = --refCount_;
    if (count == 0) {
        delete this;
    }
    return count;
}

std::vector<std::wstring> BoxDropTarget::ExtractDropPaths(IDataObject* pDataObj) {
    std::vector<std::wstring> paths;
    if (!pDataObj) {
        return paths;
    }

    FORMATETC fe{};
    fe.cfFormat = CF_HDROP;
    fe.ptd = nullptr;
    fe.dwAspect = DVASPECT_CONTENT;
    fe.lindex = -1;
    fe.tymed = TYMED_HGLOBAL;

    STGMEDIUM sm{};
    if (FAILED(pDataObj->GetData(&fe, &sm))) {
        return paths;
    }

    if (sm.tymed == TYMED_HGLOBAL && sm.hGlobal) {
        HDROP hDrop = static_cast<HDROP>(sm.hGlobal);
        UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
        paths.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len == 0) {
                continue;
            }
            std::wstring path(len + 1, L'\0');
            if (DragQueryFileW(hDrop, i, path.data(), len + 1) > 0) {
                path.resize(len);
                paths.push_back(std::move(path));
            }
        }
    }

    ReleaseStgMedium(&sm);
    return paths;
}

void BoxDropTarget::NotifyHover(bool hovering, DWORD effect) {
    if (hovering != lastHoverState_ || effect != lastEffect_) {
        lastHoverState_ = hovering;
        lastEffect_ = effect;
        if (onHover_) {
            onHover_(hovering, effect);
        }
    }
}

IFACEMETHODIMP BoxDropTarget::DragEnter(
    IDataObject* pDataObj,
    DWORD grfKeyState,
    POINTL pt,
    DWORD* pdwEffect) {
    (void)pt;
    if (!pdwEffect) {
        return E_INVALIDARG;
    }

    draggedPaths_ = ExtractDropPaths(pDataObj);
    hasFiles_ = !draggedPaths_.empty();
    if (!hasFiles_) {
        sameDirBlocked_ = false;
        *pdwEffect = DROPEFFECT_NONE;
        NotifyHover(false, DROPEFFECT_NONE);
        return S_OK;
    }

    DWORD effect = ResolveStandardDropEffect(grfKeyState, *pdwEffect, draggedPaths_, destDir_, dropAction_);
    sameDirBlocked_ = (effect == DROPEFFECT_NONE) && AreAllPathsInDirectory(draggedPaths_, destDir_);
    *pdwEffect = effect;
    NotifyHover(effect != DROPEFFECT_NONE || sameDirBlocked_, effect);
    return S_OK;
}

IFACEMETHODIMP BoxDropTarget::DragOver(
    DWORD grfKeyState,
    POINTL pt,
    DWORD* pdwEffect) {
    (void)pt;
    if (!pdwEffect) {
        return E_INVALIDARG;
    }

    if (!hasFiles_) {
        sameDirBlocked_ = false;
        *pdwEffect = DROPEFFECT_NONE;
        NotifyHover(false, DROPEFFECT_NONE);
        return S_OK;
    }

    DWORD effect = ResolveStandardDropEffect(grfKeyState, *pdwEffect, draggedPaths_, destDir_, dropAction_);
    sameDirBlocked_ = (effect == DROPEFFECT_NONE) && AreAllPathsInDirectory(draggedPaths_, destDir_);
    *pdwEffect = effect;
    NotifyHover(effect != DROPEFFECT_NONE || sameDirBlocked_, effect);
    return S_OK;
}

IFACEMETHODIMP BoxDropTarget::DragLeave() {
    draggedPaths_.clear();
    hasFiles_ = false;
    sameDirBlocked_ = false;
    NotifyHover(false, DROPEFFECT_NONE);
    return S_OK;
}

IFACEMETHODIMP BoxDropTarget::Drop(
    IDataObject* pDataObj,
    DWORD grfKeyState,
    POINTL pt,
    DWORD* pdwEffect) {
    (void)pt;
    if (!pdwEffect) {
        return E_INVALIDARG;
    }

    std::vector<std::wstring> paths = ExtractDropPaths(pDataObj);
    if (paths.empty()) {
        paths = draggedPaths_;
    }

    draggedPaths_.clear();
    hasFiles_ = false;
    sameDirBlocked_ = false;
    NotifyHover(false, DROPEFFECT_NONE);

    if (paths.empty()) {
        *pdwEffect = DROPEFFECT_NONE;
        return S_OK;
    }

    DWORD effect = ResolveStandardDropEffect(grfKeyState, *pdwEffect, paths, destDir_, dropAction_);
    *pdwEffect = effect;
    if (effect == DROPEFFECT_NONE) {
        if (AreAllPathsInDirectory(paths, destDir_) && onDropResult_) {
            onDropResult_(FileOpResult::NoOp);
        }
        return S_OK;
    }

    struct ScopedBlurNotify {
        BlurBlockCallback* cb = nullptr;
        explicit ScopedBlurNotify(BlurBlockCallback* c) : cb(c) {
            if (cb && *cb) (*cb)(true);
        }
        ~ScopedBlurNotify() {
            if (cb && *cb) (*cb)(false);
        }
    } blurGuard(&onBlurBlock_);

    FileOpResult result = FileOpResult::Failed;
    if (effect == DROPEFFECT_LINK) {
        bool ok = true;
        for (const auto& p : paths) {
            if (!CreateShortcut(p, destDir_)) {
                ok = false;
            }
        }
        result = ok ? FileOpResult::Succeeded : FileOpResult::Failed;
    } else if (effect == DROPEFFECT_MOVE) {
        result = TransferFilesEx(ownerHwnd_, paths, destDir_, true);
    } else if (effect == DROPEFFECT_COPY) {
        result = TransferFilesEx(ownerHwnd_, paths, destDir_, false);
    }

    if (result == FileOpResult::Succeeded) {
        if (onDropped_) {
            onDropped_(effect);
        }
    } else {
        *pdwEffect = DROPEFFECT_NONE;
    }
    if (onDropResult_) {
        onDropResult_(result);
    }

    return S_OK;
}

bool StartFileDrag(
    HWND owner,
    const std::vector<std::wstring>& paths,
    DWORD* outEffect) {
    if (outEffect) {
        *outEffect = DROPEFFECT_NONE;
    }
    if (paths.empty()) {
        return false;
    }

    IDataObject* dataObj = CreateShellDataObject(owner, paths);
    if (!dataObj) {
        return false;
    }
    auto* dropSource = new DropSource();

    DWORD effect = DROPEFFECT_NONE;
    HRESULT hr = DoDragDrop(
        dataObj,
        dropSource,
        DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK,
        &effect);

    dropSource->Release();
    dataObj->Release();

    if (outEffect) {
        *outEffect = effect;
    }
    return hr == DRAGDROP_S_DROP;
}

} // namespace dbl::fs
