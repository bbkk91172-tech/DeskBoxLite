#include "fs/IconCache.h"

#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwctype>

#include "fs/FileOperations.h"

namespace dbl::fs {
namespace {

std::wstring ToLowerCopy(std::wstring s) {
    for (wchar_t& ch : s) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return s;
}

void EnsurePremultipliedBgra(
    std::vector<uint8_t>& bgra,
    int width,
    int height,
    bool allowOpaqueAlphaFix) {
    if (width <= 0 || height <= 0) {
        return;
    }
    const size_t pixelCount = static_cast<size_t>(width) * static_cast<size_t>(height);
    if (bgra.size() < pixelCount * 4) {
        return;
    }

    bool anyNonZeroAlpha = false;
    bool anyNonZeroRgb = false;
    bool needsPremultiply = false;
    for (size_t i = 0; i < pixelCount; ++i) {
        const uint8_t b = bgra[i * 4 + 0];
        const uint8_t g = bgra[i * 4 + 1];
        const uint8_t r = bgra[i * 4 + 2];
        const uint8_t a = bgra[i * 4 + 3];
        if (b != 0 || g != 0 || r != 0) {
            anyNonZeroRgb = true;
        }
        if (a != 0) {
            anyNonZeroAlpha = true;
            if (b > a || g > a || r > a) {
                needsPremultiply = true;
            }
        }
    }

    // Preserve truly transparent PNGs/bitmaps (all-zero alpha).
    // Only apply legacy opaque-alpha fix when explicitly allowed for non-thumbnail icons
    // that carry visible RGB data with an uninitialized zero alpha channel.
    if (!anyNonZeroAlpha) {
        if (allowOpaqueAlphaFix && anyNonZeroRgb) {
            for (size_t i = 0; i < pixelCount; ++i) {
                bgra[i * 4 + 3] = 255;
            }
        }
        return;
    }

    if (needsPremultiply) {
        for (size_t i = 0; i < pixelCount; ++i) {
            const uint8_t a = bgra[i * 4 + 3];
            if (a == 0) {
                bgra[i * 4 + 0] = 0;
                bgra[i * 4 + 1] = 0;
                bgra[i * 4 + 2] = 0;
            } else if (a < 255) {
                bgra[i * 4 + 0] = static_cast<uint8_t>((bgra[i * 4 + 0] * a + 127) / 255);
                bgra[i * 4 + 1] = static_cast<uint8_t>((bgra[i * 4 + 1] * a + 127) / 255);
                bgra[i * 4 + 2] = static_cast<uint8_t>((bgra[i * 4 + 2] * a + 127) / 255);
            }
        }
    }
}

// Area/box resampling for premultiplied 32-bit BGRA images.
// Produces crisp, alias-free downscales across any ratio while preserving premultiplied alpha.
std::vector<uint8_t> BoxDownscalePremultipliedBgra(
    const std::vector<uint8_t>& src,
    int srcW,
    int srcH,
    int dstW,
    int dstH) {
    std::vector<uint8_t> dst(static_cast<size_t>(dstW) * static_cast<size_t>(dstH) * 4, 0);
    const double scaleX = static_cast<double>(srcW) / static_cast<double>(dstW);
    const double scaleY = static_cast<double>(srcH) / static_cast<double>(dstH);

    for (int dy = 0; dy < dstH; ++dy) {
        const double sy0 = dy * scaleY;
        const double sy1 = std::min(static_cast<double>(srcH), (dy + 1) * scaleY);
        const int iy0 = static_cast<int>(std::floor(sy0));
        const int iy1 = std::min(srcH, static_cast<int>(std::ceil(sy1)));

        for (int dx = 0; dx < dstW; ++dx) {
            const double sx0 = dx * scaleX;
            const double sx1 = std::min(static_cast<double>(srcW), (dx + 1) * scaleX);
            const int ix0 = static_cast<int>(std::floor(sx0));
            const int ix1 = std::min(srcW, static_cast<int>(std::ceil(sx1)));

            double sumB = 0.0;
            double sumG = 0.0;
            double sumR = 0.0;
            double sumA = 0.0;
            double weightSum = 0.0;

            for (int sy = iy0; sy < iy1; ++sy) {
                const double wy = std::min(sy1, static_cast<double>(sy + 1)) -
                                  std::max(sy0, static_cast<double>(sy));
                if (wy <= 0.0) continue;
                const size_t rowOffset = static_cast<size_t>(sy) * static_cast<size_t>(srcW) * 4;

                for (int sx = ix0; sx < ix1; ++sx) {
                    const double wx = std::min(sx1, static_cast<double>(sx + 1)) -
                                      std::max(sx0, static_cast<double>(sx));
                    if (wx <= 0.0) continue;
                    const double w = wx * wy;
                    const size_t idx = rowOffset + static_cast<size_t>(sx) * 4;
                    sumB += src[idx + 0] * w;
                    sumG += src[idx + 1] * w;
                    sumR += src[idx + 2] * w;
                    sumA += src[idx + 3] * w;
                    weightSum += w;
                }
            }

            const size_t dstIdx = (static_cast<size_t>(dy) * static_cast<size_t>(dstW) +
                                   static_cast<size_t>(dx)) * 4;
            if (weightSum > 0.0) {
                const uint8_t outA = static_cast<uint8_t>(std::clamp(std::lround(sumA / weightSum), 0L, 255L));
                const uint8_t outB = static_cast<uint8_t>(std::clamp(std::lround(sumB / weightSum), 0L, static_cast<long>(outA)));
                const uint8_t outG = static_cast<uint8_t>(std::clamp(std::lround(sumG / weightSum), 0L, static_cast<long>(outA)));
                const uint8_t outR = static_cast<uint8_t>(std::clamp(std::lround(sumR / weightSum), 0L, static_cast<long>(outA)));
                dst[dstIdx + 0] = outB;
                dst[dstIdx + 1] = outG;
                dst[dstIdx + 2] = outR;
                dst[dstIdx + 3] = outA;
            }
        }
    }

    return dst;
}

} // namespace

size_t IconCache::ComputeIconMaxBytes(size_t maxIcons) {
    return std::clamp<size_t>(maxIcons * 64 * 1024, kMinIconMaxBytes, kMaxIconMaxBytes);
}

size_t IconCache::ComputeThumbMaxBytes(size_t maxThumbs) {
    return std::clamp<size_t>(maxThumbs * 256 * 1024, kMinThumbMaxBytes, kMaxThumbMaxBytes);
}

bool IconCache::CacheBucket::GetPtr(
    const std::wstring& key,
    bool checkWriteTime,
    uint64_t expectedWriteTime,
    std::shared_ptr<const CachedImage>& out) {
    auto it = map.find(key);
    if (it == map.end() || !it->second.image) {
        return false;
    }
    if (checkWriteTime && it->second.tracksWriteTime && it->second.lastWriteTime != expectedWriteTime) {
        Erase(key);
        return false;
    }
    // Move to front (most recently used).
    lru.splice(lru.begin(), lru, it->second.lruIt);
    out = it->second.image;
    return true;
}

void IconCache::CacheBucket::Erase(const std::wstring& key) {
    auto it = map.find(key);
    if (it == map.end()) {
        return;
    }
    if (it->second.image) {
        const size_t oldBytes = it->second.image->bgra.size();
        approxBytes = (approxBytes >= oldBytes) ? (approxBytes - oldBytes) : 0;
    }
    lru.erase(it->second.lruIt);
    map.erase(it);
}

void IconCache::CacheBucket::EvictToLimits() {
    while (!lru.empty()) {
        const bool overEntries = (maxEntries > 0 && map.size() > maxEntries);
        const bool overBytes = (maxBytes > 0 && approxBytes > maxBytes);
        if (!overEntries && !overBytes) {
            break;
        }
        const std::wstring oldestKey = lru.back();
        lru.pop_back();
        auto oldIt = map.find(oldestKey);
        if (oldIt != map.end()) {
            if (oldIt->second.image) {
                const size_t oldBytes = oldIt->second.image->bgra.size();
                approxBytes = (approxBytes >= oldBytes) ? (approxBytes - oldBytes) : 0;
            }
            map.erase(oldIt);
        }
    }
}

void IconCache::CacheBucket::Put(
    const std::wstring& key,
    CachedImage img,
    bool tracksWriteTime,
    uint64_t lastWriteTime) {
    const size_t addedBytes = img.bgra.size();
    auto shared = std::make_shared<CachedImage>(std::move(img));

    auto it = map.find(key);
    if (it != map.end()) {
        if (it->second.image) {
            const size_t oldBytes = it->second.image->bgra.size();
            approxBytes = (approxBytes >= oldBytes) ? (approxBytes - oldBytes) : 0;
        }
        it->second.image = std::move(shared);
        it->second.tracksWriteTime = tracksWriteTime;
        it->second.lastWriteTime = lastWriteTime;
        approxBytes += addedBytes;
        lru.splice(lru.begin(), lru, it->second.lruIt);
        EvictToLimits();
        return;
    }

    while (!lru.empty()) {
        const bool wouldExceedEntries = (maxEntries > 0 && map.size() >= maxEntries);
        const bool wouldExceedBytes = (maxBytes > 0 && (approxBytes + addedBytes) > maxBytes);
        if (!wouldExceedEntries && !wouldExceedBytes) {
            break;
        }
        const std::wstring oldestKey = lru.back();
        lru.pop_back();
        auto oldIt = map.find(oldestKey);
        if (oldIt != map.end()) {
            if (oldIt->second.image) {
                const size_t oldBytes = oldIt->second.image->bgra.size();
                approxBytes = (approxBytes >= oldBytes) ? (approxBytes - oldBytes) : 0;
            }
            map.erase(oldIt);
        }
    }

    lru.push_front(key);
    Node node;
    node.image = std::move(shared);
    node.lruIt = lru.begin();
    node.tracksWriteTime = tracksWriteTime;
    node.lastWriteTime = lastWriteTime;
    map.emplace(key, std::move(node));
    approxBytes += addedBytes;
}

void IconCache::CacheBucket::Clear() {
    std::unordered_map<std::wstring, Node>().swap(map);
    std::list<std::wstring>().swap(lru);
    approxBytes = 0;
}

IconCache::IconCache() {
    iconCache_.maxEntries = kMaxIconEntries;
    iconCache_.maxBytes = ComputeIconMaxBytes(kMaxIconEntries);
    thumbCache_.maxEntries = kMaxThumbEntries;
    thumbCache_.maxBytes = ComputeThumbMaxBytes(kMaxThumbEntries);
    StartWorker();
}

IconCache::~IconCache() {
    StopWorker();
}

void IconCache::StartWorker() {
    worker_ = std::thread(&IconCache::WorkerThreadProc, this);
}

void IconCache::StopWorker() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
        ++epoch_;
        ++thumbEpoch_;
        ++folderCacheEpoch_;
        queue_.clear();
        pendingKeys_.clear();
    }
    cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

