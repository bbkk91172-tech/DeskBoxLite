#include "fs/FileOperations.h"

#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <cstdio>
#include <limits>
#include <unordered_map>

namespace dbl::fs {
namespace {

struct ScopedComInit {
    bool shouldUninit = false;
    bool ok = false;

    explicit ScopedComInit(DWORD coinit = COINIT_APARTMENTTHREADED) {
        HRESULT hr = CoInitializeEx(nullptr, coinit);
        if (hr == S_OK || hr == S_FALSE) {
            shouldUninit = true;
            ok = true;
        } else if (hr == RPC_E_CHANGED_MODE) {
            // Already initialized on this thread with a different apartment model.
            ok = true;
        }
    }

    ~ScopedComInit() {
        if (shouldUninit) {
            CoUninitialize();
        }
    }

    ScopedComInit(const ScopedComInit&) = delete;
    ScopedComInit& operator=(const ScopedComInit&) = delete;
};

template <typename T>
struct ComPtr {
    T* ptr = nullptr;
    ComPtr() = default;
    ~ComPtr() { Reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    void Reset() {
        if (ptr) {
            ptr->Release();
            ptr = nullptr;
        }
    }
    T** operator&() { return &ptr; }
    T* operator->() const { return ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

std::wstring ToLower(std::wstring s) {
    for (wchar_t& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return s;
}

bool IsIgnoredSystemOrTempFile(const std::wstring& name, const std::wstring& lowerExt, DWORD attrs) {
    if (name == L"." || name == L"..") {
        return true;
    }
    if (_wcsicmp(name.c_str(), L"desktop.ini") == 0) {
        return true;
    }
    if ((attrs & FILE_ATTRIBUTE_SYSTEM) != 0) {
        return true;
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        static constexpr const wchar_t* kTempExts[] = {
            L".tmp",
            L".part",
            L".crdownload",
            L".aria2",
            L".opdownload",
        };
        for (const wchar_t* ext : kTempExts) {
            if (lowerExt == ext) {
                return true;
            }
        }
    }
    return false;
}

std::wstring BuildDoubleNullBuffer(const std::vector<std::wstring>& items) {
    std::wstring buf;
    size_t total = 1;
    for (const auto& s : items) {
        total += s.size() + 1;
    }
    buf.reserve(total);
    for (const auto& s : items) {
        buf.append(s);
        buf.push_back(L'\0');
    }
    buf.push_back(L'\0');
    return buf;
}

bool IsIllegalFileName(const std::wstring& name) {
    if (name.empty() || name == L"." || name == L"..") {
        return true;
    }
    if (name.back() == L' ' || name.back() == L'.') {
        return true;
    }
    for (wchar_t ch : name) {
        if (ch < 32) {
            return true;
        }
        switch (ch) {
        case L'<':
        case L'>':
        case L':':
        case L'"':
        case L'/':
        case L'\\':
        case L'|':
        case L'?':
        case L'*':
            return true;
        default:
            break;
        }
    }

    // Check reserved Windows device names (ignoring extension).
    size_t dotPos = name.find(L'.');
    std::wstring base = ToLower(dotPos == std::wstring::npos ? name : name.substr(0, dotPos));
    while (!base.empty() && base.back() == L' ') {
        base.pop_back();
    }
    static constexpr const wchar_t* kReserved[] = {
        L"con", L"prn", L"aux", L"nul",
        L"com1", L"com2", L"com3", L"com4", L"com5", L"com6", L"com7", L"com8", L"com9",
        L"lpt1", L"lpt2", L"lpt3", L"lpt4", L"lpt5", L"lpt6", L"lpt7", L"lpt8", L"lpt9",
    };
    for (const wchar_t* res : kReserved) {
        if (base == res) {
            return true;
        }
    }
    return false;
}

std::wstring ExtractVolumeRoot(const std::wstring& rawPath) {
    std::wstring p = NormalizePath(rawPath);
    if (p.empty()) {
        return {};
    }

    // Extended-length prefix handling
    if (p.rfind(L"\\\\?\\UNC\\", 0) == 0) {
        p = L"\\\\" + p.substr(8);
    } else if (p.rfind(L"\\\\?\\", 0) == 0) {
        p = p.substr(4);
    }

    // Drive letter path (e.g. C:\...)
    if (p.size() >= 2 && std::iswalpha(p[0]) && p[1] == L':') {
        std::wstring root;
        root.push_back(static_cast<wchar_t>(std::towlower(p[0])));
        root.push_back(L':');
        return root;
    }

    // UNC path (\\server\share\...)
    if (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\') {
        size_t serverEnd = p.find(L'\\', 2);
        if (serverEnd == std::wstring::npos) {
            return ToLower(p);
        }
        size_t shareEnd = p.find(L'\\', serverEnd + 1);
        if (shareEnd == std::wstring::npos) {
            return ToLower(p);
        }
        return ToLower(p.substr(0, shareEnd));
    }

    return {};
}

UINT GetPreferredDropEffectFormat() {
    static UINT fmt = RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT);
    return fmt;
}

std::wstring JoinPath(const std::wstring& dir, const std::wstring& leaf) {
    if (dir.empty()) {
        return leaf;
    }
    std::wstring out = dir;
    if (out.back() != L'\\' && out.back() != L'/') {
        out.push_back(L'\\');
    }
    out.append(leaf);
    return out;
}

bool PathExists(const std::wstring& path) {
    return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

} // namespace

std::wstring NormalizePath(const std::wstring& path) {
    if (path.empty()) {
        return {};
    }
    std::wstring out = path;
    std::replace(out.begin(), out.end(), L'/', L'\\');

    // Strip surrounding quotes if present.
    if (out.size() >= 2 && out.front() == L'"' && out.back() == L'"') {
        out = out.substr(1, out.size() - 2);
    }

    // Collapse duplicate backslashes except leading UNC "\\".
    std::wstring collapsed;
    collapsed.reserve(out.size());
    size_t i = 0;
    if (out.size() >= 2 && out[0] == L'\\' && out[1] == L'\\') {
        collapsed.append(L"\\\\");
        i = 2;
        while (i < out.size() && out[i] == L'\\') {
            ++i;
        }
    }
    bool prevSlash = false;
    for (; i < out.size(); ++i) {
        if (out[i] == L'\\') {
            if (!prevSlash) {
                collapsed.push_back(L'\\');
            }
            prevSlash = true;
        } else {
            collapsed.push_back(out[i]);
            prevSlash = false;
        }
    }

    // Trim trailing backslash except for drive root ("C:\") or UNC share root ("\\srv\share").
    if (collapsed.size() > 3 && collapsed.back() == L'\\') {
        collapsed.pop_back();
    } else if (collapsed.size() == 2 && std::iswalpha(collapsed[0]) && collapsed[1] == L':') {
        collapsed.push_back(L'\\');
    }

    return collapsed;
}

std::wstring GetParentDirectory(const std::wstring& path) {
    std::wstring p = NormalizePath(path);
    if (p.empty()) {
        return {};
    }
    // Drive root has no parent.
    if (p.size() == 3 && std::iswalpha(p[0]) && p[1] == L':' && p[2] == L'\\') {
        return p;
    }
    size_t slash = p.find_last_of(L'\\');
    if (slash == std::wstring::npos) {
        return {};
    }
    // Preserve drive root backslash ("C:\").
    if (slash == 2 && std::iswalpha(p[0]) && p[1] == L':') {
        return p.substr(0, 3);
    }
    // Preserve UNC prefix ("\\server\share").
    if (p.size() >= 2 && p[0] == L'\\' && p[1] == L'\\') {
        size_t serverEnd = p.find(L'\\', 2);
        if (serverEnd == std::wstring::npos || slash <= serverEnd) {
            return p;
        }
    }
    return p.substr(0, slash);
}

std::wstring GetFileName(const std::wstring& path) {
    std::wstring p = NormalizePath(path);
    if (p.empty()) {
        return {};
    }
    if (p.size() == 3 && std::iswalpha(p[0]) && p[1] == L':' && p[2] == L'\\') {
        return p;
    }
    size_t slash = p.find_last_of(L'\\');
    if (slash == std::wstring::npos) {
        return p;
    }
    return p.substr(slash + 1);
}

std::wstring GetLowerExtension(const std::wstring& nameOrPath) {
    std::wstring name = GetFileName(nameOrPath);
    size_t dot = name.find_last_of(L'.');
    if (dot == std::wstring::npos || dot == 0 || dot + 1 >= name.size()) {
        return {};
    }
    return ToLower(name.substr(dot));
}

bool IsHiddenShortcutExtension(const std::wstring& lowerExt) {
    if (lowerExt.empty()) {
        return false;
    }
    return _wcsicmp(lowerExt.c_str(), L".lnk") == 0 ||
           _wcsicmp(lowerExt.c_str(), L".url") == 0 ||
           _wcsicmp(lowerExt.c_str(), L".pif") == 0 ||
           _wcsicmp(lowerExt.c_str(), L".website") == 0;
}

std::wstring FormatEntryDisplayName(
    const std::wstring& fileName,
    const std::wstring& lowerExt,
    bool isDirectory,
    bool showFileExtensions) {
    if (isDirectory || lowerExt.empty()) {
        return fileName;
    }
    const bool hideExt = IsHiddenShortcutExtension(lowerExt) || !showFileExtensions;
    if (!hideExt) {
        return fileName;
    }
    const size_t extLen = lowerExt.size();
    if (fileName.size() > extLen &&
        _wcsicmp(fileName.c_str() + (fileName.size() - extLen), lowerExt.c_str()) == 0) {
        return fileName.substr(0, fileName.size() - extLen);
    }
    return fileName;
}

std::wstring RestoreHiddenShortcutExtension(
    const std::wstring& oldFileName,
    const std::wstring& newText) {
    if (newText.empty()) {
        return newText;
    }
    const std::wstring oldExt = GetLowerExtension(oldFileName);
    if (!IsHiddenShortcutExtension(oldExt)) {
        return newText;
    }
    const size_t dot = oldFileName.find_last_of(L'.');
    const std::wstring origSuffix = (dot != std::wstring::npos) ? oldFileName.substr(dot) : oldExt;
    const size_t extLen = origSuffix.size();
    if (newText.size() >= extLen &&
        _wcsicmp(newText.c_str() + (newText.size() - extLen), origSuffix.c_str()) == 0) {
        return newText;
    }
    return newText + origSuffix;
}

bool ArePathsEqual(const std::wstring& pathA, const std::wstring& pathB) {
    std::wstring a = NormalizePath(pathA);
    std::wstring b = NormalizePath(pathB);
    return _wcsicmp(a.c_str(), b.c_str()) == 0;
}

bool IsSubpathOf(const std::wstring& childPath, const std::wstring& parentPath) {
    std::wstring child = NormalizePath(childPath);
    std::wstring parent = NormalizePath(parentPath);
    if (child.empty() || parent.empty()) {
        return false;
    }
    if (child.size() <= parent.size()) {
        return false;
    }
    if (_wcsnicmp(child.c_str(), parent.c_str(), parent.size()) != 0) {
        return false;
    }
    if (parent.back() == L'\\') {
        return true;
    }
    return child[parent.size()] == L'\\';
}

std::vector<FileEntry> EnumerateDirectory(
    const std::wstring& dirPath,
    SortField sortField,
    bool ascending,
    const std::vector<std::wstring>* customOrder) {
    std::vector<FileEntry> entries;
    std::wstring normDir = NormalizePath(dirPath);
    if (normDir.empty()) {
        return entries;
    }

    DWORD dirAttrs = GetFileAttributesW(normDir.c_str());
    if (dirAttrs == INVALID_FILE_ATTRIBUTES || (dirAttrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return entries;
    }

    std::wstring pattern = JoinPath(normDir, L"*");
    WIN32_FIND_DATAW ffd{};
    HANDLE hFind = FindFirstFileExW(
        pattern.c_str(),
        FindExInfoBasic,
        &ffd,
        FindExSearchNameMatch,
        nullptr,
        FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE) {
        return entries;
    }

    do {
        std::wstring name = ffd.cFileName;
        bool isDir = (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        std::wstring ext = isDir ? std::wstring{} : GetLowerExtension(name);
        if (IsIgnoredSystemOrTempFile(name, ext, ffd.dwFileAttributes)) {
            continue;
        }

        FileEntry entry;
        entry.name = std::move(name);
        entry.fullPath = JoinPath(normDir, entry.name);
        entry.extension = std::move(ext);
        entry.isDirectory = isDir;
        entry.isHidden = (ffd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0;
        entry.sizeBytes = isDir
            ? 0
            : (static_cast<uint64_t>(ffd.nFileSizeHigh) << 32) | ffd.nFileSizeLow;
        entry.lastWriteTime =
            (static_cast<uint64_t>(ffd.ftLastWriteTime.dwHighDateTime) << 32) |
            ffd.ftLastWriteTime.dwLowDateTime;

        entries.push_back(std::move(entry));
    } while (FindNextFileW(hFind, &ffd));

    FindClose(hFind);
    SortEntries(entries, sortField, ascending, customOrder);
    return entries;
}

void SortEntries(
    std::vector<FileEntry>& entries,
    SortField sortField,
    bool ascending,
    const std::vector<std::wstring>* customOrder) {
    if (sortField == SortField::Custom) {
        if (!customOrder || customOrder->empty()) {
            SortEntries(entries, SortField::Name, true, nullptr);
            return;
        }

        std::unordered_map<std::wstring, size_t> rankMap;
        rankMap.reserve(customOrder->size());
        for (size_t i = 0; i < customOrder->size(); ++i) {
            if (!(*customOrder)[i].empty()) {
                rankMap.emplace(ToLower((*customOrder)[i]), i);
            }
        }
        if (rankMap.empty()) {
            SortEntries(entries, SortField::Name, true, nullptr);
            return;
        }

        const size_t unranked = std::numeric_limits<size_t>::max();
        auto rankOf = [&rankMap, unranked](const FileEntry& e) -> size_t {
            auto it = rankMap.find(ToLower(e.name));
            return (it != rankMap.end()) ? it->second : unranked;
        };

        std::sort(entries.begin(), entries.end(), [&rankOf](const FileEntry& a, const FileEntry& b) {
            const size_t ra = rankOf(a);
            const size_t rb = rankOf(b);
            if (ra != rb) {
                return ra < rb; // Respect exact custom order without forcing dirs before files
            }
            if (a.isDirectory != b.isDirectory) {
                return a.isDirectory; // Unranked items: directories first
            }
            return StrCmpLogicalW(a.name.c_str(), b.name.c_str()) < 0;
        });
        return;
    }

    std::sort(entries.begin(), entries.end(), [sortField, ascending](const FileEntry& a, const FileEntry& b) {
        if (a.isDirectory != b.isDirectory) {
            return a.isDirectory; // Directories always first
        }

        int cmp = 0;
        switch (sortField) {
        case SortField::Name:
        case SortField::Custom:
            cmp = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
            break;
        case SortField::DateModified:
            if (a.lastWriteTime < b.lastWriteTime) {
                cmp = -1;
            } else if (a.lastWriteTime > b.lastWriteTime) {
                cmp = 1;
            } else {
                cmp = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
            }
            break;
        case SortField::Size:
            if (a.sizeBytes < b.sizeBytes) {
                cmp = -1;
            } else if (a.sizeBytes > b.sizeBytes) {
                cmp = 1;
            } else {
                cmp = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
            }
            break;
        case SortField::Type:
            cmp = _wcsicmp(a.extension.c_str(), b.extension.c_str());
            if (cmp == 0) {
                cmp = StrCmpLogicalW(a.name.c_str(), b.name.c_str());
            }
            break;
        }

        return ascending ? (cmp < 0) : (cmp > 0);
    });
}

std::vector<int> ApplyCustomReorder(
    std::vector<FileEntry>& entries,
    const std::vector<int>& selectedIndices,
    int insertIndex) {
    const int n = static_cast<int>(entries.size());
    if (n == 0 || selectedIndices.empty()) {
        return {};
    }

    std::vector<int> sel;
    sel.reserve(selectedIndices.size());
    for (int idx : selectedIndices) {
        if (idx >= 0 && idx < n) {
            sel.push_back(idx);
        }
    }
    if (sel.empty()) {
        return {};
    }
    std::sort(sel.begin(), sel.end());
    sel.erase(std::unique(sel.begin(), sel.end()), sel.end());

    const int clampedInsert = std::clamp(insertIndex, 0, n);
    int removedBefore = 0;
    for (int idx : sel) {
        if (idx < clampedInsert) {
            ++removedBefore;
        }
    }
    const int adjustedInsert = clampedInsert - removedBefore;

    std::vector<uint8_t> isSelected(static_cast<size_t>(n), 0);
    for (int idx : sel) {
        isSelected[static_cast<size_t>(idx)] = 1;
    }

    std::vector<FileEntry> moved;
    std::vector<FileEntry> remaining;
    moved.reserve(sel.size());
    remaining.reserve(static_cast<size_t>(n) - sel.size());

    for (int i = 0; i < n; ++i) {
        if (isSelected[static_cast<size_t>(i)]) {
            moved.push_back(std::move(entries[static_cast<size_t>(i)]));
        } else {
            remaining.push_back(std::move(entries[static_cast<size_t>(i)]));
        }
    }

    std::vector<FileEntry> rebuilt;
    rebuilt.reserve(static_cast<size_t>(n));
    for (int i = 0; i < adjustedInsert; ++i) {
        rebuilt.push_back(std::move(remaining[static_cast<size_t>(i)]));
    }

    std::vector<int> newIndices;
    newIndices.reserve(moved.size());
    for (auto& e : moved) {
        newIndices.push_back(static_cast<int>(rebuilt.size()));
        rebuilt.push_back(std::move(e));
    }

    for (size_t i = static_cast<size_t>(adjustedInsert); i < remaining.size(); ++i) {
        rebuilt.push_back(std::move(remaining[i]));
    }

    entries = std::move(rebuilt);
    return newIndices;
}

bool OpenEntry(HWND owner, const std::wstring& path) {
    std::wstring norm = NormalizePath(path);
    if (norm.empty()) {
        return false;
    }

    DWORD attrs = GetFileAttributesW(norm.c_str());
    std::wstring workDir;
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        workDir = GetParentDirectory(norm);
    }

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_INVOKEIDLIST;
    sei.hwnd = owner;
    sei.lpVerb = nullptr;
    sei.lpFile = norm.c_str();
    sei.lpDirectory = workDir.empty() ? nullptr : workDir.c_str();
    sei.nShow = SW_SHOWNORMAL;

    return ShellExecuteExW(&sei) != FALSE;
}

bool OpenInExplorer(const std::wstring& path, bool selectItem) {
    std::wstring norm = NormalizePath(path);
    if (norm.empty()) {
        return false;
    }

    if (selectItem) {
        ScopedComInit com(COINIT_APARTMENTTHREADED);
        PIDLIST_ABSOLUTE pidl = nullptr;
        if (SUCCEEDED(SHParseDisplayName(norm.c_str(), nullptr, &pidl, 0, nullptr)) && pidl) {
            HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
            CoTaskMemFree(pidl);
            if (SUCCEEDED(hr)) {
                return true;
            }
        }
        std::wstring args = L"/select,\"" + norm + L"\"";
        INT_PTR res = reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL));
        return res > 32;
    }

    std::wstring args = L"\"" + norm + L"\"";
    INT_PTR res = reinterpret_cast<INT_PTR>(
        ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL));
    return res > 32;
}

FileOpResult DeleteToRecycleBinEx(HWND owner, const std::vector<std::wstring>& paths) {
    if (paths.empty()) {
        return FileOpResult::Failed;
    }
    std::vector<std::wstring> normalized;
    normalized.reserve(paths.size());
    for (const auto& p : paths) {
        std::wstring n = NormalizePath(p);
        if (!n.empty()) {
            normalized.push_back(std::move(n));
        }
    }
    if (normalized.empty()) {
        return FileOpResult::Failed;
    }

    std::wstring fromBuf = BuildDoubleNullBuffer(normalized);
    SHFILEOPSTRUCTW op{};
    op.hwnd = owner;
    op.wFunc = FO_DELETE;
    op.pFrom = fromBuf.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_SILENT | FOF_NOCONFIRMATION | FOF_WANTNUKEWARNING;

    const int res = SHFileOperationW(&op);
    if (op.fAnyOperationsAborted || res == ERROR_CANCELLED) {
        return FileOpResult::Cancelled;
    }
    return (res == 0) ? FileOpResult::Succeeded : FileOpResult::Failed;
}

bool DeleteToRecycleBin(HWND owner, const std::vector<std::wstring>& paths) {
    return DeleteToRecycleBinEx(owner, paths) == FileOpResult::Succeeded;
}

bool RenameEntry(
    const std::wstring& oldPath,
    const std::wstring& newName,
    std::wstring* outNewPath) {
    std::wstring normOld = NormalizePath(oldPath);
    if (normOld.empty() || !PathExists(normOld)) {
        return false;
    }
    if (IsIllegalFileName(newName)) {
        return false;
    }

    std::wstring parent = GetParentDirectory(normOld);
    if (parent.empty()) {
        return false;
    }
    std::wstring normNew = JoinPath(parent, newName);

    // Exact match: nothing to do.
    if (normOld == normNew) {
        if (outNewPath) {
            *outNewPath = normNew;
        }
        return true;
    }

    bool caseOnly = (CompareStringOrdinal(normOld.c_str(), -1, normNew.c_str(), -1, TRUE) == CSTR_EQUAL);
    if (!caseOnly && PathExists(normNew)) {
        return false;
    }

    if (MoveFileExW(normOld.c_str(), normNew.c_str(), 0)) {
        if (outNewPath) {
            *outNewPath = normNew;
        }
        return true;
    }

    // Fallback for case-only rename on filesystems requiring a two-step hop.
    if (caseOnly) {
        GUID guid{};
        if (SUCCEEDED(CoCreateGuid(&guid))) {
            wchar_t guidStr[64]{};
            swprintf_s(
                guidStr,
                L".dbl_ren_%08lX%04X%04X",
                static_cast<unsigned long>(guid.Data1),
                guid.Data2,
                guid.Data3);
            std::wstring tmpPath = JoinPath(parent, guidStr);
            if (MoveFileExW(normOld.c_str(), tmpPath.c_str(), 0)) {
                if (MoveFileExW(tmpPath.c_str(), normNew.c_str(), 0)) {
                    if (outNewPath) {
                        *outNewPath = normNew;
                    }
                    return true;
                }
                // Roll back if final rename failed.
                MoveFileExW(tmpPath.c_str(), normOld.c_str(), 0);
            }
        }
    }

    return false;
}

bool CreateNewFolder(
    const std::wstring& parentDir,
    const std::wstring& baseName,
    std::wstring* outCreatedPath) {
    std::wstring normParent = NormalizePath(parentDir);
    if (normParent.empty()) {
        return false;
    }
    std::wstring base = baseName.empty() ? L"新建文件夹" : baseName;
    if (IsIllegalFileName(base)) {
        return false;
    }

    for (int i = 1; i <= 9999; ++i) {
        std::wstring candidateName = (i == 1)
            ? base
            : (base + L" (" + std::to_wstring(i) + L")");
        std::wstring candidatePath = JoinPath(normParent, candidateName);
        if (!PathExists(candidatePath)) {
            if (CreateDirectoryW(candidatePath.c_str(), nullptr)) {
                if (outCreatedPath) {
                    *outCreatedPath = candidatePath;
                }
                return true;
            }
            if (GetLastError() != ERROR_ALREADY_EXISTS) {
                return false;
            }
        }
    }
    return false;
}

FileOpResult TransferFilesEx(
    HWND owner,
    const std::vector<std::wstring>& srcPaths,
    const std::wstring& destDir,
    bool move) {
    std::wstring normDest = NormalizePath(destDir);
    if (normDest.empty() || srcPaths.empty()) {
        return FileOpResult::Failed;
    }
    const DWORD destAttrs = GetFileAttributesW(normDest.c_str());
    if (destAttrs == INVALID_FILE_ATTRIBUTES || (destAttrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        return FileOpResult::Failed;
    }

    std::vector<std::wstring> sameDirCopy;
    std::vector<std::wstring> otherFiles;
    bool skippedNoOp = false;

    for (const auto& raw : srcPaths) {
        std::wstring s = NormalizePath(raw);
        if (s.empty()) {
            continue;
        }
        if (ArePathsEqual(s, normDest) || IsSubpathOf(normDest, s)) {
            skippedNoOp = true;
            continue;
        }
        std::wstring parent = GetParentDirectory(s);
        bool sameDir = ArePathsEqual(parent, normDest);
        if (move && sameDir) {
            skippedNoOp = true;
            continue;
        }
        if (!move && sameDir) {
            sameDirCopy.push_back(std::move(s));
        } else {
            otherFiles.push_back(std::move(s));
        }
    }

    if (sameDirCopy.empty() && otherFiles.empty()) {
        return skippedNoOp ? FileOpResult::NoOp : FileOpResult::Failed;
    }

    std::wstring toBuf = BuildDoubleNullBuffer({normDest});
    bool anyCancelled = false;
    bool anyFailed = false;
    auto runBatch = [&](const std::vector<std::wstring>& batch, bool renameOnCollision) {
        if (batch.empty()) return;
        std::wstring fromBuf = BuildDoubleNullBuffer(batch);
        SHFILEOPSTRUCTW op{};
        op.hwnd = owner;
        op.wFunc = move ? FO_MOVE : FO_COPY;
        op.pFrom = fromBuf.c_str();
        op.pTo = toBuf.c_str();
        op.fFlags = FOF_ALLOWUNDO | (renameOnCollision ? FOF_RENAMEONCOLLISION : 0);
        const int res = SHFileOperationW(&op);
        if (op.fAnyOperationsAborted || res == ERROR_CANCELLED) {
            anyCancelled = true;
        } else if (res != 0) {
            anyFailed = true;
        }
    };

    if (!sameDirCopy.empty()) {
        runBatch(sameDirCopy, true);
    }
    if (!otherFiles.empty()) {
        runBatch(otherFiles, false);
    }
    if (anyFailed) return FileOpResult::Failed;
    if (anyCancelled) return FileOpResult::Cancelled;
    return FileOpResult::Succeeded;
}

bool TransferFiles(
    HWND owner,
    const std::vector<std::wstring>& srcPaths,
    const std::wstring& destDir,
    bool move) {
    return TransferFilesEx(owner, srcPaths, destDir, move) == FileOpResult::Succeeded;
}

bool CreateShortcut(const std::wstring& targetPath, const std::wstring& destDir) {
    std::wstring normTarget = NormalizePath(targetPath);
    std::wstring normDest = NormalizePath(destDir);
    if (normTarget.empty() || normDest.empty() || !PathExists(normTarget)) {
        return false;
    }

    DWORD attrs = GetFileAttributesW(normTarget.c_str());
    bool isDir = (attrs != INVALID_FILE_ATTRIBUTES) && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;

    std::wstring leaf = GetFileName(normTarget);
    std::wstring baseName = leaf;
    if (!isDir) {
        size_t dot = leaf.find_last_of(L'.');
        if (dot != std::wstring::npos && dot > 0) {
            baseName = leaf.substr(0, dot);
        }
    }
    if (baseName.empty()) {
        baseName = L"Shortcut";
    }
    // Drive root like "C:\" -> "C"
    if (baseName.size() == 3 && std::iswalpha(baseName[0]) && baseName[1] == L':' && baseName[2] == L'\\') {
        baseName = baseName.substr(0, 1);
    }

    std::wstring linkPath;
    for (int i = 1; i <= 9999; ++i) {
        std::wstring fileName = (i == 1)
            ? (baseName + L".lnk")
            : (baseName + L" (" + std::to_wstring(i) + L").lnk");
        std::wstring candidate = JoinPath(normDest, fileName);
        if (!PathExists(candidate)) {
            linkPath = std::move(candidate);
            break;
        }
    }
    if (linkPath.empty()) {
        return false;
    }

    ScopedComInit com(COINIT_APARTMENTTHREADED);
    ComPtr<IShellLinkW> shellLink;
    HRESULT hr = CoCreateInstance(
        CLSID_ShellLink,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_IShellLinkW,
        reinterpret_cast<void**>(&shellLink));
    if (FAILED(hr) || !shellLink) {
        return false;
    }

    shellLink->SetPath(normTarget.c_str());
    std::wstring workDir = isDir ? normTarget : GetParentDirectory(normTarget);
    if (!workDir.empty()) {
        shellLink->SetWorkingDirectory(workDir.c_str());
    }

    ComPtr<IPersistFile> persistFile;
    hr = shellLink->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&persistFile));
    if (FAILED(hr) || !persistFile) {
        return false;
    }

    hr = persistFile->Save(linkPath.c_str(), TRUE);
    return SUCCEEDED(hr);
}

bool IsRecycleBinShortcutSpec(const std::wstring& targetPath, const std::wstring& arguments) {
    static constexpr const wchar_t* kRecycleBinClsid = L"{645ff040-5081-101b-9f08-00aa002f954e}";
    const std::wstring lowerArgs = ToLower(arguments);
    if (lowerArgs.find(kRecycleBinClsid) != std::wstring::npos) {
        return true;
    }
    const std::wstring lowerTarget = ToLower(targetPath);
    if (lowerTarget.find(kRecycleBinClsid) != std::wstring::npos) {
        return true;
    }
    return false;
}

bool IsRecycleBinShortcut(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    const std::wstring ext = GetLowerExtension(path);
    if (ext != L".lnk") {
        return false;
    }

    ScopedComInit com(COINIT_APARTMENTTHREADED);
    ComPtr<IShellLinkW> shellLink;
    HRESULT hr = CoCreateInstance(
        CLSID_ShellLink,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_IShellLinkW,
        reinterpret_cast<void**>(&shellLink));
    if (FAILED(hr) || !shellLink) {
        return false;
    }

    ComPtr<IPersistFile> persistFile;
    hr = shellLink->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&persistFile));
    if (FAILED(hr) || !persistFile) {
        return false;
    }

