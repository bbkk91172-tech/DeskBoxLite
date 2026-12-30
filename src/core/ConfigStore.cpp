#include "core/ConfigStore.h"

#include "core/JsonUtil.h"

#include <algorithm>
#include <cstdint>

namespace dbl {

namespace {

std::wstring JoinPath(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) return name;
    if (dir.back() == L'\\' || dir.back() == L'/') {
        return dir + name;
    }
    return dir + L"\\" + name;
}

bool EnsureDirectoriesRecursive(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) {
        return true;
    }

    // Create parent directory first
    const size_t sep = path.find_last_of(L"\\/");
    if (sep != std::wstring::npos && sep > 0) {
        // Avoid recursing on drive root like "C:"
        if (!(sep == 2 && path[1] == L':')) {
            EnsureDirectoriesRecursive(path.substr(0, sep));
        }
    }

    if (CreateDirectoryW(path.c_str(), nullptr)) {
        return true;
    }
    const DWORD err = GetLastError();
    if (err == ERROR_ALREADY_EXISTS) {
        const DWORD existing = GetFileAttributesW(path.c_str());
        return existing != INVALID_FILE_ATTRIBUTES && (existing & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    return false;
}

void BackupCorruptFile(const std::wstring& path) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t suffix[64]{};
    swprintf_s(suffix, L".corrupt.%04u%02u%02u_%02u%02u%02u.bak",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    CopyFileW(path.c_str(), (path + suffix).c_str(), FALSE);
}

// Enum <-> string conversion helpers
std::string ToStr(LayerMode v) {
    switch (v) {
        case LayerMode::QuickReveal: return "QuickReveal";
        case LayerMode::DynamicDesktop:
        default: return "DynamicDesktop";
    }
}
LayerMode ParseLayerMode(const std::string& s) {
    if (s == "QuickReveal") return LayerMode::QuickReveal;
    return LayerMode::DynamicDesktop;
}

std::string ToStr(AnimationEffect v) {
    switch (v) {
        case AnimationEffect::SlideFade: return "SlideFade";
        case AnimationEffect::Fade: return "Fade";
        case AnimationEffect::None: return "None";
        case AnimationEffect::ScreenEdgeSlide:
        default: return "ScreenEdgeSlide";
    }
}
AnimationEffect ParseAnimationEffect(const std::string& s) {
    if (s == "SlideFade") return AnimationEffect::SlideFade;
    if (s == "Fade") return AnimationEffect::Fade;
    if (s == "None") return AnimationEffect::None;
    return AnimationEffect::ScreenEdgeSlide;
}

std::string ToStr(SlideDirection v) {
    switch (v) {
        case SlideDirection::Left: return "Left";
        case SlideDirection::Up: return "Up";
        case SlideDirection::Down: return "Down";
        case SlideDirection::Auto: return "Auto";
        case SlideDirection::Right:
        default: return "Right";
    }
}
SlideDirection ParseSlideDirection(const std::string& s) {
    if (s == "Left") return SlideDirection::Left;
    if (s == "Up") return SlideDirection::Up;
    if (s == "Down") return SlideDirection::Down;
    if (s == "Auto") return SlideDirection::Auto;
    return SlideDirection::Right;
}

std::string ToStr(AnimationSpeed v) {
    switch (v) {
        case AnimationSpeed::Fast: return "Fast";
        case AnimationSpeed::Standard: return "Standard";
        case AnimationSpeed::Relaxed:
        default: return "Relaxed";
    }
}
AnimationSpeed ParseAnimationSpeed(const std::string& s) {
    if (s == "Fast") return AnimationSpeed::Fast;
    if (s == "Standard") return AnimationSpeed::Standard;
    return AnimationSpeed::Relaxed;
}

std::string ToStr(BackdropMaterial v) {
    switch (v) {
        case BackdropMaterial::MicaAlt: return "MicaAlt";
        case BackdropMaterial::Acrylic: return "Acrylic";
        case BackdropMaterial::Solid: return "Solid";
        case BackdropMaterial::Mica:
        default: return "Mica";
    }
}
BackdropMaterial ParseBackdropMaterial(const std::string& s) {
    if (s == "MicaAlt") return BackdropMaterial::MicaAlt;
    if (s == "Acrylic") return BackdropMaterial::Acrylic;
    if (s == "Solid") return BackdropMaterial::Solid;
    return BackdropMaterial::Mica;
}

std::string ToStr(CornerStyle v) {
    switch (v) {
        case CornerStyle::Small: return "Small";
        case CornerStyle::Square: return "Square";
        case CornerStyle::Round:
        default: return "Round";
    }
}
CornerStyle ParseCornerStyle(const std::string& s) {
    if (s == "Small") return CornerStyle::Small;
    if (s == "Square") return CornerStyle::Square;
    return CornerStyle::Round;
}

std::string ToStr(ThemeMode v) {
    switch (v) {
        case ThemeMode::Light: return "Light";
        case ThemeMode::Dark: return "Dark";
        case ThemeMode::System:
        default: return "System";
    }
}
ThemeMode ParseThemeMode(const std::string& s) {
    if (s == "Light") return ThemeMode::Light;
    if (s == "Dark") return ThemeMode::Dark;
    return ThemeMode::System;
}

std::string ToStr(ViewMode v) {
    switch (v) {
        case ViewMode::List: return "List";
        case ViewMode::IconGrid:
        default: return "IconGrid";
    }
}
ViewMode ParseViewMode(const std::string& s) {
    if (s == "List") return ViewMode::List;
    return ViewMode::IconGrid;
}

std::string ToStr(SortField v) {
    switch (v) {
        case SortField::DateModified: return "DateModified";
        case SortField::Size: return "Size";
        case SortField::Type: return "Type";
        case SortField::Custom: return "Custom";
        case SortField::Name:
        default: return "Name";
    }
}
SortField ParseSortField(const std::string& s) {
    if (s == "DateModified") return SortField::DateModified;
    if (s == "Size") return SortField::Size;
    if (s == "Type") return SortField::Type;
    if (s == "Custom") return SortField::Custom;
    return SortField::Name;
}

std::string ToStr(PerformanceMode v) {
    switch (v) {
        case PerformanceMode::BestExperience: return "BestExperience";
        case PerformanceMode::Balanced: return "Balanced";
        case PerformanceMode::ResourceSaver:
        default: return "ResourceSaver";
    }
}
PerformanceMode ParsePerformanceMode(const std::string& s) {
    if (s == "BestExperience") return PerformanceMode::BestExperience;
    if (s == "Balanced") return PerformanceMode::Balanced;
    return PerformanceMode::ResourceSaver;
}

std::string ToStr(AccentColorMode v) {
    return v == AccentColorMode::Custom ? "Custom" : "System";
}
AccentColorMode ParseAccentColorMode(const std::string& s) {
    return s == "Custom" ? AccentColorMode::Custom : AccentColorMode::System;
}

std::string ToStr(DropAction v) {
    switch (v) {
        case DropAction::Copy: return "Copy";
        case DropAction::Move: return "Move";
        case DropAction::WindowsDefault:
        default: return "WindowsDefault";
    }
}
DropAction ParseDropAction(const std::string& s) {
    if (s == "Copy") return DropAction::Copy;
    if (s == "Move") return DropAction::Move;
    return DropAction::WindowsDefault;
}

std::string ToStr(TrayIconStyle v) {
    switch (v) {
        case TrayIconStyle::Colorful: return "Colorful";
        case TrayIconStyle::MonoLight: return "MonoLight";
        case TrayIconStyle::MonoDark: return "MonoDark";
        case TrayIconStyle::FollowTheme:
        default: return "FollowTheme";
    }
}
TrayIconStyle ParseTrayIconStyle(const std::string& s) {
    if (s == "Colorful") return TrayIconStyle::Colorful;
    if (s == "MonoLight") return TrayIconStyle::MonoLight;
    if (s == "MonoDark") return TrayIconStyle::MonoDark;
    return TrayIconStyle::FollowTheme;
}

uint32_t ParseRgbHex(const std::string& s, uint32_t fallback) {
    uint32_t parsed = 0;
    if (ParseHexColor(Utf8ToWide(s), parsed)) {
        return parsed;
    }
    return fallback & 0xFFFFFFu;
}

} // namespace

ConfigStore::ConfigStore() : dataDir_(GetDataDirectory()) {}

ConfigStore::ConfigStore(std::wstring dataDir) : dataDir_(std::move(dataDir)) {}

std::wstring ConfigStore::GetSettingsPath() const {
    return JoinPath(dataDir_, L"settings.json");
}

std::wstring ConfigStore::GetBoxesPath() const {
    return JoinPath(dataDir_, L"boxes.json");
}

bool ConfigStore::EnsureDataDirectory() const {
    return EnsureDirectoriesRecursive(dataDir_);
}

bool ConfigStore::WriteFileAtomic(const std::wstring& path, const std::string& utf8Content) {
    const std::wstring tmpPath = path + L"." + std::to_wstring(GetCurrentProcessId()) +
                                 L"." + std::to_wstring(GetTickCount64()) + L".tmp";
    HANDLE hFile = CreateFileW(
        tmpPath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    bool ok = true;
    size_t offset = 0;
    while (offset < utf8Content.size()) {
        const DWORD chunk = static_cast<DWORD>(
            std::min<size_t>(utf8Content.size() - offset, 64 * 1024));
        DWORD written = 0;
        if (!WriteFile(hFile, utf8Content.data() + offset, chunk, &written, nullptr) ||
            written != chunk) {
            ok = false;
            break;
        }
        offset += written;
    }

    if (ok) {
        FlushFileBuffers(hFile);
    }
    CloseHandle(hFile);

    if (!ok) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }

    if (!MoveFileExW(tmpPath.c_str(), path.c_str(),
                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmpPath.c_str());
        return false;
    }
    return true;
}

bool ConfigStore::ReadFileUtf8(const std::wstring& path, std::string& outContent) {
    HANDLE hFile = CreateFileW(
        path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return false;
    }

    LARGE_INTEGER fileSize = {};
    if (!GetFileSizeEx(hFile, &fileSize) || fileSize.QuadPart < 0 ||
        fileSize.QuadPart > 16 * 1024 * 1024) {
        CloseHandle(hFile);
        return false;
    }

    outContent.resize(static_cast<size_t>(fileSize.QuadPart));
    size_t offset = 0;
    while (offset < outContent.size()) {
        const DWORD chunk = static_cast<DWORD>(
            std::min<size_t>(outContent.size() - offset, 64 * 1024));
        DWORD bytesRead = 0;
        if (!ReadFile(hFile, outContent.data() + offset, chunk, &bytesRead, nullptr)) {
            CloseHandle(hFile);
            outContent.clear();
            return false;
        }
        if (bytesRead == 0) {
            outContent.resize(offset);
            break;
        }
        offset += bytesRead;
    }
    CloseHandle(hFile);
    return true;
}

AppSettings ConfigStore::LoadSettings() const {
    AppSettings settings;
    std::string content;
    if (!ReadFileUtf8(GetSettingsPath(), content)) {
        return settings;
    }

    JsonValue root;
    if (!ParseJson(content, root) || !root.IsObject()) {
        BackupCorruptFile(GetSettingsPath());
        return settings;
    }

    if (const auto* hk = root.Find("hotkey"); hk && hk->IsObject()) {
        settings.hotkey.modifiers = static_cast<UINT>(hk->GetInt("modifiers", 0));
        settings.hotkey.vk = static_cast<UINT>(hk->GetInt("vk", VK_F7));
    }

    settings.layerMode = ParseLayerMode(root.GetString("layerMode", "DynamicDesktop"));
    settings.dynamicZOrder = root.GetBool("dynamicZOrder", true);
    settings.animEffect = ParseAnimationEffect(root.GetString("animEffect", "ScreenEdgeSlide"));
    settings.slideDirection = ParseSlideDirection(root.GetString("slideDirection", "Right"));
    settings.animSpeed = ParseAnimationSpeed(root.GetString("animSpeed", "Relaxed"));
    settings.material = ParseBackdropMaterial(root.GetString("material", "Mica"));
    settings.cornerStyle = ParseCornerStyle(root.GetString("cornerStyle", "Round"));
    settings.themeMode = ParseThemeMode(root.GetString("themeMode", "System"));

    const int opacity = std::clamp(root.GetInt("backgroundOpacity", 215), 0, 255);
    settings.backgroundOpacity = static_cast<uint8_t>(opacity);
    settings.showBorder = root.GetBool("showBorder", true);
    settings.autoStart = root.GetBool("autoStart", false);
    settings.autoStartSilent = root.GetBool("autoStartSilent", true);
    settings.storageRoot = Utf8ToWide(root.GetString("storageRoot", ""));

    settings.accentColorMode = ParseAccentColorMode(root.GetString("accentColorMode", "System"));
    settings.customAccentColor = ParseRgbHex(root.GetString("customAccentColor", "#0078D4"), 0x0078D4u);
    settings.performanceMode = ParsePerformanceMode(root.GetString("performanceMode", "ResourceSaver"));
    settings.showImageThumbnails = root.GetBool("showImageThumbnails", true);
    settings.showFileExtensions = root.GetBool("showFileExtensions", true);
    settings.openOnSingleClick = root.GetBool("openOnSingleClick", false);
    settings.showHeaderActions = root.GetBool("showHeaderActions", true);
    settings.dropAction = ParseDropAction(root.GetString("dropAction", "WindowsDefault"));
    settings.trayIconStyle = ParseTrayIconStyle(root.GetString("trayIconStyle", "FollowTheme"));
    settings.snapEnabled = root.GetBool("snapEnabled", true);
    settings.snapSpacing = std::clamp(root.GetInt("snapSpacing", 5), 0, 24);
    settings.itemSpacing = std::clamp(root.GetInt("itemSpacing", 2), 0, 24);
    settings.desktopDoubleClickEnabled = root.GetBool("desktopDoubleClickEnabled", false);

    return settings;
}

bool ConfigStore::SaveSettings(const AppSettings& settings) const {
    if (!EnsureDataDirectory()) {
        return false;
    }

    JsonValue hk = JsonValue::MakeObject();
    hk.Set("modifiers", JsonValue(static_cast<int64_t>(settings.hotkey.modifiers)));
    hk.Set("vk", JsonValue(static_cast<int64_t>(settings.hotkey.vk)));

    JsonValue root = JsonValue::MakeObject();
    root.Set("version", JsonValue(1));
    root.Set("hotkey", std::move(hk));
    root.Set("layerMode", JsonValue(ToStr(settings.layerMode)));
    root.Set("dynamicZOrder", JsonValue(settings.dynamicZOrder));
    root.Set("animEffect", JsonValue(ToStr(settings.animEffect)));
    root.Set("slideDirection", JsonValue(ToStr(settings.slideDirection)));
    root.Set("animSpeed", JsonValue(ToStr(settings.animSpeed)));
    root.Set("material", JsonValue(ToStr(settings.material)));
    root.Set("cornerStyle", JsonValue(ToStr(settings.cornerStyle)));
    root.Set("themeMode", JsonValue(ToStr(settings.themeMode)));
    root.Set("backgroundOpacity", JsonValue(static_cast<int>(settings.backgroundOpacity)));
    root.Set("showBorder", JsonValue(settings.showBorder));
    root.Set("autoStart", JsonValue(settings.autoStart));
    root.Set("autoStartSilent", JsonValue(settings.autoStartSilent));
    root.Set("storageRoot", JsonValue(WideToUtf8(settings.storageRoot)));
    root.Set("accentColorMode", JsonValue(ToStr(settings.accentColorMode)));
    root.Set("customAccentColor", JsonValue(WideToUtf8(FormatHexColor(settings.customAccentColor))));
    root.Set("performanceMode", JsonValue(ToStr(settings.performanceMode)));
    root.Set("showImageThumbnails", JsonValue(settings.showImageThumbnails));
    root.Set("showFileExtensions", JsonValue(settings.showFileExtensions));
    root.Set("openOnSingleClick", JsonValue(settings.openOnSingleClick));
    root.Set("showHeaderActions", JsonValue(settings.showHeaderActions));
    root.Set("dropAction", JsonValue(ToStr(settings.dropAction)));
    root.Set("trayIconStyle", JsonValue(ToStr(settings.trayIconStyle)));
    root.Set("snapEnabled", JsonValue(settings.snapEnabled));
    root.Set("snapSpacing", JsonValue(std::clamp(settings.snapSpacing, 0, 24)));
    root.Set("itemSpacing", JsonValue(std::clamp(settings.itemSpacing, 0, 24)));
    root.Set("desktopDoubleClickEnabled", JsonValue(settings.desktopDoubleClickEnabled));

    return WriteFileAtomic(GetSettingsPath(), SerializeJson(root, true, 2));
}

std::vector<BoxConfig> ConfigStore::LoadBoxes() const {
    std::vector<BoxConfig> result;
    std::string content;
    if (!ReadFileUtf8(GetBoxesPath(), content)) {
        return result;
    }

    JsonValue root;
    if (!ParseJson(content, root)) {
        BackupCorruptFile(GetBoxesPath());
        return result;
    }

    const JsonValue* arr = nullptr;
    if (root.IsArray()) {
        arr = &root;
    } else if (root.IsObject()) {
        arr = root.Find("boxes");
    }
    if (!arr || !arr->IsArray()) {
        BackupCorruptFile(GetBoxesPath());
        return result;
    }

    result.reserve(arr->AsArray().size());
    for (const auto& item : arr->AsArray()) {
        if (!item.IsObject()) continue;
        BoxConfig box;
        box.id = Utf8ToWide(item.GetString("id", ""));
        box.title = Utf8ToWide(item.GetString("title", ""));
        box.folderPath = Utf8ToWide(item.GetString("folderPath", ""));
        box.isManaged = item.GetBool("isManaged", true);
        box.x = item.GetInt("x", 100);
        box.y = item.GetInt("y", 100);
        box.width = std::clamp(item.GetInt("width", 340), 160, 8192);
        box.height = std::clamp(item.GetInt("height", 380), 120, 8192);
        box.viewMode = ParseViewMode(item.GetString("viewMode", "IconGrid"));
        box.sortField = ParseSortField(item.GetString("sortField", "Name"));
        box.sortAscending = item.GetBool("sortAscending", true);
        if (const auto* orderArr = item.Find("customOrder"); orderArr && orderArr->IsArray()) {
            box.customOrder.reserve(orderArr->AsArray().size());
            for (const auto& entryVal : orderArr->AsArray()) {
                if (entryVal.IsString()) {
                    std::wstring name = Utf8ToWide(entryVal.AsString());
                    if (!name.empty()) {
                        box.customOrder.push_back(std::move(name));
                    }
                }
            }
        }
        box.positionLocked = item.GetBool("positionLocked", false);
        box.sizeLocked = item.GetBool("sizeLocked", false);
        box.hidden = item.GetBool("hidden", false);
        if (box.id.empty()) {
            box.id = GenerateBoxId();
        }
        result.push_back(std::move(box));
    }

    return result;
}

bool ConfigStore::SaveBoxes(const std::vector<BoxConfig>& boxes) const {
    if (!EnsureDataDirectory()) {
        return false;
    }

    JsonValue arr = JsonValue::MakeArray();
    for (const auto& box : boxes) {
        JsonValue item = JsonValue::MakeObject();
        item.Set("id", JsonValue(WideToUtf8(box.id)));
        item.Set("title", JsonValue(WideToUtf8(box.title)));
        item.Set("folderPath", JsonValue(WideToUtf8(box.folderPath)));
        item.Set("isManaged", JsonValue(box.isManaged));
        item.Set("x", JsonValue(box.x));
        item.Set("y", JsonValue(box.y));
        item.Set("width", JsonValue(box.width));
        item.Set("height", JsonValue(box.height));
        item.Set("viewMode", JsonValue(ToStr(box.viewMode)));
        item.Set("sortField", JsonValue(ToStr(box.sortField)));
        item.Set("sortAscending", JsonValue(box.sortAscending));
        JsonValue orderArr = JsonValue::MakeArray();
        for (const auto& name : box.customOrder) {
            if (!name.empty()) {
                orderArr.PushBack(JsonValue(WideToUtf8(name)));
            }
        }
        item.Set("customOrder", std::move(orderArr));
        item.Set("positionLocked", JsonValue(box.positionLocked));
        item.Set("sizeLocked", JsonValue(box.sizeLocked));
        item.Set("hidden", JsonValue(box.hidden));
        arr.PushBack(std::move(item));
    }

    JsonValue root = JsonValue::MakeObject();
    root.Set("version", JsonValue(1));
    root.Set("boxes", std::move(arr));

    return WriteFileAtomic(GetBoxesPath(), SerializeJson(root, true, 2));
}

} // namespace dbl