bool IconCache::IsImageExtension(const std::wstring& lowerExt) {
    return lowerExt == L".png" ||
           lowerExt == L".jpg" ||
           lowerExt == L".jpeg" ||
           lowerExt == L".bmp" ||
           lowerExt == L".webp" ||
           lowerExt == L".gif";
}

bool IconCache::IsPerPathIconExtension(const std::wstring& lowerExt) {
    return lowerExt == L".exe" ||
           lowerExt == L".lnk" ||
           lowerExt == L".ico" ||
           lowerExt == L".url";
}

std::wstring IconCache::BuildCacheKey(
    const FileEntry& entry,
    int sizePx,
    bool isThumbnail,
    bool customFolderIcon) {
    const int clampedSize = std::clamp(sizePx, 16, isThumbnail ? kMaxThumbSizePx : 256);
    std::wstring sizeSuffix = L"@" + std::to_wstring(clampedSize);

    if (entry.isDirectory) {
        if (customFolderIcon) {
            return L"dir:" + ToLowerCopy(NormalizePath(entry.fullPath)) + sizeSuffix;
        }
        return L"<DIR>" + sizeSuffix;
    }

    const std::wstring ext = ToLowerCopy(entry.extension);
    if (isThumbnail && IsImageExtension(ext)) {
        return L"thumb:" + ToLowerCopy(NormalizePath(entry.fullPath)) + sizeSuffix;
    }
    if (IsPerPathIconExtension(ext)) {
        return L"path:" + ToLowerCopy(NormalizePath(entry.fullPath)) + sizeSuffix;
    }
    if (ext.empty()) {
        return L"<NOEXT>" + sizeSuffix;
    }
    return L"ext:" + ext + sizeSuffix;
}

