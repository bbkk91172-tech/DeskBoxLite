#include "fs/FolderWatcher.h"

#include <algorithm>
#include <vector>

#include "core/Types.h"
#include "fs/FileOperations.h"

namespace dbl::fs {
namespace {

constexpr DWORD kInitialBackoffMs = 500;
constexpr DWORD kMaxBackoffMs = 30000;
constexpr size_t kMaxNonRecoverableRetries = 6;
constexpr DWORD kDebounceMs = 200;
constexpr DWORD kMaxDebounceWaitMs = 1000;

bool IsValidDirectoryPath(const std::wstring& normDir, DWORD* outError = nullptr) {
    if (normDir.empty()) {
        if (outError) *outError = ERROR_INVALID_NAME;
        return false;
    }
    const DWORD attrs = GetFileAttributesW(normDir.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        if (outError) *outError = GetLastError();
        return false;
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        if (outError) *outError = ERROR_DIRECTORY;
        return false;
    }
    if (outError) *outError = ERROR_SUCCESS;
    return true;
}

bool IsRecoverableDirectoryError(DWORD err) {
    return err == ERROR_FILE_NOT_FOUND ||
           err == ERROR_PATH_NOT_FOUND ||
           err == ERROR_DELETE_PENDING;
}

DWORD ComputeBackoffMs(size_t attempt) {
    DWORD delay = kInitialBackoffMs;
    for (size_t i = 0; i < attempt && delay < kMaxBackoffMs; ++i) {
        delay = (delay > kMaxBackoffMs / 2) ? kMaxBackoffMs : (delay * 2);
    }
    return std::min(delay, kMaxBackoffMs);
}

} // namespace

FolderWatcher::~FolderWatcher() {
    Stop();
}

bool FolderWatcher::IsRunningFor(const std::wstring& dirPath) const {
    if (!running_.load()) {
        return false;
    }
    const std::wstring normDir = NormalizePath(dirPath);
    if (normDir.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(handleMutex_);
    return !dirPath_.empty() && ArePathsEqual(dirPath_, normDir);
}

std::wstring FolderWatcher::GetDirectory() const {
    std::lock_guard<std::mutex> lock(handleMutex_);
    return dirPath_;
}

HANDLE FolderWatcher::OpenDirectoryHandle(const std::wstring& normDir) {
    return CreateFileW(
        normDir.c_str(),
        FILE_LIST_DIRECTORY,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
        nullptr);
}

void FolderWatcher::CloseDirectoryHandleLocked() {
    if (dirHandle_ != INVALID_HANDLE_VALUE) {
        CloseHandle(dirHandle_);
        dirHandle_ = INVALID_HANDLE_VALUE;
    }
}

bool FolderWatcher::Start(const std::wstring& dirPath, HWND targetHwnd) {
    Stop();

    std::wstring normDir = NormalizePath(dirPath);
    if (normDir.empty() || !targetHwnd || !IsValidDirectoryPath(normDir)) {
        return false;
    }

    HANDLE hDir = OpenDirectoryHandle(normDir);
    if (hDir == INVALID_HANDLE_VALUE) {
        return false;
    }

    HANDLE hStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!hStop) {
        CloseHandle(hDir);
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(handleMutex_);
        dirPath_ = std::move(normDir);
        targetHwnd_ = targetHwnd;
        dirHandle_ = hDir;
        stopEvent_ = hStop;
    }
    running_.store(true);

    worker_ = std::thread(&FolderWatcher::WatchThreadProc, this);
    return true;
}

void FolderWatcher::Stop() {
    HANDLE stopEventCopy = nullptr;
    {
        std::lock_guard<std::mutex> lock(handleMutex_);
        stopEventCopy = stopEvent_;
        if (stopEventCopy) {
            SetEvent(stopEventCopy);
        }
        if (dirHandle_ != INVALID_HANDLE_VALUE) {
            CancelIoEx(dirHandle_, nullptr);
        }
    }
    if (worker_.joinable()) {
        worker_.join();
    }
    {
        std::lock_guard<std::mutex> lock(handleMutex_);
        CloseDirectoryHandleLocked();
        if (stopEvent_) {
            CloseHandle(stopEvent_);
            stopEvent_ = nullptr;
        }
        dirPath_.clear();
        targetHwnd_ = nullptr;
    }
    running_.store(false);
}

void FolderWatcher::WatchThreadProc() {
    constexpr DWORD kBufferSize = 16 * 1024;
    constexpr DWORD kNotifyFilter =
        FILE_NOTIFY_CHANGE_FILE_NAME |
        FILE_NOTIFY_CHANGE_DIR_NAME |
        FILE_NOTIFY_CHANGE_ATTRIBUTES |
        FILE_NOTIFY_CHANGE_SIZE |
        FILE_NOTIFY_CHANGE_LAST_WRITE |
        FILE_NOTIFY_CHANGE_CREATION;

    std::wstring watchedDir;
    HWND targetHwnd = nullptr;
    HANDLE stopEvent = nullptr;
    {
        std::lock_guard<std::mutex> lock(handleMutex_);
        watchedDir = dirPath_;
        targetHwnd = targetHwnd_;
        stopEvent = stopEvent_;
    }

    if (!stopEvent) {
        running_.store(false);
        return;
    }

    alignas(DWORD) std::vector<BYTE> buffer(kBufferSize);
    HANDLE ioEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ioEvent) {
        running_.store(false);
        return;
    }