    hr = persistFile->Load(NormalizePath(path).c_str(), STGM_READ);
    if (FAILED(hr)) {
        return false;
    }

    wchar_t targetBuf[MAX_PATH * 2]{};
    wchar_t argsBuf[MAX_PATH * 2]{};
    shellLink->GetPath(targetBuf, static_cast<int>(sizeof(targetBuf) / sizeof(targetBuf[0])), nullptr, SLGP_RAWPATH);
    shellLink->GetArguments(argsBuf, static_cast<int>(sizeof(argsBuf) / sizeof(argsBuf[0])));

    if (IsRecycleBinShortcutSpec(targetBuf, argsBuf)) {
        return true;
    }

    // Also handle PIDL-only namespace shortcuts created via IShellLinkW::SetIDList.
    PIDLIST_ABSOLUTE pidl = nullptr;
    bool matched = false;
    if (SUCCEEDED(shellLink->GetIDList(&pidl)) && pidl) {
        PWSTR parsingName = nullptr;
        if (SUCCEEDED(SHGetNameFromIDList(pidl, SIGDN_DESKTOPABSOLUTEPARSING, &parsingName)) && parsingName) {
            matched = IsRecycleBinShortcutSpec(parsingName, L"");
            CoTaskMemFree(parsingName);
        }
        CoTaskMemFree(pidl);
    }