bool IconCache::ResolveFolderHasCustomIcon(const std::wstring& normLowerDir) {
    uint64_t seenFolderEpoch = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = folderCustomIconCache_.find(normLowerDir);
        if (it != folderCustomIconCache_.end()) {
            folderCustomIconLru_.splice(
                folderCustomIconLru_.begin(), folderCustomIconLru_, it->second.lruIt);
            return it->second.hasCustomIcon;
        }
        seenFolderEpoch = folderCacheEpoch_;
    }

    // Perform desktop.ini disk I/O outside mutex_ so the UI never stalls on disk.
    const bool hasCustom = CheckFolderHasCustomIcon(normLowerDir);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (folderCacheEpoch_ == seenFolderEpoch) {
            auto it = folderCustomIconCache_.find(normLowerDir);
            if (it != folderCustomIconCache_.end()) {
                it->second.hasCustomIcon = hasCustom;
                folderCustomIconLru_.splice(
                    folderCustomIconLru_.begin(), folderCustomIconLru_, it->second.lruIt);
            } else {
                while (folderCustomIconCache_.size() >= kMaxFolderCustomIconEntries &&
                       !folderCustomIconLru_.empty()) {
                    const std::wstring& oldest = folderCustomIconLru_.back();
                    folderCustomIconCache_.erase(oldest);
                    folderCustomIconLru_.pop_back();
                }
                folderCustomIconLru_.push_front(normLowerDir);
                folderCustomIconCache_.emplace(
                    normLowerDir,
                    FolderIconEntry{hasCustom, folderCustomIconLru_.begin()});
            }
        }
    }

    return hasCustom;
}