    bool pendingNotify = false;
    ULONGLONG firstChangeTick = 0;
    ULONGLONG lastChangeTick = 0;
    size_t backoffAttempt = 0;
    size_t nonRecoverableRetries = 0;

    auto flushPendingNotify = [&]() {
        pendingNotify = false;
        firstChangeTick = 0;
        if (targetHwnd && IsWindow(targetHwnd)) {
            PostMessageW(targetHwnd, WM_APP_FOLDER_CHANGED, 0, 0);
        }
    };

    auto waitBackoffAndReopen = [&]() -> bool {
        while (true) {
            const DWORD delayMs = ComputeBackoffMs(backoffAttempt);
            ++backoffAttempt;
            if (WaitForSingleObject(stopEvent, delayMs) == WAIT_OBJECT_0) {
                return false;
            }

            DWORD validateErr = ERROR_SUCCESS;
            if (!IsValidDirectoryPath(watchedDir, &validateErr)) {
                if (!IsRecoverableDirectoryError(validateErr)) {
                    ++nonRecoverableRetries;
                    if (nonRecoverableRetries >= kMaxNonRecoverableRetries) {
                        return false;
                    }
                }
                continue;
            }

            HANDLE reopened = OpenDirectoryHandle(watchedDir);
            if (reopened != INVALID_HANDLE_VALUE) {
                if (WaitForSingleObject(stopEvent, 0) == WAIT_OBJECT_0) {
                    CloseHandle(reopened);
                    return false;
                }
                {
                    std::lock_guard<std::mutex> lock(handleMutex_);
                    CloseDirectoryHandleLocked();
                    dirHandle_ = reopened;
                }
                backoffAttempt = 0;
                nonRecoverableRetries = 0;
                if (targetHwnd && IsWindow(targetHwnd)) {
                    PostMessageW(targetHwnd, WM_APP_FOLDER_CHANGED, 0, 0);
                }
                return true;
            }

            const DWORD err = GetLastError();
            if (!IsRecoverableDirectoryError(err)) {
                ++nonRecoverableRetries;
                if (nonRecoverableRetries >= kMaxNonRecoverableRetries) {
                    return false;
                }
            }
        }
    };

