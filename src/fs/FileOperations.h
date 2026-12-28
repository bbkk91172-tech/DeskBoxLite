#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <vector>

#include "core/Types.h"

namespace dbl::fs {

std::wstring NormalizePath(const std::wstring& path);
std::wstring GetParentDirectory(const std::wstring& path);
std::wstring GetFileName(const std::wstring& path);
std::wstring GetLowerExtension(const std::wstring& nameOrPath);
bool IsHiddenShortcutExtension(const std::wstring& lowerExt);
std::wstring FormatEntryDisplayName(
    const std::wstring& fileName,
    const std::wstring& lowerExt,
    bool isDirectory,
    bool showFileExtensions);
std::wstring RestoreHiddenShortcutExtension(
    const std::wstring& oldFileName,
    const std::wstring& newText);
bool ArePathsEqual(const std::wstring& pathA, const std::wstring& pathB);
bool IsSubpathOf(const std::wstring& childPath, const std::wstring& parentPath);

std::vector<FileEntry> EnumerateDirectory(
    const std::wstring& dirPath,
    SortField sortField,
    bool ascending,
    const std::vector<std::wstring>* customOrder = nullptr);

void SortEntries(
    std::vector<FileEntry>& entries,
    SortField sortField,
    bool ascending,
    const std::vector<std::wstring>* customOrder = nullptr);

std::vector<int> ApplyCustomReorder(
    std::vector<FileEntry>& entries,
    const std::vector<int>& selectedIndices,
    int insertIndex);

bool OpenEntry(HWND owner, const std::wstring& path);
bool OpenInExplorer(const std::wstring& path, bool selectItem = false);

enum class FileOpResult {
    Succeeded,
    Cancelled,
    NoOp,
    Failed
};

bool DeleteToRecycleBin(HWND owner, const std::vector<std::wstring>& paths);
FileOpResult DeleteToRecycleBinEx(HWND owner, const std::vector<std::wstring>& paths);

bool RenameEntry(
    const std::wstring& oldPath,
    const std::wstring& newName,
    std::wstring* outNewPath = nullptr);

bool CreateNewFolder(
    const std::wstring& parentDir,
    const std::wstring& baseName,
    std::wstring* outCreatedPath = nullptr);

bool TransferFiles(
    HWND owner,
    const std::vector<std::wstring>& srcPaths,
    const std::wstring& destDir,
    bool move);
FileOpResult TransferFilesEx(
    HWND owner,
    const std::vector<std::wstring>& srcPaths,
    const std::wstring& destDir,
    bool move);

bool CreateShortcut(const std::wstring& targetPath, const std::wstring& destDir);

bool IsRecycleBinShortcutSpec(const std::wstring& targetPath, const std::wstring& arguments);
bool IsRecycleBinShortcut(const std::wstring& path);
bool QueryRecycleBinHasItems(bool& outHasItems);
bool EmptyRecycleBinWithPrompt(HWND owner);

bool CopyOrCutToClipboard(
    HWND owner,
    const std::vector<std::wstring>& paths,
    bool cut);

bool CopyTextToClipboard(HWND owner, const std::wstring& text);
bool ShowPropertiesDialog(HWND owner, const std::wstring& path);

bool PasteFromClipboard(HWND owner, const std::wstring& destDir);
FileOpResult PasteFromClipboardEx(HWND owner, const std::wstring& destDir);
bool HasClipboardFiles();
bool AreAllPathsInDirectory(
    const std::vector<std::wstring>& srcPaths,
    const std::wstring& destDir);

bool PickFolderDialog(
    HWND owner,
    const std::wstring& title,
    std::wstring& outPath);

std::wstring FormatFileSize(uint64_t bytes);

bool IsSameVolume(const std::wstring& pathA, const std::wstring& pathB);

DWORD ResolveStandardDropEffect(
    DWORD keyState,
    DWORD allowedEffects,
    const std::vector<std::wstring>& srcPaths,
    const std::wstring& destDir,
    DropAction preferredAction = DropAction::WindowsDefault);

} // namespace dbl::fs