bool IconCache::IsNegativelyCachedLocked(
    const std::wstring& key,
    bool checkWriteTime,
    uint64_t expectedWriteTime) {
    auto it = negativeCache_.find(key);
    if (it == negativeCache_.end()) {
        return false;
    }
    const ULONGLONG now = GetTickCount64();
    const bool expired = (now >= it->second.expireTick);
    const bool staleWriteTime = (checkWriteTime && it->second.tracksWriteTime &&
                                 it->second.lastWriteTime != expectedWriteTime);
    if (expired || staleWriteTime) {
        negativeLru_.erase(it->second.lruIt);
        negativeCache_.erase(it);
        return false;
    }
    negativeLru_.splice(negativeLru_.begin(), negativeLru_, it->second.lruIt);
    return true;
}

void IconCache::RecordNegativeLocked(
    const std::wstring& key,
    bool isThumbnail,
    bool tracksWriteTime,
    uint64_t lastWriteTime) {
    const ULONGLONG expireTick = GetTickCount64() + kNegativeCacheTtlMs;
    auto it = negativeCache_.find(key);
    if (it != negativeCache_.end()) {
        it->second.expireTick = expireTick;
        it->second.lastWriteTime = lastWriteTime;
        it->second.tracksWriteTime = tracksWriteTime;
        it->second.isThumbnail = isThumbnail;
        negativeLru_.splice(negativeLru_.begin(), negativeLru_, it->second.lruIt);
        return;
    }
    while (negativeCache_.size() >= kMaxNegativeEntries && !negativeLru_.empty()) {
        const std::wstring& oldest = negativeLru_.back();
        negativeCache_.erase(oldest);
        negativeLru_.pop_back();
    }
    negativeLru_.push_front(key);
    negativeCache_.emplace(
        key,
        NegativeEntry{expireTick, lastWriteTime, tracksWriteTime, isThumbnail, negativeLru_.begin()});
}