    return matched;
}

bool QueryRecycleBinHasItems(bool& outHasItems) {
    SHQUERYRBINFO info{};
    info.cbSize = sizeof(info);
    if (FAILED(SHQueryRecycleBinW(nullptr, &info))) {
        return false;
    }
    outHasItems = (info.i64NumItems > 0);
    return true;
}

bool EmptyRecycleBinWithPrompt(HWND owner) {
    const HRESULT hr = SHEmptyRecycleBinW(owner, nullptr, 0);
    return SUCCEEDED(hr);
}

bool CopyOrCutToClipboard(
    HWND owner,
    const std::vector<std::wstring>& paths,
    bool cut) {
    if (paths.empty()) {
        return false;
    }

    std::vector<std::wstring> normalized;
    normalized.reserve(paths.size());
    for (const auto& p : paths) {
        std::wstring n = NormalizePath(p);
        if (!n.empty()) {
            normalized.push_back(std::move(n));
        }
    }
    if (normalized.empty()) {
        return false;
    }

    std::wstring fileBuf = BuildDoubleNullBuffer(normalized);
    SIZE_T dropBytes = sizeof(DROPFILES) + fileBuf.size() * sizeof(wchar_t);
    HGLOBAL hDrop = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, dropBytes);
    if (!hDrop) {
        return false;
    }
    void* dropPtr = GlobalLock(hDrop);
    if (!dropPtr) {
        GlobalFree(hDrop);
        return false;
    }
    auto* df = static_cast<DROPFILES*>(dropPtr);
    df->pFiles = sizeof(DROPFILES);
    df->fWide = TRUE;
    memcpy(static_cast<BYTE*>(dropPtr) + sizeof(DROPFILES), fileBuf.data(), fileBuf.size() * sizeof(wchar_t));
    GlobalUnlock(hDrop);

