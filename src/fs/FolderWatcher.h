#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace dbl::fs {

class FolderWatcher {
public:
    FolderWatcher() = default;
    ~FolderWatcher();

    FolderWatcher(const FolderWatcher&) = delete;
    FolderWatcher& operator=(const FolderWatcher&) = delete;

    bool Start(const std::wstring& dirPath, HWND targetHwnd);
    void Stop();

    bool IsWatching() const { return running_.load(); }
    bool IsRunningFor(const std::wstring& dirPath) const;
    std::wstring GetDirectory() const;

private:
    void WatchThreadProc();
    HANDLE OpenDirectoryHandle(const std::wstring& normDir);
    void CloseDirectoryHandleLocked();

    mutable std::mutex handleMutex_;
    std::wstring dirPath_;
    HWND targetHwnd_ = nullptr;
    HANDLE stopEvent_ = nullptr;
    HANDLE dirHandle_ = INVALID_HANDLE_VALUE;
    std::thread worker_;
    std::atomic<bool> running_{false};
};

} // namespace dbl::fs