void IconCache::EraseNegativeLocked(const std::wstring& key) {
    auto it = negativeCache_.find(key);
    if (it != negativeCache_.end()) {
        negativeLru_.erase(it->second.lruIt);
        negativeCache_.erase(it);
    }
}

void IconCache::ClearThumbnailNegativesLocked() {
    for (auto it = negativeCache_.begin(); it != negativeCache_.end();) {
        if (it->second.isThumbnail) {
            negativeLru_.erase(it->second.lruIt);
            it = negativeCache_.erase(it);
        } else {
            ++it;
        }
    }
}

bool IconCache::TryGetImage(const FileEntry& entry, int sizePx, CachedImage& outImg) {
    std::shared_ptr<const CachedImage> ptr;
    std::wstring key;
    if (!TryGetImagePtr(entry, sizePx, ptr, key) || !ptr) {
        return false;
    }
    outImg = *ptr;
    return true;
}

bool IconCache::TryGetImagePtr(
    const FileEntry& entry,
    int sizePx,
    std::shared_ptr<const CachedImage>& outImg,
    std::wstring& outKey) {
    const std::wstring lowerExt = ToLowerCopy(entry.extension);
    bool customFolder = false;
    if (entry.isDirectory) {
        const std::wstring normLower = ToLowerCopy(NormalizePath(entry.fullPath));
        customFolder = ResolveFolderHasCustomIcon(normLower);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const bool isThumb = thumbnailsEnabled_ && !entry.isDirectory && IsImageExtension(lowerExt) && sizePx >= 32;
    const bool tracksWriteTime = !entry.isDirectory && (isThumb || IsPerPathIconExtension(lowerExt));
    outKey = BuildCacheKey(entry, sizePx, isThumb, customFolder);
    if (isThumb) {
        return thumbCache_.GetPtr(outKey, tracksWriteTime, entry.lastWriteTime, outImg);
    }
    return iconCache_.GetPtr(outKey, tracksWriteTime, entry.lastWriteTime, outImg);
}

void IconCache::RequestImage(const FileEntry& entry, int sizePx, HWND notifyHwnd) {
    const std::wstring lowerExt = ToLowerCopy(entry.extension);
    bool customFolder = false;
    if (entry.isDirectory) {
        const std::wstring normLower = ToLowerCopy(NormalizePath(entry.fullPath));
        customFolder = ResolveFolderHasCustomIcon(normLower);
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) {
        return;
    }

    const bool isThumb = thumbnailsEnabled_ && !entry.isDirectory && IsImageExtension(lowerExt) && sizePx >= 32;
    const bool tracksWriteTime = !entry.isDirectory && (isThumb || IsPerPathIconExtension(lowerExt));
    std::wstring key = BuildCacheKey(entry, sizePx, isThumb, customFolder);

    CacheBucket& bucket = isThumb ? thumbCache_ : iconCache_;
    auto it = bucket.map.find(key);
    if (it != bucket.map.end()) {
        if (!tracksWriteTime || !it->second.tracksWriteTime || it->second.lastWriteTime == entry.lastWriteTime) {
            return;
        }
        bucket.Erase(key);
    }

    if (IsNegativelyCachedLocked(key, tracksWriteTime, entry.lastWriteTime)) {
        return;
    }

    if (pendingKeys_.find(key) != pendingKeys_.end()) {
        return;
    }

    const int clampedSize = std::clamp(sizePx, 16, isThumb ? kMaxThumbSizePx : 256);
    pendingKeys_.insert(key);
    queue_.push_back(LoadRequest{
        std::move(key),
        NormalizePath(entry.fullPath),
        lowerExt,
        entry.isDirectory,
        isThumb,
        tracksWriteTime,
        entry.lastWriteTime,
        clampedSize,
        notifyHwnd,
        epoch_,
        thumbEpoch_,
    });
    cv_.notify_one();
}

void IconCache::InvalidateFolderIconCache(const std::wstring& dirPath) {
    std::lock_guard<std::mutex> lock(mutex_);
    ++folderCacheEpoch_;
    if (dirPath.empty()) {
        std::unordered_map<std::wstring, FolderIconEntry>().swap(folderCustomIconCache_);
        std::list<std::wstring>().swap(folderCustomIconLru_);
        return;
    }
    const std::wstring normLower = ToLowerCopy(NormalizePath(dirPath));
    auto it = folderCustomIconCache_.find(normLower);
    if (it != folderCustomIconCache_.end()) {
        folderCustomIconLru_.erase(it->second.lruIt);
        folderCustomIconCache_.erase(it);
    }
    const std::wstring prefix = L"dir:" + normLower + L"@";
    std::vector<std::wstring> keysToErase;
    for (const auto& kv : iconCache_.map) {
        if (kv.first.rfind(prefix, 0) == 0) {
            keysToErase.push_back(kv.first);
        }
    }
    for (const auto& key : keysToErase) {
        iconCache_.Erase(key);
    }
    for (auto nit = negativeCache_.begin(); nit != negativeCache_.end();) {
        if (nit->first.rfind(prefix, 0) == 0) {
            negativeLru_.erase(nit->second.lruIt);
            nit = negativeCache_.erase(nit);
        } else {
            ++nit;
        }
    }
}

void IconCache::SetThumbnailsEnabled(bool enabled) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (thumbnailsEnabled_ != enabled) {
        thumbnailsEnabled_ = enabled;
        if (!enabled) {
            ++thumbEpoch_;
            thumbCache_.Clear();
            ClearThumbnailNegativesLocked();
            for (auto it = queue_.begin(); it != queue_.end();) {
                if (it->isThumbnail) {
                    pendingKeys_.erase(it->key);
                    it = queue_.erase(it);
                } else {
                    ++it;
                }
            }
        } else {
            thumbCache_.Clear();
            ClearThumbnailNegativesLocked();
        }
    }
}