    HGLOBAL hEffect = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
    if (!hEffect) {
        GlobalFree(hDrop);
        return false;
    }
    auto* effectPtr = static_cast<DWORD*>(GlobalLock(hEffect));
    if (!effectPtr) {
        GlobalFree(hDrop);
        GlobalFree(hEffect);
        return false;
    }
    *effectPtr = cut ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
    GlobalUnlock(hEffect);

    if (!OpenClipboard(owner)) {
        GlobalFree(hDrop);
        GlobalFree(hEffect);
        return false;
    }
    EmptyClipboard();

    bool okDrop = SetClipboardData(CF_HDROP, hDrop) != nullptr;
    if (!okDrop) {
        GlobalFree(hDrop);
    }

    UINT effectFmt = GetPreferredDropEffectFormat();
    bool okEffect = effectFmt != 0 && SetClipboardData(effectFmt, hEffect) != nullptr;
    if (!okEffect) {
        GlobalFree(hEffect);
    }

    CloseClipboard();
    return okDrop;
}

bool CopyTextToClipboard(HWND owner, const std::wstring& text) {
    const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hMem) {
        return false;
    }
    void* ptr = GlobalLock(hMem);
    if (!ptr) {
        GlobalFree(hMem);
        return false;
    }
    memcpy(ptr, text.c_str(), bytes);
    GlobalUnlock(hMem);

    if (!OpenClipboard(owner)) {
        GlobalFree(hMem);
        return false;
    }
    EmptyClipboard();

    bool ok = SetClipboardData(CF_UNICODETEXT, hMem) != nullptr;
    if (!ok) {
        GlobalFree(hMem);
    }

    CloseClipboard();
    return ok;
}