    while (true) {
        HANDLE activeHandle = INVALID_HANDLE_VALUE;
        {
            std::lock_guard<std::mutex> lock(handleMutex_);
            activeHandle = dirHandle_;
        }
        if (activeHandle == INVALID_HANDLE_VALUE) {
            if (!waitBackoffAndReopen()) {
                break;
            }
            continue;
        }

        ResetEvent(ioEvent);
        OVERLAPPED ov{};
        ov.hEvent = ioEvent;

        DWORD bytesReturned = 0;
        BOOL issued = ReadDirectoryChangesW(
            activeHandle,
            buffer.data(),
            kBufferSize,
            FALSE, // non-recursive
            kNotifyFilter,
            &bytesReturned,
            &ov,
            nullptr);

        if (!issued) {
            const DWORD err = GetLastError();
            if (err == ERROR_OPERATION_ABORTED || err == ERROR_INVALID_HANDLE) {
                break;
            }
            if (IsRecoverableDirectoryError(err)) {
                {
                    std::lock_guard<std::mutex> lock(handleMutex_);
                    CloseDirectoryHandleLocked();
                }
                if (!waitBackoffAndReopen()) {
                    break;
                }
                continue;
            }
            // Non-recoverable error (unplugged drive, access denied, non-directory, etc.):
            // exponential backoff with retry cap so the thread never spins at 100% CPU.
            ++nonRecoverableRetries;
            if (nonRecoverableRetries >= kMaxNonRecoverableRetries) {
                break;
            }
            const DWORD delayMs = ComputeBackoffMs(backoffAttempt);
            ++backoffAttempt;
            if (WaitForSingleObject(stopEvent, delayMs) == WAIT_OBJECT_0) {
                break;
            }
            continue;
        }

        // Wait for either stopEvent, ioEvent, or debounce / max-wait timeout if a change is pending.
        bool readCompleted = false;
        bool needReopen = false;
        while (!readCompleted) {
            DWORD timeoutMs = INFINITE;
            if (pendingNotify) {
                const ULONGLONG now = GetTickCount64();
                const ULONGLONG sinceLast = now - lastChangeTick;
                const ULONGLONG sinceFirst = now - firstChangeTick;
                const DWORD remDebounce = (sinceLast >= kDebounceMs)
                    ? 0
                    : static_cast<DWORD>(kDebounceMs - sinceLast);
                const DWORD remMax = (sinceFirst >= kMaxDebounceWaitMs)
                    ? 0
                    : static_cast<DWORD>(kMaxDebounceWaitMs - sinceFirst);
                timeoutMs = std::min(remDebounce, remMax);
            }

            HANDLE waits[2] = {stopEvent, ioEvent};
            const DWORD waitRes = WaitForMultipleObjects(2, waits, FALSE, timeoutMs);

            if (waitRes == WAIT_OBJECT_0) {
                // Stop requested: cancel pending overlapped read and exit cleanly.
                CancelIoEx(activeHandle, &ov);
                DWORD dummy = 0;
                GetOverlappedResult(activeHandle, &ov, &dummy, TRUE);
                CloseHandle(ioEvent);
                running_.store(false);
                return;
            }

            if (waitRes == WAIT_OBJECT_0 + 1) {
                DWORD transferred = 0;
                if (GetOverlappedResult(activeHandle, &ov, &transferred, FALSE)) {
                    const ULONGLONG now = GetTickCount64();
                    if (!pendingNotify) {
                        firstChangeTick = now;
                    }
                    pendingNotify = true;
                    lastChangeTick = now;
                    backoffAttempt = 0;
                    nonRecoverableRetries = 0;

                    // Prevent continuous writes (<200ms apart) from starving UI refresh.
                    if ((now - firstChangeTick) >= kMaxDebounceWaitMs) {
                        flushPendingNotify();
                    }
                } else {
                    const DWORD err = GetLastError();
                    if (err == ERROR_OPERATION_ABORTED || err == ERROR_INVALID_HANDLE) {
                        CloseHandle(ioEvent);
                        running_.store(false);
                        return;
                    }
                    if (IsRecoverableDirectoryError(err)) {
                        std::lock_guard<std::mutex> lock(handleMutex_);
                        CloseDirectoryHandleLocked();
                        needReopen = true;
                    } else {
                        ++nonRecoverableRetries;
                        if (nonRecoverableRetries >= kMaxNonRecoverableRetries) {
                            CloseHandle(ioEvent);
                            running_.store(false);
                            return;
                        }
                        const DWORD delayMs = ComputeBackoffMs(backoffAttempt);
                        ++backoffAttempt;
                        if (WaitForSingleObject(stopEvent, delayMs) == WAIT_OBJECT_0) {
                            CloseHandle(ioEvent);
                            running_.store(false);
                            return;
                        }
                    }
                }
                readCompleted = true;
            } else if (waitRes == WAIT_TIMEOUT && pendingNotify) {
                flushPendingNotify();
                // Keep waiting on the already-issued overlapped read.
            } else {
                // Unexpected wait error.
                CancelIoEx(activeHandle, &ov);
                DWORD dummy = 0;
                GetOverlappedResult(activeHandle, &ov, &dummy, TRUE);
                CloseHandle(ioEvent);
                running_.store(false);
                return;
            }
        }

        if (needReopen && !waitBackoffAndReopen()) {
            break;
        }
    }

    CloseHandle(ioEvent);
    running_.store(false);
}

} // namespace dbl::fs