void IconCache::SetCacheLimits(size_t maxIcons, size_t maxThumbs) {
    std::lock_guard<std::mutex> lock(mutex_);
    iconCache_.maxEntries = std::max<size_t>(16, maxIcons);
    iconCache_.maxBytes = ComputeIconMaxBytes(iconCache_.maxEntries);
    thumbCache_.maxEntries = std::max<size_t>(8, maxThumbs);
    thumbCache_.maxBytes = ComputeThumbMaxBytes(thumbCache_.maxEntries);
    iconCache_.EvictToLimits();
    thumbCache_.EvictToLimits();
}

void IconCache::TrimThumbnails() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++thumbEpoch_;
    thumbCache_.Clear();
    ClearThumbnailNegativesLocked();
    for (auto it = queue_.begin(); it != queue_.end();) {
        if (it->isThumbnail) {
            pendingKeys_.erase(it->key);
            it = queue_.erase(it);
        } else {
            ++it;
        }
    }
}

void IconCache::ClearAll() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++epoch_;
    ++thumbEpoch_;
    ++folderCacheEpoch_;
    iconCache_.Clear();
    thumbCache_.Clear();
    std::unordered_map<std::wstring, FolderIconEntry>().swap(folderCustomIconCache_);
    std::list<std::wstring>().swap(folderCustomIconLru_);
    std::unordered_map<std::wstring, NegativeEntry>().swap(negativeCache_);
    std::list<std::wstring>().swap(negativeLru_);
    queue_.clear();
    pendingKeys_.clear();
}