bool ShowPropertiesDialog(HWND owner, const std::wstring& path) {
    std::wstring norm = NormalizePath(path);
    if (norm.empty()) {
        return false;
    }

    if (SHObjectProperties(owner, SHOP_FILEPATH, norm.c_str(), nullptr) != FALSE) {
        return true;
    }

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_INVOKEIDLIST;
    sei.hwnd = owner;
    sei.lpVerb = L"properties";
    sei.lpFile = norm.c_str();
    sei.nShow = SW_SHOW;
    return ShellExecuteExW(&sei) != FALSE;
}

FileOpResult PasteFromClipboardEx(HWND owner, const std::wstring& destDir) {
    if (!OpenClipboard(owner)) {
        return FileOpResult::Failed;
    }

    std::vector<std::wstring> paths;
    bool isMove = false;

    HANDLE hDrop = GetClipboardData(CF_HDROP);
    if (hDrop) {
        auto hDropMem = static_cast<HDROP>(hDrop);
        UINT count = DragQueryFileW(hDropMem, 0xFFFFFFFF, nullptr, 0);
        paths.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            UINT len = DragQueryFileW(hDropMem, i, nullptr, 0);
            if (len == 0) {
                continue;
            }
            std::wstring path(len + 1, L'\0');
            if (DragQueryFileW(hDropMem, i, path.data(), len + 1) > 0) {
                path.resize(len);
                paths.push_back(std::move(path));
            }
        }
    }

    UINT effectFmt = GetPreferredDropEffectFormat();
    if (effectFmt != 0) {
        HANDLE hEffect = GetClipboardData(effectFmt);
        if (hEffect && GlobalSize(hEffect) >= sizeof(DWORD)) {
            const auto* eff = static_cast<const DWORD*>(GlobalLock(hEffect));
            if (eff) {
                isMove = (*eff & DROPEFFECT_MOVE) != 0 && (*eff & DROPEFFECT_COPY) == 0;
                GlobalUnlock(hEffect);
            }
        }
    }

    CloseClipboard();

    if (paths.empty()) {
        return FileOpResult::NoOp;
    }
    return TransferFilesEx(owner, paths, destDir, isMove);
}

