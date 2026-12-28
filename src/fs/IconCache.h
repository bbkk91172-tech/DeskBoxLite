#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/Types.h"

namespace dbl::fs {

class IconCache {
public:
    static constexpr size_t kMaxIconEntries = 192;
    static constexpr size_t kMaxThumbEntries = 48;
    static constexpr int kMaxThumbSizePx = 96;
    static constexpr size_t kMinIconMaxBytes = 4 * 1024 * 1024;
    static constexpr size_t kMaxIconMaxBytes = 16 * 1024 * 1024;
    static constexpr size_t kMinThumbMaxBytes = 8 * 1024 * 1024;
    static constexpr size_t kMaxThumbMaxBytes = 24 * 1024 * 1024;
    static constexpr size_t kMaxFolderCustomIconEntries = 512;
    static constexpr size_t kMaxNegativeEntries = 256;
    static constexpr ULONGLONG kNegativeCacheTtlMs = 30000;

    struct CachedImage {
        int width = 0;
        int height = 0;
        std::vector<uint8_t> bgra; // 32-bit premultiplied BGRA top-down
        uint64_t generation = 0;
    };

    struct LruStats {
        size_t iconCount = 0;
        size_t thumbCount = 0;
        size_t approxBytes = 0;
    };

    IconCache();
    ~IconCache();

    IconCache(const IconCache&) = delete;
    IconCache& operator=(const IconCache&) = delete;

    // Thread-safe non-blocking lookup. Returns false on miss.
    bool TryGetImage(const FileEntry& entry, int sizePx, CachedImage& outImg);

    // Zero-copy thread-safe lookup returning a shared immutable image and its canonical deduplication key.
    bool TryGetImagePtr(const FileEntry& entry, int sizePx,
                        std::shared_ptr<const CachedImage>& outImg,
                        std::wstring& outKey);

    // Enqueues an asynchronous load request; posts WM_APP_ICON_READY to notifyHwnd when decoded.
    void RequestImage(const FileEntry& entry, int sizePx, HWND notifyHwnd);

    // Drops all thumbnail entries (e.g. when hiding boxes) to reclaim memory.
    void TrimThumbnails();

    // Drops all cached icons, thumbnails, negative cache entries, and pending requests.
    void ClearAll();

    // Invalidates cached desktop.ini lookup for a specific folder (or all folders if empty).
    void InvalidateFolderIconCache(const std::wstring& dirPath = L"");

    void SetThumbnailsEnabled(bool enabled);
    void SetCacheLimits(size_t maxIcons, size_t maxThumbs);

    LruStats GetStats() const;

    // Pure testable helpers for cache keying & LRU eviction.
    static bool IsImageExtension(const std::wstring& lowerExt);
    static bool IsPerPathIconExtension(const std::wstring& lowerExt);
    static std::wstring BuildCacheKey(
        const FileEntry& entry,
        int sizePx,
        bool isThumbnail,
        bool customFolderIcon = false);

private:
    struct CacheBucket {
        size_t maxEntries = 0;
        size_t maxBytes = 0;
        std::list<std::wstring> lru; // front = most recently used
        struct Node {
            std::shared_ptr<const CachedImage> image;
            std::list<std::wstring>::iterator lruIt;
            uint64_t lastWriteTime = 0;
            bool tracksWriteTime = false;
        };
        std::unordered_map<std::wstring, Node> map;
        size_t approxBytes = 0;

        bool GetPtr(
            const std::wstring& key,
            bool checkWriteTime,
            uint64_t expectedWriteTime,
            std::shared_ptr<const CachedImage>& out);
        void Put(
            const std::wstring& key,
            CachedImage img,
            bool tracksWriteTime = false,
            uint64_t lastWriteTime = 0);
        void Erase(const std::wstring& key);
        void EvictToLimits();
        void Clear();
    };

    struct FolderIconEntry {
        bool hasCustomIcon = false;
        std::list<std::wstring>::iterator lruIt;
    };

    struct NegativeEntry {
        ULONGLONG expireTick = 0;
        uint64_t lastWriteTime = 0;
        bool tracksWriteTime = false;
        bool isThumbnail = false;
        std::list<std::wstring>::iterator lruIt;
    };

    struct LoadRequest {
        std::wstring key;
        std::wstring path;
        std::wstring lowerExt;
        bool isDirectory = false;
        bool isThumbnail = false;
        bool tracksWriteTime = false;
        uint64_t lastWriteTime = 0;
        int sizePx = 48;
        HWND notifyHwnd = nullptr;
        uint64_t epoch = 0;
        uint64_t thumbEpoch = 0;
    };

    void StartWorker();
    void StopWorker();
    void WorkerThreadProc();

    static size_t ComputeIconMaxBytes(size_t maxIcons);
    static size_t ComputeThumbMaxBytes(size_t maxThumbs);

    static bool LoadImagePixels(
        const std::wstring& path,
        int sizePx,
        bool tryThumbnail,
        CachedImage& outImg);
    static bool HBitmapToPremultipliedBgra(HBITMAP hbm, bool allowOpaqueAlphaFix, CachedImage& outImg);
    static bool HIconToPremultipliedBgra(HICON hicon, int sizePx, CachedImage& outImg);
    static bool CheckFolderHasCustomIcon(const std::wstring& dirPath);
    static bool DownscaleImageIfNeeded(CachedImage& img, int maxSizePx);

    bool ResolveFolderHasCustomIcon(const std::wstring& normLowerDir);
    bool IsNegativelyCachedLocked(
        const std::wstring& key,
        bool checkWriteTime,
        uint64_t expectedWriteTime);
    void RecordNegativeLocked(
        const std::wstring& key,
        bool isThumbnail,
        bool tracksWriteTime,
        uint64_t lastWriteTime);
    void EraseNegativeLocked(const std::wstring& key);
    void ClearThumbnailNegativesLocked();

    mutable std::mutex mutex_;
    bool thumbnailsEnabled_ = true;
    uint64_t epoch_ = 1;
    uint64_t thumbEpoch_ = 1;
    uint64_t folderCacheEpoch_ = 1;
    CacheBucket iconCache_;
    CacheBucket thumbCache_;
    std::list<std::wstring> folderCustomIconLru_; // front = MRU
    std::unordered_map<std::wstring, FolderIconEntry> folderCustomIconCache_;
    std::list<std::wstring> negativeLru_; // front = MRU
    std::unordered_map<std::wstring, NegativeEntry> negativeCache_;
    std::unordered_set<std::wstring> pendingKeys_;
    std::deque<LoadRequest> queue_;
    std::condition_variable cv_;
    std::thread worker_;
    bool stopping_ = false;
    uint64_t nextGeneration_ = 1;
};

} // namespace dbl::fs