IconCache::LruStats IconCache::GetStats() const {
    std::lock_guard<std::mutex> lock(mutex_);
    LruStats stats;
    stats.iconCount = iconCache_.map.size();
    stats.thumbCount = thumbCache_.map.size();
    stats.approxBytes = iconCache_.approxBytes + thumbCache_.approxBytes;
    return stats;
}

bool IconCache::CheckFolderHasCustomIcon(const std::wstring& dirPath) {
    std::wstring ini = dirPath;
    if (!ini.empty() && ini.back() != L'\\') {
        ini.push_back(L'\\');
    }
    ini.append(L"desktop.ini");
    return GetFileAttributesW(ini.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool IconCache::DownscaleImageIfNeeded(CachedImage& img, int maxSizePx) {
    if (maxSizePx <= 0 || img.width <= 0 || img.height <= 0 || img.bgra.empty()) {
        return false;
    }
    if (img.width <= maxSizePx && img.height <= maxSizePx) {
        return true;
    }

    const double scale = std::min(
        static_cast<double>(maxSizePx) / static_cast<double>(img.width),
        static_cast<double>(maxSizePx) / static_cast<double>(img.height));
    const int dstW = std::max(1, static_cast<int>(std::lround(img.width * scale)));
    const int dstH = std::max(1, static_cast<int>(std::lround(img.height * scale)));
    if (dstW >= img.width && dstH >= img.height) {
        return true;
    }

    img.bgra = BoxDownscalePremultipliedBgra(img.bgra, img.width, img.height, dstW, dstH);
    img.width = dstW;
    img.height = dstH;
    return true;
}

bool IconCache::HBitmapToPremultipliedBgra(
    HBITMAP hbm,
    bool allowOpaqueAlphaFix,
    CachedImage& outImg) {
    if (!hbm) {
        return false;
    }

    BITMAP bm{};
    if (GetObjectW(hbm, sizeof(bm), &bm) == 0 || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        return false;
    }

    const int w = bm.bmWidth;
    const int h = bm.bmHeight;

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h; // top-down DIB
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    std::vector<uint8_t> pixels(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
    HDC hdc = GetDC(nullptr);
    if (!hdc) {
        return false;
    }
    const int lines = GetDIBits(hdc, hbm, 0, static_cast<UINT>(h), pixels.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);

    if (lines != h) {
        return false;
    }

    EnsurePremultipliedBgra(pixels, w, h, allowOpaqueAlphaFix);

    outImg.width = w;
    outImg.height = h;
    outImg.bgra = std::move(pixels);
    return true;
}

bool IconCache::HIconToPremultipliedBgra(HICON hicon, int sizePx, CachedImage& outImg) {
    if (!hicon || sizePx <= 0) {
        return false;
    }

    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = sizePx;
    bi.bmiHeader.biHeight = -sizePx;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    HDC screenDc = GetDC(nullptr);
    if (!screenDc) {
        return false;
    }
    HDC memDc = CreateCompatibleDC(screenDc);
    HBITMAP hbm = CreateDIBSection(screenDc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, screenDc);

    if (!memDc || !hbm || !bits) {
        if (hbm) DeleteObject(hbm);
        if (memDc) DeleteDC(memDc);
        return false;
    }

    HGDIOBJ oldObj = SelectObject(memDc, hbm);
    std::memset(bits, 0, static_cast<size_t>(sizePx) * static_cast<size_t>(sizePx) * 4);
    DrawIconEx(memDc, 0, 0, hicon, sizePx, sizePx, 0, nullptr, DI_NORMAL);
    SelectObject(memDc, oldObj);

    std::vector<uint8_t> pixels(static_cast<size_t>(sizePx) * static_cast<size_t>(sizePx) * 4);
    std::memcpy(pixels.data(), bits, pixels.size());

    DeleteObject(hbm);
    DeleteDC(memDc);

    EnsurePremultipliedBgra(pixels, sizePx, sizePx, /*allowOpaqueAlphaFix=*/true);

    outImg.width = sizePx;
    outImg.height = sizePx;
    outImg.bgra = std::move(pixels);
    return true;
}

bool IconCache::LoadImagePixels(
    const std::wstring& path,
    int sizePx,
    bool tryThumbnail,
    CachedImage& outImg) {
    if (path.empty() || sizePx <= 0) {
        return false;
    }

    // Primary path: IShellItemImageFactory (works great for HiDPI icons & thumbnails).
    IShellItemImageFactory* factory = nullptr;
    HRESULT hr = SHCreateItemFromParsingName(
        path.c_str(),
        nullptr,
        IID_IShellItemImageFactory,
        reinterpret_cast<void**>(&factory));
    if (SUCCEEDED(hr) && factory) {
        SIZE sz{sizePx, sizePx};
        HBITMAP hbm = nullptr;
        bool gotThumbnail = false;
        if (tryThumbnail) {
            hr = factory->GetImage(sz, SIIGBF_THUMBNAILONLY | SIIGBF_RESIZETOFIT, &hbm);
            if (SUCCEEDED(hr) && hbm) {
                gotThumbnail = true;
            } else {
                hr = factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbm);
            }
        } else {
            hr = factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbm);
        }
        factory->Release();

        if (SUCCEEDED(hr) && hbm) {
            // Preserve all-zero alpha strictly for thumbnail images (e.g. transparent PNGs).
            const bool ok = HBitmapToPremultipliedBgra(hbm, /*allowOpaqueAlphaFix=*/!gotThumbnail, outImg);
            DeleteObject(hbm);
            if (ok && DownscaleImageIfNeeded(outImg, sizePx)) {
                return true;
            }
        }
    }

    // Fallback path: SHGetFileInfoW.
    SHFILEINFOW sfi{};
    const UINT flags = SHGFI_ICON | ((sizePx <= 20) ? SHGFI_SMALLICON : SHGFI_LARGEICON);
    if (SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), flags) && sfi.hIcon) {
        const bool ok = HIconToPremultipliedBgra(sfi.hIcon, sizePx, outImg);
        DestroyIcon(sfi.hIcon);
        if (ok && DownscaleImageIfNeeded(outImg, sizePx)) {
            return true;
        }
    }

    return false;
}