bool PasteFromClipboard(HWND owner, const std::wstring& destDir) {
    return PasteFromClipboardEx(owner, destDir) == FileOpResult::Succeeded;
}

bool HasClipboardFiles() {
    return IsClipboardFormatAvailable(CF_HDROP) != FALSE;
}

bool AreAllPathsInDirectory(
    const std::vector<std::wstring>& srcPaths,
    const std::wstring& destDir) {
    std::wstring normDest = NormalizePath(destDir);
    if (srcPaths.empty() || normDest.empty()) {
        return false;
    }
    bool anyValid = false;
    for (const auto& raw : srcPaths) {
        std::wstring s = NormalizePath(raw);
        if (s.empty()) {
            continue;
        }
        anyValid = true;
        if (ArePathsEqual(s, normDest) || IsSubpathOf(normDest, s)) {
            return false;
        }
        if (!ArePathsEqual(GetParentDirectory(s), normDest)) {
            return false;
        }
    }
    return anyValid;
}

bool PickFolderDialog(
    HWND owner,
    const std::wstring& title,
    std::wstring& outPath) {
    ScopedComInit com(COINIT_APARTMENTTHREADED);
    ComPtr<IFileDialog> dialog;
    HRESULT hr = CoCreateInstance(
        CLSID_FileOpenDialog,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_IFileDialog,
        reinterpret_cast<void**>(&dialog));
    if (FAILED(hr) || !dialog) {
        return false;
    }

    DWORD options = 0;
    if (SUCCEEDED(dialog->GetOptions(&options))) {
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR);
    }
    if (!title.empty()) {
        dialog->SetTitle(title.c_str());
    }

    hr = dialog->Show(owner);
    if (FAILED(hr)) {
        return false;
    }

    ComPtr<IShellItem> item;
    hr = dialog->GetResult(&item);
    if (FAILED(hr) || !item) {
        return false;
    }

    PWSTR pszPath = nullptr;
    hr = item->GetDisplayName(SIGDN_FILESYSPATH, &pszPath);
    if (FAILED(hr) || !pszPath) {
        return false;
    }

    outPath = NormalizePath(pszPath);
    CoTaskMemFree(pszPath);
    return !outPath.empty();
}

std::wstring FormatFileSize(uint64_t bytes) {
    static constexpr const wchar_t* kUnits[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
    double value = static_cast<double>(bytes);
    size_t unit = 0;
    while (value >= 1024.0 && unit + 1 < (sizeof(kUnits) / sizeof(kUnits[0]))) {
        value /= 1024.0;
        ++unit;
    }

    wchar_t buf[64]{};
    if (unit == 0) {
        swprintf_s(buf, L"%llu %ls", static_cast<unsigned long long>(bytes), kUnits[unit]);
    } else if (value >= 100.0) {
        swprintf_s(buf, L"%.0f %ls", value, kUnits[unit]);
    } else {
        swprintf_s(buf, L"%.1f %ls", value, kUnits[unit]);
    }
    return buf;
}

bool IsSameVolume(const std::wstring& pathA, const std::wstring& pathB) {
    std::wstring volA = ExtractVolumeRoot(pathA);
    std::wstring volB = ExtractVolumeRoot(pathB);
    if (volA.empty() || volB.empty()) {
        return false;
    }
    return volA == volB;
}

DWORD ResolveStandardDropEffect(
    DWORD keyState,
    DWORD allowedEffects,
    const std::vector<std::wstring>& srcPaths,
    const std::wstring& destDir,
    DropAction preferredAction) {
    if (srcPaths.empty() || destDir.empty() || allowedEffects == DROPEFFECT_NONE) {
        return DROPEFFECT_NONE;
    }

    std::wstring normDest = NormalizePath(destDir);
    if (normDest.empty()) {
        return DROPEFFECT_NONE;
    }

    bool allInDestDir = true;
    for (const auto& raw : srcPaths) {
        std::wstring s = NormalizePath(raw);
        if (s.empty()) {
            continue;
        }
        // Prevent dropping a folder onto itself or inside one of its descendants.
        if (ArePathsEqual(s, normDest) || IsSubpathOf(normDest, s)) {
            return DROPEFFECT_NONE;
        }
        if (!ArePathsEqual(GetParentDirectory(s), normDest)) {
            allInDestDir = false;
        }
    }

    bool hasAlt = (keyState & MK_ALT) != 0;
    bool hasCtrl = (keyState & MK_CONTROL) != 0;
    bool hasShift = (keyState & MK_SHIFT) != 0;

    DWORD desired = DROPEFFECT_NONE;
    if (hasAlt || (hasCtrl && hasShift)) {
        desired = DROPEFFECT_LINK;
    } else if (hasCtrl) {
        desired = DROPEFFECT_COPY;
    } else if (hasShift) {
        desired = DROPEFFECT_MOVE;
    } else if (preferredAction == DropAction::Copy) {
        desired = DROPEFFECT_COPY;
    } else if (preferredAction == DropAction::Move) {
        desired = DROPEFFECT_MOVE;
    } else {
        // Default: same volume -> MOVE, cross volume -> COPY.
        bool sameVol = true;
        for (const auto& raw : srcPaths) {
            if (!IsSameVolume(raw, normDest)) {
                sameVol = false;
                break;
            }
        }
        desired = sameVol ? DROPEFFECT_MOVE : DROPEFFECT_COPY;
    }

    // Items already inside destDir cannot be moved onto themselves; require explicit Ctrl (copy) or Alt (link).
    if (allInDestDir && desired == DROPEFFECT_MOVE) {
        return DROPEFFECT_NONE;
    }

    if ((allowedEffects & desired) != 0) {
        return desired;
    }

    // No explicit modifier: fall back to the other allowed transfer effect.
    if (!hasAlt && !hasCtrl && !hasShift) {
        if (desired == DROPEFFECT_MOVE && (allowedEffects & DROPEFFECT_COPY) != 0) {
            return DROPEFFECT_COPY;
        }
        if (desired == DROPEFFECT_COPY && !allInDestDir && (allowedEffects & DROPEFFECT_MOVE) != 0) {
            return DROPEFFECT_MOVE;
        }
        if ((allowedEffects & DROPEFFECT_LINK) != 0) {
            return DROPEFFECT_LINK;
        }
    }

    return DROPEFFECT_NONE;
}

} // namespace dbl::fs