void IconCache::WorkerThreadProc() {
    HRESULT coHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const bool shouldUninit = (coHr == S_OK || coHr == S_FALSE);

    while (true) {
        LoadRequest req;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            cv_.wait(lock, [this]() { return stopping_ || !queue_.empty(); });
            if (stopping_) {
                break;
            }
            req = std::move(queue_.front());
            queue_.pop_front();
        }

        CachedImage img;
        const bool loaded = LoadImagePixels(req.path, req.sizePx, req.isThumbnail, img);

        bool shouldNotify = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const bool stale = stopping_ ||
                               (req.epoch != epoch_) ||
                               (req.isThumbnail && req.thumbEpoch != thumbEpoch_);
            if (stale) {
                // Do not touch pendingKeys_ for a newer epoch that may have re-queued this key.
                continue;
            }

            pendingKeys_.erase(req.key);
            if (loaded) {
                EraseNegativeLocked(req.key);
                img.generation = nextGeneration_++;
                if (req.isThumbnail) {
                    thumbCache_.Put(req.key, std::move(img), req.tracksWriteTime, req.lastWriteTime);
                } else {
                    iconCache_.Put(req.key, std::move(img), req.tracksWriteTime, req.lastWriteTime);
                }
                shouldNotify = (req.notifyHwnd != nullptr);
            } else {
                RecordNegativeLocked(req.key, req.isThumbnail, req.tracksWriteTime, req.lastWriteTime);
            }
        }

        if (shouldNotify && IsWindow(req.notifyHwnd)) {
            PostMessageW(req.notifyHwnd, WM_APP_ICON_READY, 0, 0);
        }
    }

    if (shouldUninit) {
        CoUninitialize();
    }
}

} // namespace dbl::fs
