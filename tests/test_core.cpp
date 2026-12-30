#include "core/AutoStart.h"
#include "core/ConfigStore.h"
#include "core/JsonUtil.h"
#include "core/Types.h"
#include "fs/FileOperations.h"
#include "fs/IconCache.h"
#include "win/AnimationDriver.h"
#include "win/DesktopDoubleClick.h"
#include "win/DesktopLayer.h"
#include "win/SnapCalculator.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <vector>

namespace {

int g_passed = 0;
int g_failed = 0;

void Expect(bool cond, const char* expr, int line) {
    if (cond) {
        ++g_passed;
    } else {
        ++g_failed;
        std::cerr << "[FAIL] line " << line << ": " << expr << "\n";
    }
}

#define EXPECT(cond) Expect((cond), #cond, __LINE__)

std::wstring MakeTempTestDir() {
    wchar_t tempPath[MAX_PATH] = {};
    const DWORD len = GetTempPathW(MAX_PATH, tempPath);
    if (len == 0 || len >= MAX_PATH) {
        return L".\\dbl_test_tmp";
    }
    std::wstring dir = tempPath;
    dir += L"DeskBoxLite_UnitTest_" + std::to_wstring(GetCurrentProcessId()) +
           L"_" + std::to_wstring(GetTickCount64());
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

void RemoveDirRecursive(const std::wstring& dir) {
    std::wstring pattern = dir + L"\\*";
    WIN32_FIND_DATAW fd = {};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            const std::wstring name = fd.cFileName;
            if (name == L"." || name == L"..") continue;
            const std::wstring full = dir + L"\\" + name;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                RemoveDirRecursive(full);
            } else {
                DeleteFileW(full.c_str());
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }
    RemoveDirectoryW(dir.c_str());
}

bool WriteTextFile(const std::wstring& path, const std::string& content) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(h, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);
    CloseHandle(h);
    return ok && written == static_cast<DWORD>(content.size());
}

void TestJsonRoundTrip() {
    // Chinese + emoji + escaped characters + nested containers
    const std::wstring wText = L"桌面收纳盒 \"DeskBoxLite\" \n\t \\path\\文件 😀";
    const std::string utf8Text = dbl::WideToUtf8(wText);

    dbl::JsonValue obj = dbl::JsonValue::MakeObject();
    obj.Set("title", dbl::JsonValue(utf8Text));
    obj.Set("count", dbl::JsonValue(42));
    obj.Set("neg", dbl::JsonValue(-7));
    obj.Set("pi", dbl::JsonValue(3.14159265));
    obj.Set("enabled", dbl::JsonValue(true));
    obj.Set("empty", dbl::JsonValue::MakeNull());

    dbl::JsonValue arr = dbl::JsonValue::MakeArray();
    arr.PushBack(dbl::JsonValue(dbl::WideToUtf8(L"文档")));
    arr.PushBack(dbl::JsonValue(dbl::WideToUtf8(L"图片")));
    arr.PushBack(dbl::JsonValue(123));
    obj.Set("tags", std::move(arr));

    const std::string serialized = dbl::SerializeJson(obj, true, 2);
    dbl::JsonValue parsed;
    std::string err;
    EXPECT(dbl::ParseJson(serialized, parsed, &err));
    EXPECT(parsed.IsObject());
    EXPECT(dbl::Utf8ToWide(parsed.GetString("title")) == wText);
    EXPECT(parsed.GetInt("count") == 42);
    EXPECT(parsed.GetInt("neg") == -7);
    EXPECT(std::fabs(parsed.GetDouble("pi") - 3.14159265) < 1e-7);
    EXPECT(parsed.GetBool("enabled") == true);
    EXPECT(parsed.Find("empty") != nullptr && parsed.Find("empty")->IsNull());

    const auto* tags = parsed.Find("tags");
    EXPECT(tags != nullptr && tags->IsArray() && tags->AsArray().size() == 3);
    if (tags && tags->AsArray().size() == 3) {
        EXPECT(dbl::Utf8ToWide(tags->AsArray()[0].AsString()) == L"文档");
        EXPECT(dbl::Utf8ToWide(tags->AsArray()[1].AsString()) == L"图片");
        EXPECT(tags->AsArray()[2].AsInt() == 123);
    }

    // \uXXXX and UTF-16 surrogate pair decoding + UTF-8 BOM handling
    const std::string withEscapes =
        "\xEF\xBB\xBF{\"zh\":\"\\u684C\\u9762\",\"emoji\":\"\\uD83D\\uDE00\",\"esc\":\"a\\nb\\/c\"}";
    dbl::JsonValue escParsed;
    EXPECT(dbl::ParseJson(withEscapes, escParsed, &err));
    EXPECT(dbl::Utf8ToWide(escParsed.GetString("zh")) == L"桌面");
    EXPECT(dbl::Utf8ToWide(escParsed.GetString("emoji")) == L"😀");
    EXPECT(escParsed.GetString("esc") == "a\nb/c");

    // Invalid JSON rejected cleanly
    dbl::JsonValue bad;
    EXPECT(!dbl::ParseJson("{\"unterminated\": [1, 2", bad));
    EXPECT(!dbl::ParseJson("{\"bad_surrogate\": \"\\uD800\"}", bad));
    EXPECT(!dbl::ParseJson("[1, 2] trailing", bad));

    // Safe AsInt / AsInt64 clamping & non-finite guards
    const auto iMax = std::numeric_limits<int>::max();
    const auto iMin = std::numeric_limits<int>::min();
    const auto i64Max = std::numeric_limits<int64_t>::max();
    const auto i64Min = std::numeric_limits<int64_t>::min();
    const dbl::JsonValue vHugePos(1e20);
    const dbl::JsonValue vHugeNeg(-1e20);
    const dbl::JsonValue vNan(std::numeric_limits<double>::quiet_NaN());
    const dbl::JsonValue vPosInf(std::numeric_limits<double>::infinity());
    const dbl::JsonValue vNegInf(-std::numeric_limits<double>::infinity());
    EXPECT(vHugePos.AsInt(7) == iMax);
    EXPECT(vHugeNeg.AsInt(7) == iMin);
    EXPECT(vHugePos.AsInt64(7) == i64Max);
    EXPECT(vHugeNeg.AsInt64(7) == i64Min);
    EXPECT(vNan.AsInt(7) == 7);
    EXPECT(vNan.AsInt64(9) == 9);
    EXPECT(vPosInf.AsInt(7) == 7);
    EXPECT(vPosInf.AsInt64(9) == 9);
    EXPECT(vNegInf.AsInt(7) == 7);
    EXPECT(vNegInf.AsInt64(9) == 9);
}

void TestConfigStoreAtomicSaveLoad() {
    const std::wstring tempDir = MakeTempTestDir();
    dbl::ConfigStore store(tempDir);

    // Loading from non-existent dir returns sensible defaults
    dbl::AppSettings defaults = store.LoadSettings();
    EXPECT(defaults.hotkey.vk == VK_F7);
    EXPECT(defaults.hotkey.modifiers == 0);
    EXPECT(defaults.material == dbl::BackdropMaterial::Mica);
    EXPECT(defaults.backgroundOpacity == 215);
    EXPECT(store.LoadBoxes().empty());

    // Save custom settings including Chinese storage path
    dbl::AppSettings s;
    s.hotkey = {MOD_CONTROL | MOD_ALT, 'D'};
    s.layerMode = dbl::LayerMode::QuickReveal;
    s.dynamicZOrder = false;
    s.animEffect = dbl::AnimationEffect::SlideFade;
    s.slideDirection = dbl::SlideDirection::Auto;
    s.animSpeed = dbl::AnimationSpeed::Fast;
    s.material = dbl::BackdropMaterial::Acrylic;
    s.cornerStyle = dbl::CornerStyle::Small;
    s.themeMode = dbl::ThemeMode::Dark;
    s.backgroundOpacity = 180;
    s.showBorder = false;
    s.autoStart = true;
    s.autoStartSilent = false;
    s.storageRoot = L"D:\\桌面数据\\DeskBoxLiteStorage";
    s.accentColorMode = dbl::AccentColorMode::Custom;
    s.customAccentColor = 0xEF6950u;
    s.performanceMode = dbl::PerformanceMode::Balanced;
    s.showImageThumbnails = false;
    s.showFileExtensions = false;
    s.openOnSingleClick = true;
    s.showHeaderActions = false;
    s.dropAction = dbl::DropAction::Copy;
    s.trayIconStyle = dbl::TrayIconStyle::MonoDark;
    s.snapEnabled = false;
    s.snapSpacing = 12;
    s.itemSpacing = 10;
    s.desktopDoubleClickEnabled = true;

    EXPECT(store.SaveSettings(s));
    // Verify atomic temp file was cleaned up
    EXPECT(GetFileAttributesW((store.GetSettingsPath() + L".tmp").c_str()) ==
           INVALID_FILE_ATTRIBUTES);

    const dbl::AppSettings loaded = store.LoadSettings();
    EXPECT(loaded.hotkey == s.hotkey);
    EXPECT(loaded.layerMode == dbl::LayerMode::QuickReveal);
    EXPECT(loaded.dynamicZOrder == false);
    EXPECT(loaded.animEffect == dbl::AnimationEffect::SlideFade);
    EXPECT(loaded.slideDirection == dbl::SlideDirection::Auto);
    EXPECT(loaded.animSpeed == dbl::AnimationSpeed::Fast);
    EXPECT(loaded.material == dbl::BackdropMaterial::Acrylic);
    EXPECT(loaded.cornerStyle == dbl::CornerStyle::Small);
    EXPECT(loaded.themeMode == dbl::ThemeMode::Dark);
    EXPECT(loaded.backgroundOpacity == 180);
    EXPECT(loaded.showBorder == false);
    EXPECT(loaded.autoStart == true);
    EXPECT(loaded.storageRoot == s.storageRoot);
    EXPECT(loaded.autoStartSilent == false);
    EXPECT(loaded.accentColorMode == dbl::AccentColorMode::Custom);
    EXPECT(loaded.customAccentColor == 0xEF6950u);
    EXPECT(loaded.performanceMode == dbl::PerformanceMode::Balanced);
    EXPECT(loaded.showImageThumbnails == false);
    EXPECT(loaded.showFileExtensions == false);
    EXPECT(loaded.openOnSingleClick == true);
    EXPECT(loaded.showHeaderActions == false);
    EXPECT(loaded.dropAction == dbl::DropAction::Copy);
    EXPECT(loaded.trayIconStyle == dbl::TrayIconStyle::MonoDark);
    EXPECT(loaded.snapEnabled == false);
    EXPECT(loaded.snapSpacing == 12);
    EXPECT(loaded.itemSpacing == 10);
    EXPECT(loaded.desktopDoubleClickEnabled == true);

    // Defaults keep legacy low-memory behavior for existing settings.json
    EXPECT(defaults.performanceMode == dbl::PerformanceMode::ResourceSaver);
    EXPECT(defaults.accentColorMode == dbl::AccentColorMode::System);
    EXPECT(defaults.autoStartSilent == true);
    EXPECT(defaults.dynamicZOrder == true);
    EXPECT(defaults.snapEnabled == true);
    EXPECT(defaults.snapSpacing == 5);
    EXPECT(defaults.itemSpacing == 2);
    EXPECT(defaults.desktopDoubleClickEnabled == false);

    // Verify backwards compatibility & snapSpacing clamping (0..24) when legacy fields are missing or out of range
    {
        const std::string legacySettings = R"({"version":1,"backgroundOpacity":200})";
        EXPECT(WriteTextFile(store.GetSettingsPath(), legacySettings));
        const auto legacyLoaded = store.LoadSettings();
        EXPECT(legacyLoaded.backgroundOpacity == 200);
        EXPECT(legacyLoaded.dynamicZOrder == true);
        EXPECT(legacyLoaded.snapEnabled == true);
        EXPECT(legacyLoaded.snapSpacing == 5);
        EXPECT(legacyLoaded.itemSpacing == 2);
        EXPECT(legacyLoaded.desktopDoubleClickEnabled == false);

        const std::string highSpacing = R"({"version":1,"snapSpacing":99})";
        EXPECT(WriteTextFile(store.GetSettingsPath(), highSpacing));
        EXPECT(store.LoadSettings().snapSpacing == 24);

        const std::string lowSpacing = R"({"version":1,"snapSpacing":-10})";
        EXPECT(WriteTextFile(store.GetSettingsPath(), lowSpacing));
        EXPECT(store.LoadSettings().snapSpacing == 0);
    }

    // Save & reload boxes
    std::vector<dbl::BoxConfig> boxes;
    dbl::BoxConfig b1;
    b1.id = dbl::GenerateBoxId();
    b1.title = L"常用文档";
    b1.folderPath = L"D:\\桌面数据\\常用文档";
    b1.isManaged = true;
    b1.x = 120;
    b1.y = 80;
    b1.width = 360;
    b1.height = 420;
    b1.viewMode = dbl::ViewMode::List;
    b1.sortField = dbl::SortField::DateModified;
    b1.sortAscending = false;
    b1.positionLocked = true;
    b1.sizeLocked = true;
    b1.hidden = true;
    boxes.push_back(b1);

    dbl::BoxConfig b2;
    b2.id = dbl::GenerateBoxId();
    b2.title = L"截图与图片";
    b2.folderPath = L"E:\\Pictures\\Screenshots";
    b2.isManaged = false;
    b2.x = 520;
    b2.y = 100;
    b2.width = 400;
    b2.height = 300;
    b2.viewMode = dbl::ViewMode::IconGrid;
    b2.sortField = dbl::SortField::Custom;
    b2.sortAscending = true;
    b2.customOrder = {L"置顶笔记.txt", L"项目文件夹", L"report.pdf"};
    boxes.push_back(b2);

    EXPECT(store.SaveBoxes(boxes));
    EXPECT(GetFileAttributesW((store.GetBoxesPath() + L".tmp").c_str()) ==
           INVALID_FILE_ATTRIBUTES);

    const auto loadedBoxes = store.LoadBoxes();
    EXPECT(loadedBoxes.size() == 2);
    if (loadedBoxes.size() == 2) {
        EXPECT(loadedBoxes[0].id == b1.id);
        EXPECT(loadedBoxes[0].title == b1.title);
        EXPECT(loadedBoxes[0].folderPath == b1.folderPath);
        EXPECT(loadedBoxes[0].isManaged == true);
        EXPECT(loadedBoxes[0].x == 120 && loadedBoxes[0].y == 80);
        EXPECT(loadedBoxes[0].width == 360 && loadedBoxes[0].height == 420);
        EXPECT(loadedBoxes[0].viewMode == dbl::ViewMode::List);
        EXPECT(loadedBoxes[0].sortField == dbl::SortField::DateModified);
        EXPECT(loadedBoxes[0].sortAscending == false);
        EXPECT(loadedBoxes[0].positionLocked == true);
        EXPECT(loadedBoxes[0].sizeLocked == true);
        EXPECT(loadedBoxes[0].hidden == true);

        EXPECT(loadedBoxes[1].id == b2.id);
        EXPECT(loadedBoxes[1].hidden == false);
        EXPECT(loadedBoxes[1].title == b2.title);
        EXPECT(loadedBoxes[1].folderPath == b2.folderPath);
        EXPECT(loadedBoxes[1].isManaged == false);
        EXPECT(loadedBoxes[1].viewMode == dbl::ViewMode::IconGrid);
        EXPECT(loadedBoxes[1].sortField == dbl::SortField::Custom);
        EXPECT(loadedBoxes[1].sortAscending == true);
        EXPECT(loadedBoxes[1].customOrder.size() == 3);
        if (loadedBoxes[1].customOrder.size() == 3) {
            EXPECT(loadedBoxes[1].customOrder[0] == L"置顶笔记.txt");
            EXPECT(loadedBoxes[1].customOrder[1] == L"项目文件夹");
            EXPECT(loadedBoxes[1].customOrder[2] == L"report.pdf");
        }
        EXPECT(loadedBoxes[1].positionLocked == false);
        EXPECT(loadedBoxes[1].sizeLocked == false);
    }

    // Backwards compatibility when legacy boxes.json lacks lock flags and customOrder
    {
        const std::string legacyBoxes =
            R"({"version":1,"boxes":[{"id":"legacy1","title":"Old","folderPath":"C:\\Old","x":10,"y":20,"width":300,"height":250}]})";
        EXPECT(WriteTextFile(store.GetBoxesPath(), legacyBoxes));
        const auto legacyLoaded = store.LoadBoxes();
        EXPECT(legacyLoaded.size() == 1);
        if (legacyLoaded.size() == 1) {
            EXPECT(legacyLoaded[0].positionLocked == false);
            EXPECT(legacyLoaded[0].sizeLocked == false);
            EXPECT(legacyLoaded[0].sortField == dbl::SortField::Name);
            EXPECT(legacyLoaded[0].customOrder.empty());
        }
    }

    // Overwrite atomically with updated box list
    boxes.pop_back();
    boxes[0].title = L"更新后的盒子";
    EXPECT(store.SaveBoxes(boxes));
    const auto reloadedBoxes = store.LoadBoxes();
    EXPECT(reloadedBoxes.size() == 1);
    if (reloadedBoxes.size() == 1) {
        EXPECT(reloadedBoxes[0].title == L"更新后的盒子");
    }

    // Box dimension clamping for extreme width/height values (160..8192 / 120..8192)
    {
        const std::string extremeBoxes =
            R"({"version":1,"boxes":[{"id":"huge","title":"Huge","folderPath":"C:\\H","width":99999,"height":88888},{"id":"tiny","title":"Tiny","folderPath":"C:\\T","width":10,"height":5}]})";
        EXPECT(WriteTextFile(store.GetBoxesPath(), extremeBoxes));
        const auto clamped = store.LoadBoxes();
        EXPECT(clamped.size() == 2);
        if (clamped.size() == 2) {
            EXPECT(clamped[0].width == 8192);
            EXPECT(clamped[0].height == 8192);
            EXPECT(clamped[1].width == 160);
            EXPECT(clamped[1].height == 120);
        }
    }

    // Corrupt JSON creates .corrupt.*.bak backup and falls back safely
    auto HasCorruptBackup = [](const std::wstring& filePath) {
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW((filePath + L".corrupt.*.bak").c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return false;
        FindClose(hFind);
        return true;
    };
    {
        EXPECT(WriteTextFile(store.GetSettingsPath(), "{not valid json!!!"));
        const auto recoveredSettings = store.LoadSettings();
        EXPECT(recoveredSettings.hotkey.vk == VK_F7);
        EXPECT(recoveredSettings.backgroundOpacity == 215);
        EXPECT(HasCorruptBackup(store.GetSettingsPath()));

        EXPECT(WriteTextFile(store.GetBoxesPath(), "{broken boxes json"));
        const auto recoveredBoxes = store.LoadBoxes();
        EXPECT(recoveredBoxes.empty());
        EXPECT(HasCorruptBackup(store.GetBoxesPath()));
    }

    RemoveDirRecursive(tempDir);
}

void TestTypesHelpers() {
    // Hotkey formatting
    EXPECT(dbl::FormatHotkeyText({0, VK_F7}) == L"F7");
    EXPECT(dbl::FormatHotkeyText({MOD_CONTROL | MOD_SHIFT, 'K'}) == L"Ctrl + Shift + K");
    EXPECT(dbl::FormatHotkeyText({MOD_ALT, VK_SPACE}) == L"Alt + Space");
    EXPECT(dbl::FormatHotkeyText({MOD_WIN | MOD_ALT, 'X'}) == L"Alt + Win + X");
    EXPECT(dbl::FormatHotkeyText({0, 0}) == L"None");

    // UTF-8 <-> Wide
    const std::wstring sample = L"你好 DeskBoxLite 日本語 한국어 🚀";
    EXPECT(dbl::Utf8ToWide(dbl::WideToUtf8(sample)) == sample);
    EXPECT(dbl::WideToUtf8(L"").empty());
    EXPECT(dbl::Utf8ToWide("").empty());

    // Unique Box IDs
    const std::wstring id1 = dbl::GenerateBoxId();
    const std::wstring id2 = dbl::GenerateBoxId();
    EXPECT(!id1.empty());
    EXPECT(!id2.empty());
    EXPECT(id1 != id2);

    // Data dir override & effective storage root
    dbl::SetDataDirectoryOverride(L"C:\\Temp\\DblData");
    EXPECT(dbl::GetDataDirectory() == L"C:\\Temp\\DblData");
    dbl::AppSettings s;
    EXPECT(dbl::GetEffectiveStorageRoot(s) == L"C:\\Temp\\DblData\\storage");
    s.storageRoot = L"D:\\CustomStorage";
    EXPECT(dbl::GetEffectiveStorageRoot(s) == L"D:\\CustomStorage");
    dbl::SetDataDirectoryOverride(L"");
    EXPECT(!dbl::GetDataDirectory().empty());

    // Theme resolution
    EXPECT(dbl::ResolveIsDark(dbl::ThemeMode::Light) == false);
    EXPECT(dbl::ResolveIsDark(dbl::ThemeMode::Dark) == true);

    // Memory query returns positive value
    EXPECT(dbl::GetCurrentProcessMemoryMB() > 0.0);

    // AutoStart command builder & read-only checks (NEVER mutate HKCU Run key!)
    EXPECT(dbl::AutoStart::BuildStartupCommand(L"C:\\App\\DeskBoxLite.exe") ==
           L"\"C:\\App\\DeskBoxLite.exe\" --startup");
    EXPECT(dbl::AutoStart::BuildStartupCommand(L"C:\\App\\DeskBoxLite.exe", false) ==
           L"\"C:\\App\\DeskBoxLite.exe\"");
    EXPECT(dbl::AutoStart::kValueName != nullptr && wcslen(dbl::AutoStart::kValueName) > 0);
    const bool autoStartDisabled = dbl::AutoStart::IsDisabledByStartupApproved();
    const bool autoStartEnabled = dbl::AutoStart::IsEnabled();
    EXPECT(!(autoStartEnabled && autoStartDisabled));

    // Hotkey gesture validation
    EXPECT(dbl::IsValidGlobalHotkey({0, VK_F7}) == true);
    EXPECT(dbl::IsValidGlobalHotkey({MOD_SHIFT, 'A'}) == true);
    EXPECT(dbl::IsValidGlobalHotkey({MOD_CONTROL | MOD_ALT, 'K'}) == true);
    EXPECT(dbl::IsValidGlobalHotkey({0, 'A'}) == false);
    EXPECT(dbl::IsValidGlobalHotkey({0, 0}) == false);

    // Hex color parsing & formatting
    uint32_t rgb = 0;
    EXPECT(dbl::ParseHexColor(L"#EF6950", rgb) && rgb == 0xEF6950u);
    EXPECT(dbl::ParseHexColor(L"0078d4", rgb) && rgb == 0x0078D4u);
    EXPECT(!dbl::ParseHexColor(L"#XYZ123", rgb));
    EXPECT(!dbl::ParseHexColor(L"#12345", rgb));
    EXPECT(dbl::FormatHexColor(0x0FAFFF) == L"#0FAFFF");

    // Accent color RGB byte ordering & system accent format
    const D2D1_COLOR_F accent = dbl::MakeAccentColor(0x0078D4u, 0.8f, 0.0f);
    EXPECT(std::fabs(accent.r - (0x00 / 255.0f)) < 1e-5f);
    EXPECT(std::fabs(accent.g - (0x78 / 255.0f)) < 1e-5f);
    EXPECT(std::fabs(accent.b - (0xD4 / 255.0f)) < 1e-5f);
    EXPECT(std::fabs(accent.a - 0.8f) < 1e-5f);
    EXPECT(dbl::FormatHexColor(0x0078D4u) == L"#0078D4");
    const uint32_t sysAccent = dbl::ResolveSystemAccentRgb();
    EXPECT((sysAccent & 0xFF000000u) == 0u);
}

void TestAnimationMath() {
    using namespace dbl::win;

    // Show curve (0.16, 1.0, 0.30, 1.0) and hide curve (0.32, 0.0, 0.67, 0.0)
    EXPECT(std::fabs(EvaluateCubicBezier(0.0, 0.16, 1.0, 0.30, 1.0) - 0.0) < 1e-6);
    EXPECT(std::fabs(EvaluateCubicBezier(1.0, 0.16, 1.0, 0.30, 1.0) - 1.0) < 1e-6);
    EXPECT(std::fabs(EvaluateCubicBezier(0.0, 0.32, 0.0, 0.67, 0.0) - 0.0) < 1e-6);
    EXPECT(std::fabs(EvaluateCubicBezier(1.0, 0.32, 0.0, 0.67, 0.0) - 1.0) < 1e-6);

    // Clamping outside [0, 1]
    EXPECT(std::fabs(EvaluateCubicBezier(-0.5, 0.16, 1.0, 0.30, 1.0) - 0.0) < 1e-6);
    EXPECT(std::fabs(EvaluateCubicBezier(1.5, 0.16, 1.0, 0.30, 1.0) - 1.0) < 1e-6);

    // Monotonicity & expected ease-out (show) vs ease-in (hide) shape
    double prevShow = -1.0;
    double prevHide = -1.0;
    for (int i = 0; i <= 20; ++i) {
        const double t = i / 20.0;
        const double vShow = EvaluateCubicBezier(t, 0.16, 1.0, 0.30, 1.0);
        const double vHide = EvaluateCubicBezier(t, 0.32, 0.0, 0.67, 0.0);
        EXPECT(vShow >= prevShow - 1e-6);
        EXPECT(vHide >= prevHide - 1e-6);
        EXPECT(vShow >= -1e-6 && vShow <= 1.0 + 1e-6);
        EXPECT(vHide >= -1e-6 && vHide <= 1.0 + 1e-6);
        prevShow = vShow;
        prevHide = vHide;
    }
    EXPECT(EvaluateCubicBezier(0.5, 0.16, 1.0, 0.30, 1.0) > 0.85);
    EXPECT(EvaluateCubicBezier(0.5, 0.32, 0.0, 0.67, 0.0) < 0.25);

    // Durations
    EXPECT(GetDurationMs(dbl::AnimationSpeed::Fast, true) == 150);
    EXPECT(GetDurationMs(dbl::AnimationSpeed::Fast, false) == 110);
    EXPECT(GetDurationMs(dbl::AnimationSpeed::Standard, true) == 210);
    EXPECT(GetDurationMs(dbl::AnimationSpeed::Standard, false) == 150);
    EXPECT(GetDurationMs(dbl::AnimationSpeed::Relaxed, true) == 300);
    EXPECT(GetDurationMs(dbl::AnimationSpeed::Relaxed, false) == 210);

    // ResolveEffectiveDirection for Auto (nearest screen edge) and explicit prefs
    const RECT work{0, 0, 1920, 1040};
    EXPECT(ResolveEffectiveDirection(dbl::SlideDirection::Left, {1500, 300, 1840, 680}, work) ==
           dbl::SlideDirection::Left);
    EXPECT(ResolveEffectiveDirection(dbl::SlideDirection::Auto, {1580, 300, 1900, 680}, work) ==
           dbl::SlideDirection::Right);
    EXPECT(ResolveEffectiveDirection(dbl::SlideDirection::Auto, {20, 300, 360, 680}, work) ==
           dbl::SlideDirection::Left);
    EXPECT(ResolveEffectiveDirection(dbl::SlideDirection::Auto, {700, 10, 1040, 390}, work) ==
           dbl::SlideDirection::Up);
    EXPECT(ResolveEffectiveDirection(dbl::SlideDirection::Auto, {700, 640, 1040, 1020}, work) ==
           dbl::SlideDirection::Down);

    // ComputeHiddenRect at 96 DPI (margin = 16, SlideFade offset = 36)
    const RECT target{1500, 200, 1840, 580};
    const int w = target.right - target.left;
    const int h = target.bottom - target.top;

    // ScreenEdgeSlide
    const RECT edgeRight = ComputeHiddenRect(
        dbl::AnimationEffect::ScreenEdgeSlide, dbl::SlideDirection::Right, target, work, 96);
    EXPECT(edgeRight.left == work.right + 16);
    EXPECT(edgeRight.right - edgeRight.left == w);
    EXPECT(edgeRight.top == target.top && edgeRight.bottom == target.bottom);

    const RECT edgeLeft = ComputeHiddenRect(
        dbl::AnimationEffect::ScreenEdgeSlide, dbl::SlideDirection::Left, target, work, 96);
    EXPECT(edgeLeft.right == work.left - 16);
    EXPECT(edgeLeft.right - edgeLeft.left == w);

    const RECT edgeUp = ComputeHiddenRect(
        dbl::AnimationEffect::ScreenEdgeSlide, dbl::SlideDirection::Up, target, work, 96);
    EXPECT(edgeUp.bottom == work.top - 16);
    EXPECT(edgeUp.bottom - edgeUp.top == h);

    const RECT edgeDown = ComputeHiddenRect(
        dbl::AnimationEffect::ScreenEdgeSlide, dbl::SlideDirection::Down, target, work, 96);
    EXPECT(edgeDown.top == work.bottom + 16);
    EXPECT(edgeDown.bottom - edgeDown.top == h);

    // DPI scaling check at 192 DPI (margin = 32, SlideFade offset = 72)
    const RECT edgeRight2x = ComputeHiddenRect(
        dbl::AnimationEffect::ScreenEdgeSlide, dbl::SlideDirection::Right, target, work, 192);
    EXPECT(edgeRight2x.left == work.right + 32);

    // SlideFade
    const RECT sfRight = ComputeHiddenRect(
        dbl::AnimationEffect::SlideFade, dbl::SlideDirection::Right, target, work, 96);
    EXPECT(sfRight.left == target.left + 36 && sfRight.right == target.right + 36);
    EXPECT(sfRight.top == target.top && sfRight.bottom == target.bottom);

    const RECT sfUp = ComputeHiddenRect(
        dbl::AnimationEffect::SlideFade, dbl::SlideDirection::Up, target, work, 192);
    EXPECT(sfUp.top == target.top - 72 && sfUp.bottom == target.bottom - 72);

    // Fade & None keep targetRect unchanged
    const RECT fadeRc = ComputeHiddenRect(
        dbl::AnimationEffect::Fade, dbl::SlideDirection::Right, target, work, 96);
    EXPECT(fadeRc.left == target.left && fadeRc.top == target.top &&
           fadeRc.right == target.right && fadeRc.bottom == target.bottom);

    const RECT noneRc = ComputeHiddenRect(
        dbl::AnimationEffect::None, dbl::SlideDirection::Left, target, work, 96);
    EXPECT(noneRc.left == target.left && noneRc.top == target.top &&
           noneRc.right == target.right && noneRc.bottom == target.bottom);
}

void TestFileOperations() {
    using namespace dbl::fs;

    // SortEntries: directories always first, natural Name, Size, DateModified, Type
    auto makeEntry = [](const wchar_t* name, const wchar_t* ext, bool isDir,
                        uint64_t size, uint64_t mtime) {
        dbl::FileEntry e;
        e.name = name;
        e.fullPath = std::wstring(L"C:\\Test\\") + name;
        e.extension = ext;
        e.isDirectory = isDir;
        e.sizeBytes = size;
        e.lastWriteTime = mtime;
        return e;
    };

    std::vector<dbl::FileEntry> entries = {
        makeEntry(L"file10.txt", L".txt", false, 500, 200),
        makeEntry(L"zeta", L"", true, 0, 100),
        makeEntry(L"file2.png", L".png", false, 2000, 500),
        makeEntry(L"alpha", L"", true, 0, 300),
        makeEntry(L"a.doc", L".doc", false, 100, 400),
    };

    // Name ascending (natural sort: file2 < file10; dirs first even when asc/desc)
    SortEntries(entries, dbl::SortField::Name, true);
    EXPECT(entries[0].isDirectory && entries[0].name == L"alpha");
    EXPECT(entries[1].isDirectory && entries[1].name == L"zeta");
    EXPECT(entries[2].name == L"a.doc");
    EXPECT(entries[3].name == L"file2.png");
    EXPECT(entries[4].name == L"file10.txt");

    // Name descending (dirs STILL first!)
    SortEntries(entries, dbl::SortField::Name, false);
    EXPECT(entries[0].isDirectory && entries[0].name == L"zeta");
    EXPECT(entries[1].isDirectory && entries[1].name == L"alpha");
    EXPECT(entries[2].name == L"file10.txt");
    EXPECT(entries[3].name == L"file2.png");
    EXPECT(entries[4].name == L"a.doc");

    // Size ascending & descending
    SortEntries(entries, dbl::SortField::Size, true);
    EXPECT(entries[0].isDirectory && entries[1].isDirectory);
    EXPECT(entries[2].name == L"a.doc");
    EXPECT(entries[3].name == L"file10.txt");
    EXPECT(entries[4].name == L"file2.png");

    SortEntries(entries, dbl::SortField::Size, false);
    EXPECT(entries[0].isDirectory && entries[1].isDirectory);
    EXPECT(entries[2].name == L"file2.png");
    EXPECT(entries[3].name == L"file10.txt");
    EXPECT(entries[4].name == L"a.doc");

    // DateModified ascending & descending
    SortEntries(entries, dbl::SortField::DateModified, true);
    EXPECT(entries[0].isDirectory && entries[0].name == L"zeta");
    EXPECT(entries[1].isDirectory && entries[1].name == L"alpha");
    EXPECT(entries[2].name == L"file10.txt");
    EXPECT(entries[3].name == L"a.doc");
    EXPECT(entries[4].name == L"file2.png");

    SortEntries(entries, dbl::SortField::DateModified, false);
    EXPECT(entries[0].isDirectory && entries[0].name == L"alpha");
    EXPECT(entries[1].isDirectory && entries[1].name == L"zeta");
    EXPECT(entries[2].name == L"file2.png");
    EXPECT(entries[3].name == L"a.doc");
    EXPECT(entries[4].name == L"file10.txt");

    // Type ascending & descending (.doc < .png < .txt)
    SortEntries(entries, dbl::SortField::Type, true);
    EXPECT(entries[0].isDirectory && entries[1].isDirectory);
    EXPECT(entries[2].extension == L".doc");
    EXPECT(entries[3].extension == L".png");
    EXPECT(entries[4].extension == L".txt");

    SortEntries(entries, dbl::SortField::Type, false);
    EXPECT(entries[0].isDirectory && entries[1].isDirectory);
    EXPECT(entries[2].extension == L".txt");
    EXPECT(entries[3].extension == L".png");
    EXPECT(entries[4].extension == L".doc");

    // SortField::Custom: files before folders preserved, case-insensitive, unranked appended, missing ignored
    {
        std::vector<dbl::FileEntry> customEntries = {
            makeEntry(L"alpha", L"", true, 0, 300),
            makeEntry(L"new_file.txt", L".txt", false, 100, 100),
            makeEntry(L"new_dir", L"", true, 0, 200),
            makeEntry(L"File2.png", L".png", false, 200, 300),
            makeEntry(L"a.doc", L".doc", false, 50, 400),
        };
        const std::vector<std::wstring> customOrder = {
            L"file2.png",     // lowercase matches File2.png, file BEFORE folder!
            L"MISSING.xyz",   // missing entry ignored cleanly
            L"ALPHA",         // uppercase matches alpha folder
            L"a.doc",
        };
        SortEntries(customEntries, dbl::SortField::Custom, false, &customOrder);
        EXPECT(customEntries.size() == 5);
        EXPECT(customEntries[0].name == L"File2.png");
        EXPECT(customEntries[1].name == L"alpha");
        EXPECT(customEntries[2].name == L"a.doc");
        // Unranked items come after ranked ones, ordered by isDirectory then StrCmpLogicalW
        EXPECT(customEntries[3].name == L"new_dir");
        EXPECT(customEntries[4].name == L"new_file.txt");

        // Null / empty customOrder falls back cleanly to Name ascending (dirs first)
        SortEntries(customEntries, dbl::SortField::Custom, false, nullptr);
        EXPECT(customEntries[0].isDirectory && customEntries[0].name == L"alpha");
        EXPECT(customEntries[1].isDirectory && customEntries[1].name == L"new_dir");
        EXPECT(customEntries[2].name == L"a.doc");
        EXPECT(customEntries[3].name == L"File2.png");
        EXPECT(customEntries[4].name == L"new_file.txt");

        const std::vector<std::wstring> emptyOrder;
        SortEntries(customEntries, dbl::SortField::Custom, false, &emptyOrder);
        EXPECT(customEntries[0].name == L"alpha");
        EXPECT(customEntries[4].name == L"new_file.txt");
    }

    // ApplyCustomReorder: single forward/backward, to 0, to end, multi-select, no-op
    {
        auto namesOf = [](const std::vector<dbl::FileEntry>& v) {
            std::vector<std::wstring> out;
            out.reserve(v.size());
            for (const auto& e : v) out.push_back(e.name);
            return out;
        };
        auto baseList = [&]() {
            return std::vector<dbl::FileEntry>{
                makeEntry(L"A", L"", true, 0, 1),
                makeEntry(L"B", L".txt", false, 1, 1),
                makeEntry(L"C", L".txt", false, 1, 1),
                makeEntry(L"D", L".txt", false, 1, 1),
                makeEntry(L"E", L".txt", false, 1, 1),
            };
        };

        // Move last item to 0 (file before folder!)
        auto v1 = baseList();
        auto r1 = ApplyCustomReorder(v1, {4}, 0);
        EXPECT(namesOf(v1) == (std::vector<std::wstring>{L"E", L"A", L"B", L"C", L"D"}));
        EXPECT(r1 == (std::vector<int>{0}));

        // Move first item to end
        auto v2 = baseList();
        auto r2 = ApplyCustomReorder(v2, {0}, 5);
        EXPECT(namesOf(v2) == (std::vector<std::wstring>{L"B", L"C", L"D", L"E", L"A"}));
        EXPECT(r2 == (std::vector<int>{4}));

        // Move single item forward (1 -> 4, adjusted to 3)
        auto v3 = baseList();
        auto r3 = ApplyCustomReorder(v3, {1}, 4);
        EXPECT(namesOf(v3) == (std::vector<std::wstring>{L"A", L"C", L"D", L"B", L"E"}));
        EXPECT(r3 == (std::vector<int>{3}));

        // Move single item backward (3 -> 1)
        auto v4 = baseList();
        auto r4 = ApplyCustomReorder(v4, {3}, 1);
        EXPECT(namesOf(v4) == (std::vector<std::wstring>{L"A", L"D", L"B", L"C", L"E"}));
        EXPECT(r4 == (std::vector<int>{1}));

        // Multi-select reorder preserving relative order
        auto v5 = baseList();
        auto r5 = ApplyCustomReorder(v5, {3, 1}, 0); // unsorted input dedup/sorted
        EXPECT(namesOf(v5) == (std::vector<std::wstring>{L"B", L"D", L"A", L"C", L"E"}));
        EXPECT(r5 == (std::vector<int>{0, 1}));

        auto v6 = baseList();
        auto r6 = ApplyCustomReorder(v6, {1, 3}, 3); // insert between B and D
        EXPECT(namesOf(v6) == (std::vector<std::wstring>{L"A", L"C", L"B", L"D", L"E"}));
        EXPECT(r6 == (std::vector<int>{2, 3}));

        auto v7 = baseList();
        auto r7 = ApplyCustomReorder(v7, {0, 2}, 5); // move to end
        EXPECT(namesOf(v7) == (std::vector<std::wstring>{L"B", L"D", L"E", L"A", L"C"}));
        EXPECT(r7 == (std::vector<int>{3, 4}));

        // No-op reorders
        auto v8 = baseList();
        auto r8 = ApplyCustomReorder(v8, {1}, 1);
        EXPECT(namesOf(v8) == (std::vector<std::wstring>{L"A", L"B", L"C", L"D", L"E"}));
        EXPECT(r8 == (std::vector<int>{1}));

        auto v9 = baseList();
        auto r9 = ApplyCustomReorder(v9, {1}, 2);
        EXPECT(namesOf(v9) == (std::vector<std::wstring>{L"A", L"B", L"C", L"D", L"E"}));
        EXPECT(r9 == (std::vector<int>{1}));
    }

    // FormatFileSize
    EXPECT(!FormatFileSize(0).empty());
    EXPECT(FormatFileSize(512).find(L"512") != std::wstring::npos);
    EXPECT(FormatFileSize(2048).find(L"KB") != std::wstring::npos);
    EXPECT(FormatFileSize(5ULL * 1024ULL * 1024ULL).find(L"MB") != std::wstring::npos);
    EXPECT(FormatFileSize(3ULL * 1024ULL * 1024ULL * 1024ULL).find(L"GB") != std::wstring::npos);

    // IsSameVolume
    EXPECT(IsSameVolume(L"C:\\Users\\a.txt", L"c:\\Temp\\b.txt") == true);
    EXPECT(IsSameVolume(L"C:\\Users\\a.txt", L"D:\\Temp\\b.txt") == false);
    EXPECT(IsSameVolume(L"\\\\server\\share\\a.txt", L"\\\\SERVER\\SHARE\\dir\\b.txt") == true);
    EXPECT(IsSameVolume(L"\\\\server\\share1\\a.txt", L"\\\\server\\share2\\b.txt") == false);

    // ResolveStandardDropEffect
    const DWORD allEffects = DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK;
    const std::vector<std::wstring> srcSameVol = {L"C:\\SourceDir\\doc.txt"};
    const std::vector<std::wstring> srcCrossVol = {L"D:\\SourceDir\\doc.txt"};

    // Default: same-volume move, cross-volume copy
    EXPECT(ResolveStandardDropEffect(0, allEffects, srcSameVol, L"C:\\DestDir") == DROPEFFECT_MOVE);
    EXPECT(ResolveStandardDropEffect(0, allEffects, srcCrossVol, L"C:\\DestDir") == DROPEFFECT_COPY);

    // Modifier overrides: Shift = Move, Ctrl = Copy, Ctrl+Shift or Alt = Link
    EXPECT(ResolveStandardDropEffect(MK_SHIFT, allEffects, srcCrossVol, L"C:\\DestDir") ==
           DROPEFFECT_MOVE);
    EXPECT(ResolveStandardDropEffect(MK_CONTROL, allEffects, srcSameVol, L"C:\\DestDir") ==
           DROPEFFECT_COPY);
    EXPECT(ResolveStandardDropEffect(MK_CONTROL | MK_SHIFT, allEffects, srcSameVol, L"C:\\DestDir") ==
           DROPEFFECT_LINK);
    EXPECT(ResolveStandardDropEffect(MK_ALT, allEffects, srcSameVol, L"C:\\DestDir") ==
           DROPEFFECT_LINK);

    // Same-dir move guard => NONE; same-dir Ctrl+copy => COPY
    // Preferred DropAction (no modifier override): Copy / Move / WindowsDefault
    EXPECT(ResolveStandardDropEffect(0, allEffects, srcSameVol, L"C:\\DestDir",
                                     dbl::DropAction::Copy) == DROPEFFECT_COPY);
    EXPECT(ResolveStandardDropEffect(0, allEffects, srcCrossVol, L"C:\\DestDir",
                                     dbl::DropAction::Move) == DROPEFFECT_MOVE);
    // Explicit modifiers still override preferred DropAction
    EXPECT(ResolveStandardDropEffect(MK_SHIFT, allEffects, srcSameVol, L"C:\\DestDir",
                                     dbl::DropAction::Copy) == DROPEFFECT_MOVE);
    EXPECT(ResolveStandardDropEffect(MK_CONTROL, allEffects, srcCrossVol, L"C:\\DestDir",
                                     dbl::DropAction::Move) == DROPEFFECT_COPY);

    EXPECT(ResolveStandardDropEffect(0, allEffects, srcSameVol, L"C:\\SourceDir") ==
           DROPEFFECT_NONE);
    EXPECT(ResolveStandardDropEffect(MK_CONTROL, allEffects, srcSameVol, L"C:\\SourceDir") ==
           DROPEFFECT_COPY);

    // Self / descendant folder drop guard
    const std::vector<std::wstring> srcFolder = {L"C:\\ParentDir"};
    EXPECT(ResolveStandardDropEffect(0, allEffects, srcFolder, L"C:\\ParentDir\\Child") ==
           DROPEFFECT_NONE);
    EXPECT(ResolveStandardDropEffect(0, allEffects, srcFolder, L"C:\\ParentDir") ==
           DROPEFFECT_NONE);

    // Temp-dir enumeration skips desktop.ini & temp extensions
    const std::wstring tempDir = MakeTempTestDir();
    auto touchFile = [&](const std::wstring& name) {
        const std::wstring p = tempDir + L"\\" + name;
        HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            const char data[] = "x";
            DWORD written = 0;
            WriteFile(h, data, 1, &written, nullptr);
            CloseHandle(h);
        }
    };
    CreateDirectoryW((tempDir + L"\\SubFolder").c_str(), nullptr);
    touchFile(L"keep.txt");
    touchFile(L"desktop.ini");
    touchFile(L"partial.crdownload");
    touchFile(L"temp.tmp");

    const auto listed = EnumerateDirectory(tempDir, dbl::SortField::Name, true);
    EXPECT(listed.size() == 2);
    if (listed.size() == 2) {
        EXPECT(listed[0].isDirectory && listed[0].name == L"SubFolder");
        EXPECT(!listed[1].isDirectory && listed[1].name == L"keep.txt");
    }
    RemoveDirRecursive(tempDir);
}

void TestIconCacheKeys() {
    using namespace dbl::fs;

    // IsImageExtension
    EXPECT(IconCache::IsImageExtension(L".png") == true);
    EXPECT(IconCache::IsImageExtension(L".jpg") == true);
    EXPECT(IconCache::IsImageExtension(L".jpeg") == true);
    EXPECT(IconCache::IsImageExtension(L".bmp") == true);
    EXPECT(IconCache::IsImageExtension(L".webp") == true);
    EXPECT(IconCache::IsImageExtension(L".gif") == true);
    EXPECT(IconCache::IsImageExtension(L".txt") == false);
    EXPECT(IconCache::IsImageExtension(L".exe") == false);

    // IsPerPathIconExtension
    EXPECT(IconCache::IsPerPathIconExtension(L".exe") == true);
    EXPECT(IconCache::IsPerPathIconExtension(L".lnk") == true);
    EXPECT(IconCache::IsPerPathIconExtension(L".ico") == true);
    EXPECT(IconCache::IsPerPathIconExtension(L".url") == true);
    EXPECT(IconCache::IsPerPathIconExtension(L".txt") == false);
    EXPECT(IconCache::IsPerPathIconExtension(L".png") == false);

    // BuildCacheKey: shared for regular extensions, unique per path for .exe/thumb/custom folder
    dbl::FileEntry txtA;
    txtA.name = L"a.txt";
    txtA.fullPath = L"C:\\Dir\\a.txt";
    txtA.extension = L".txt";

    dbl::FileEntry txtB;
    txtB.name = L"b.txt";
    txtB.fullPath = L"C:\\Other\\b.txt";
    txtB.extension = L".txt";
    EXPECT(IconCache::BuildCacheKey(txtA, 48, false) ==
           IconCache::BuildCacheKey(txtB, 48, false));
    EXPECT(IconCache::BuildCacheKey(txtA, 48, false) !=
           IconCache::BuildCacheKey(txtA, 64, false));

    dbl::FileEntry exeA;
    exeA.name = L"app1.exe";
    exeA.fullPath = L"C:\\Dir\\app1.exe";
    exeA.extension = L".exe";

    dbl::FileEntry exeB;
    exeB.name = L"app2.exe";
    exeB.fullPath = L"C:\\Dir\\app2.exe";
    exeB.extension = L".exe";
    EXPECT(IconCache::BuildCacheKey(exeA, 48, false) !=
           IconCache::BuildCacheKey(exeB, 48, false));

    dbl::FileEntry imgA;
    imgA.name = L"1.png";
    imgA.fullPath = L"C:\\Dir\\1.png";
    imgA.extension = L".png";
    dbl::FileEntry imgB;
    imgB.name = L"2.png";
    imgB.fullPath = L"C:\\Dir\\2.png";
    imgB.extension = L".png";
    EXPECT(IconCache::BuildCacheKey(imgA, 64, true) !=
           IconCache::BuildCacheKey(imgB, 64, true));
    EXPECT(IconCache::BuildCacheKey(imgA, 64, false) ==
           IconCache::BuildCacheKey(imgB, 64, false));

    dbl::FileEntry dirA;
    dirA.name = L"f1";
    dirA.fullPath = L"C:\\Dir\\f1";
    dirA.isDirectory = true;
    dbl::FileEntry dirB;
    dirB.name = L"f2";
    dirB.fullPath = L"C:\\Dir\\f2";
    dirB.isDirectory = true;
    EXPECT(IconCache::BuildCacheKey(dirA, 48, false, false) ==
           IconCache::BuildCacheKey(dirB, 48, false, false));
    EXPECT(IconCache::BuildCacheKey(dirA, 48, false, true) !=
           IconCache::BuildCacheKey(dirB, 48, false, true));

    // Stats & TrimThumbnails / ClearAll sanity
    IconCache cache;
    const auto st0 = cache.GetStats();
    EXPECT(st0.iconCount == 0 && st0.thumbCount == 0 && st0.approxBytes == 0);
    cache.TrimThumbnails();
    cache.ClearAll();
    const auto st1 = cache.GetStats();
    EXPECT(st1.iconCount == 0 && st1.thumbCount == 0 && st1.approxBytes == 0);
}

void TestSnapCalculator() {
    using namespace dbl::win;

    const RECT workArea{0, 0, 1920, 1040};
    const HWND boxA = reinterpret_cast<HWND>(static_cast<uintptr_t>(0x1001));
    const HWND boxB = reinterpret_cast<HWND>(static_cast<uintptr_t>(0x1002));
    const std::vector<SnapTarget> emptyTargets;

    // 1. Work-area 4-edge snap with inset margin (spacing = 8)
    {
        // Near left edge
        const RECT rLeft{12, 200, 312, 500};
        const auto resL = ResolveMove(rLeft, emptyTargets, &workArea, 8, 12, 20);
        EXPECT(resL.horizontal.has_value());
        EXPECT(resL.horizontal->targetHwnd == nullptr);
        EXPECT(resL.horizontal->sourceEdge == SnapEdge::Left);
        EXPECT(resL.horizontal->usesSpacing == true);
        EXPECT(resL.horizontal->coordinate == 8);
        EXPECT(resL.bounds.left == 8 && resL.bounds.right == 308);
        EXPECT(!resL.vertical.has_value());

        // Dragged all the way past the physical left edge stays snapped inside the margin
        const RECT rPastLeft{-10, 200, 290, 500};
        const auto resPastL = ResolveMove(rPastLeft, emptyTargets, &workArea, 8, 12, 20);
        EXPECT(resPastL.horizontal.has_value());
        EXPECT(resPastL.horizontal->coordinate == 8);
        EXPECT(resPastL.bounds.left == 8 && resPastL.bounds.right == 308);

        // Right edge & bottom edge
        const RECT rRB{1616, 738, 1916, 1038};
        const auto resRB = ResolveMove(rRB, emptyTargets, &workArea, 8, 12, 20);
        EXPECT(resRB.horizontal.has_value());
        EXPECT(resRB.horizontal->sourceEdge == SnapEdge::Right);
        EXPECT(resRB.horizontal->coordinate == 1912);
        EXPECT(resRB.bounds.right == 1912 && resRB.bounds.left == 1612);
        EXPECT(resRB.vertical.has_value());
        EXPECT(resRB.vertical->sourceEdge == SnapEdge::Bottom);
        EXPECT(resRB.vertical->coordinate == 1032);
        EXPECT(resRB.bounds.bottom == 1032 && resRB.bounds.top == 732);

        // Top edge dragged into negative space still holds margin inset
        const RECT rTop{500, -5, 800, 295};
        const auto resTop = ResolveMove(rTop, emptyTargets, &workArea, 8, 12, 20);
        EXPECT(resTop.vertical.has_value());
        EXPECT(resTop.vertical->sourceEdge == SnapEdge::Top);
        EXPECT(resTop.vertical->coordinate == 8);
        EXPECT(resTop.bounds.top == 8 && resTop.bounds.bottom == 308);

        // Work-area margin when box nearly fills screen: inset = clamp(slack / 2, 0, spacing)
        const RECT huge{4, 100, 1914, 500}; // width 1910, slack = 10 => inset = 5 < spacing 8
        const auto resHuge = ResolveMove(huge, emptyTargets, &workArea, 8, 12, 20);
        EXPECT(resHuge.horizontal.has_value());
        EXPECT(resHuge.horizontal->coordinate == 5);
        EXPECT(resHuge.bounds.left == 5 && resHuge.bounds.right == 1915);
    }

    // 2. No snap when outside threshold
    {
        const std::vector<SnapTarget> targets{{RECT{200, 200, 500, 500}, boxA}};
        const RECT farAway{700, 600, 1000, 900};
        const auto res = ResolveMove(farAway, targets, &workArea, 6, 12, 20);
        EXPECT(!res.horizontal.has_value());
        EXPECT(!res.vertical.has_value());
        EXPECT(res.bounds.left == 700 && res.bounds.top == 600);
        EXPECT(res.bounds.right == 1000 && res.bounds.bottom == 900);
    }

    // 3. Box-to-box flush alignment & spaced docking
    {
        const std::vector<SnapTarget> targets{{RECT{200, 200, 500, 500}, boxA}};

        // Spaced docking: moving box left edge near boxA right edge + spacing (500 + 6 = 506)
        const RECT dockRight{511, 204, 811, 504};
        const auto resDock = ResolveMove(dockRight, targets, &workArea, 6, 12, 20);
        EXPECT(resDock.horizontal.has_value());
        EXPECT(resDock.horizontal->targetHwnd == boxA);
        EXPECT(resDock.horizontal->sourceEdge == SnapEdge::Left);
        EXPECT(resDock.horizontal->targetEdge == SnapEdge::Right);
        EXPECT(resDock.horizontal->usesSpacing == true);
        EXPECT(resDock.horizontal->coordinate == 506);
        EXPECT(resDock.bounds.left == 506 && resDock.bounds.right == 806);

        // Flush alignment on top edge (204 -> 200)
        EXPECT(resDock.vertical.has_value());
        EXPECT(resDock.vertical->targetHwnd == boxA);
        EXPECT(resDock.vertical->sourceEdge == SnapEdge::Top);
        EXPECT(resDock.vertical->targetEdge == SnapEdge::Top);
        EXPECT(resDock.vertical->usesSpacing == false);
        EXPECT(resDock.vertical->coordinate == 200);
        EXPECT(resDock.bounds.top == 200 && resDock.bounds.bottom == 500);

        // Spaced docking on top: moving box bottom edge near boxA top edge - spacing (200 - 6 = 194)
        const RECT dockAbove{203, -111, 503, 189};
        const auto resAbove = ResolveMove(dockAbove, targets, &workArea, 6, 12, 20);
        EXPECT(resAbove.horizontal.has_value());
        EXPECT(resAbove.horizontal->usesSpacing == false);
        EXPECT(resAbove.bounds.left == 200);
        EXPECT(resAbove.vertical.has_value());
        EXPECT(resAbove.vertical->sourceEdge == SnapEdge::Bottom);
        EXPECT(resAbove.vertical->targetEdge == SnapEdge::Top);
        EXPECT(resAbove.vertical->usesSpacing == true);
        EXPECT(resAbove.bounds.bottom == 194 && resAbove.bounds.top == -106);

        // Tie-breaking: Flush(2) > Spacing(1) > Edge(0) at equal delta
        const std::vector<SnapTarget> tieTargets{
            {RECT{200, 200, 500, 500}, boxA}, // flush left at x=200 (delta=0, priority=2)
            {RECT{100, 600, 194, 800}, boxB}, // right+6 at x=200 (delta=0, priority=1)
        };
        const RECT tieProposed{200, 250, 400, 450};
        const auto resTie = ResolveMove(tieProposed, tieTargets, &workArea, 6, 12, 20);
        EXPECT(resTie.horizontal.has_value());
        EXPECT(resTie.horizontal->targetHwnd == boxA);
        EXPECT(resTie.horizontal->usesSpacing == false);

        // Tie-breaking: Spacing(1) > WorkArea Edge(0) at equal delta
        const std::vector<SnapTarget> spacingVsEdgeTargets{
            {RECT{-100, 200, 0, 500}, boxB}, // right+6 at x=6 (delta=0, priority=1)
        };
        const RECT edgeTieProposed{6, 250, 206, 450}; // also at workArea.left+6 (delta=0, priority=0)
        const auto resEdgeTie = ResolveMove(edgeTieProposed, spacingVsEdgeTargets, &workArea, 6, 12, 20);
        EXPECT(resEdgeTie.horizontal.has_value());
        EXPECT(resEdgeTie.horizontal->targetHwnd == boxB);
        EXPECT(resEdgeTie.horizontal->usesSpacing == true);

        // Tie-breaking by perpendicular gap when delta & priority match
        const std::vector<SnapTarget> gapTargets{
            {RECT{200, 700, 500, 900}, boxA}, // far vertically
            {RECT{200, 220, 500, 420}, boxB}, // overlaps vertically (gap=0)
        };
        const RECT gapProposed{205, 250, 405, 450};
        const auto resGap = ResolveMove(gapProposed, gapTargets, &workArea, 6, 12, 20);
        EXPECT(resGap.horizontal.has_value());
        EXPECT(resGap.horizontal->targetHwnd == boxB);
    }

    // 4. Hysteresis: engage threshold vs release threshold
    {
        const std::vector<SnapTarget> targets{{RECT{200, 200, 500, 500}, boxA}};
        const RECT engagedRect{512, 200, 812, 500}; // 6px past 506 (within engage=10)
        const auto engaged = ResolveMove(engagedRect, targets, &workArea, 6, 10, 22);
        EXPECT(engaged.horizontal.has_value());
        EXPECT(engaged.bounds.left == 506);

        // Move to 522 (16px away from 506): exceeds engage(10) but within release(22)
        const RECT holdRect{522, 200, 822, 500};
        const auto withoutSticky = ResolveMove(holdRect, targets, &workArea, 6, 10, 22);
        EXPECT(!withoutSticky.horizontal.has_value());
        const auto withSticky = ResolveMove(
            holdRect, targets, &workArea, 6, 10, 22, engaged.horizontal, engaged.vertical);
        EXPECT(withSticky.horizontal.has_value());
        EXPECT(withSticky.horizontal->delta == 16);
        EXPECT(withSticky.bounds.left == 506);

        // Move to 530 (24px away from 506): exceeds release(22), releases snap
        const RECT releaseRect{530, 200, 830, 500};
        const auto released = ResolveMove(
            releaseRect, targets, &workArea, 6, 10, 22, engaged.horizontal, engaged.vertical);
        EXPECT(!released.horizontal.has_value());
        EXPECT(released.bounds.left == 530);

        // Sticky work-area match holds within release threshold and releases outside
        const RECT edgeStart{10, 200, 310, 500};
        const auto edgeEngaged = ResolveMove(edgeStart, emptyTargets, &workArea, 6, 10, 22);
        EXPECT(edgeEngaged.horizontal.has_value() && edgeEngaged.bounds.left == 6);
        const auto edgeHold = ResolveMove(
            RECT{24, 200, 324, 500}, emptyTargets, &workArea, 6, 10, 22, edgeEngaged.horizontal);
        EXPECT(edgeHold.horizontal.has_value() && edgeHold.bounds.left == 6);
        const auto edgeRelease = ResolveMove(
            RECT{30, 200, 330, 500}, emptyTargets, &workArea, 6, 10, 22, edgeEngaged.horizontal);
        EXPECT(!edgeRelease.horizontal.has_value() && edgeRelease.bounds.left == 30);
    }

    // 5. ResolveResizeEdge: right/bottom/left/top snap + min/max size guards
    {
        const std::vector<SnapTarget> targets{{RECT{600, 200, 900, 600}, boxA}};

        // Right edge snaps to boxA.left - spacing (600 - 8 = 592)
        const auto rRight = ResolveResizeEdge(
            RECT{200, 200, 588, 500}, SnapEdge::Right, targets, &workArea, 8, 12, 160, 800);
        EXPECT(rRight.has_value());
        EXPECT(rRight->targetHwnd == boxA);
        EXPECT(rRight->coordinate == 592);
        EXPECT(rRight->usesSpacing == true);

        // Bottom edge snaps flush to boxA.bottom (600)
        const auto rBottom = ResolveResizeEdge(
            RECT{200, 200, 500, 595}, SnapEdge::Bottom, targets, &workArea, 8, 12, 120, 800);
        EXPECT(rBottom.has_value());
        EXPECT(rBottom->targetHwnd == boxA);
        EXPECT(rBottom->coordinate == 600);
        EXPECT(rBottom->usesSpacing == false);

        // Left edge snaps to workArea.left + spacing (8)
        const auto rLeft = ResolveResizeEdge(
            RECT{14, 200, 400, 500}, SnapEdge::Left, emptyTargets, &workArea, 8, 12, 160, 800);
        EXPECT(rLeft.has_value());
        EXPECT(rLeft->targetHwnd == nullptr);
        EXPECT(rLeft->coordinate == 8);

        // Top edge snaps to boxA.top (200)
        const auto rTop = ResolveResizeEdge(
            RECT{200, 205, 500, 500}, SnapEdge::Top, targets, &workArea, 8, 12, 120, 800);
        EXPECT(rTop.has_value());
        EXPECT(rTop->targetHwnd == boxA);
        EXPECT(rTop->coordinate == 200);

        // Rejected when snapped width < minSizePx (592 - 480 = 112 < 160)
        const auto rTooSmall = ResolveResizeEdge(
            RECT{480, 200, 588, 500}, SnapEdge::Right, targets, &workArea, 8, 12, 160, 800);
        EXPECT(!rTooSmall.has_value());

        // Rejected when snapped width > maxSizePx (592 - 100 = 492 > 450)
        const auto rTooLarge = ResolveResizeEdge(
            RECT{100, 200, 588, 500}, SnapEdge::Right, targets, &workArea, 8, 12, 160, 450);
        EXPECT(!rTooLarge.has_value());

        // Negative spacing/threshold safely clamped to 0
        const auto rClamp = ResolveResizeEdge(
            RECT{200, 200, 600, 500}, SnapEdge::Right, targets, &workArea, -5, -1, 100, 800);
        EXPECT(rClamp.has_value() && rClamp->coordinate == 600);
    }
}

void TestDesktopDoubleClickStateMachine() {
    dbl::win::DoubleClickStateMachine sm(500, 4, 4);

    // First click on blank desktop never triggers
    EXPECT(!sm.Process(100, 100, 1000, true));
    // Second click within interval (300ms) and rect (<=2px) triggers
    EXPECT(sm.Process(102, 99, 1300, true));
    // State machine resets after firing, so third click starts a new sequence
    EXPECT(!sm.Process(102, 99, 1350, true));

    // Clicking non-blank area resets pending first click
    EXPECT(!sm.Process(200, 200, 2000, true));
    EXPECT(!sm.Process(200, 200, 2100, false));
    EXPECT(!sm.Process(200, 200, 2200, true));

    // Timeout (> 500ms) starts a new sequence instead of firing
    EXPECT(!sm.Process(200, 200, 2800, true));

    // Excessive distance (> 2px) starts a new sequence instead of firing
    EXPECT(!sm.Process(210, 200, 2900, true));
    EXPECT(sm.Process(211, 201, 3100, true));

    // Wrap-around uint32_t timestamps still work safely
    EXPECT(!sm.Process(50, 50, 0xFFFFFF00u, true));
    EXPECT(sm.Process(50, 50, 0x00000050u, true));

    // UpdateMetrics dynamically adjusts interval and DPI-scaled tolerance
    sm.UpdateMetrics(200, 12, 12);
    EXPECT(!sm.Process(100, 100, 5000, true));
    EXPECT(!sm.Process(105, 105, 5250, true)); // 250ms > 200ms => does not trigger, resets first click
    EXPECT(sm.Process(110, 110, 5400, true));  // delta=5 <= 6 and elapsed=150 <= 200 => triggers
}

void TestTaskbarAndShortcutDisplayHelpers() {
    // Taskbar / tray class detection
    EXPECT(dbl::win::IsTaskbarOrTrayClass(L"Shell_TrayWnd"));
    EXPECT(dbl::win::IsTaskbarOrTrayClass(L"shell_secondarytraywnd"));
    EXPECT(dbl::win::IsTaskbarOrTrayClass(L"NotifyIconOverflowWindow"));
    EXPECT(dbl::win::IsTaskbarOrTrayClass(L"TopLevelWindowForOverflowXamlIsland"));
    EXPECT(!dbl::win::IsTaskbarOrTrayClass(nullptr));
    EXPECT(!dbl::win::IsTaskbarOrTrayClass(L""));
    EXPECT(!dbl::win::IsTaskbarOrTrayClass(L"Progman"));
    EXPECT(!dbl::win::IsTaskbarOrTrayClass(L"WorkerW"));
    EXPECT(!dbl::win::IsTaskbarOrTrayClass(L"Chrome_WidgetWin_1"));
    EXPECT(!dbl::win::IsTaskbarOrTrayClass(L"DeskBoxLite_BoxWndClass"));
    EXPECT(!dbl::win::IsWindowAboveTaskbar(nullptr));

    // Hidden shortcut extensions (.lnk, .url, .pif, .website)
    EXPECT(dbl::fs::IsHiddenShortcutExtension(L".lnk"));
    EXPECT(dbl::fs::IsHiddenShortcutExtension(L".LNK"));
    EXPECT(dbl::fs::IsHiddenShortcutExtension(L".url"));
    EXPECT(dbl::fs::IsHiddenShortcutExtension(L".pif"));
    EXPECT(dbl::fs::IsHiddenShortcutExtension(L".website"));
    EXPECT(!dbl::fs::IsHiddenShortcutExtension(L".txt"));
    EXPECT(!dbl::fs::IsHiddenShortcutExtension(L".exe"));
    EXPECT(!dbl::fs::IsHiddenShortcutExtension(L""));

    // Display name formatting always hides shortcut extensions even when showFileExtensions == true
    EXPECT(dbl::fs::FormatEntryDisplayName(L"Google Chrome.lnk", L".lnk", false, true) == L"Google Chrome");
    EXPECT(dbl::fs::FormatEntryDisplayName(L"Keil uVision5.LNK", L".lnk", false, true) == L"Keil uVision5");
    EXPECT(dbl::fs::FormatEntryDisplayName(L"极限竞速：地平线 5.url", L".url", false, true) == L"极限竞速：地平线 5");
    EXPECT(dbl::fs::FormatEntryDisplayName(L"notes.txt", L".txt", false, true) == L"notes.txt");
    EXPECT(dbl::fs::FormatEntryDisplayName(L"notes.txt", L".txt", false, false) == L"notes");
    EXPECT(dbl::fs::FormatEntryDisplayName(L"folder.lnk", L".lnk", true, false) == L"folder.lnk");

    // Inline rename preserves hidden shortcut extensions when user omits them
    EXPECT(dbl::fs::RestoreHiddenShortcutExtension(L"Chrome.lnk", L"Google Chrome") == L"Google Chrome.lnk");
    EXPECT(dbl::fs::RestoreHiddenShortcutExtension(L"Keil.LNK", L"Keil 5") == L"Keil 5.LNK");
    EXPECT(dbl::fs::RestoreHiddenShortcutExtension(L"Chrome.lnk", L"My.lnk") == L"My.lnk");
    EXPECT(dbl::fs::RestoreHiddenShortcutExtension(L"Game.url", L"Forza 5") == L"Forza 5.url");
    EXPECT(dbl::fs::RestoreHiddenShortcutExtension(L"notes.txt", L"readme.md") == L"readme.md");

    // Recycle Bin shortcut detection
    EXPECT(dbl::fs::IsRecycleBinShortcutSpec(L"C:\\Windows\\explorer.exe", L"shell:::{645FF040-5081-101B-9F08-00AA002F954E}"));
    EXPECT(dbl::fs::IsRecycleBinShortcutSpec(L"", L"::{645ff040-5081-101b-9f08-00aa002f954e}"));
    EXPECT(dbl::fs::IsRecycleBinShortcutSpec(L"shell:::{645FF040-5081-101B-9F08-00AA002F954E}", L""));
    EXPECT(!dbl::fs::IsRecycleBinShortcutSpec(L"C:\\Windows\\explorer.exe", L"shell:::{20D04FE0-3AEA-1069-A2D8-08002B30309D}"));
    EXPECT(!dbl::fs::IsRecycleBinShortcutSpec(L"C:\\Windows\\explorer.exe", L"shell:::{5399E694-6CE5-4D6C-8FCE-1D8870FDCBA0}"));
    EXPECT(!dbl::fs::IsRecycleBinShortcutSpec(L"", L""));

    // AreAllPathsInDirectory pure path checks
    EXPECT(dbl::fs::AreAllPathsInDirectory({L"C:\\Docs\\a.txt", L"C:\\docs\\b.pdf"}, L"C:\\Docs"));
    EXPECT(!dbl::fs::AreAllPathsInDirectory({L"C:\\Docs\\a.txt", L"D:\\Other\\b.pdf"}, L"C:\\Docs"));
    EXPECT(!dbl::fs::AreAllPathsInDirectory({}, L"C:\\Docs"));
}

void TestRaiseWindowGroup() {
    auto rankOf = [](HWND target) -> int {
        int r = 0;
        for (HWND cur = GetTopWindow(nullptr); cur != nullptr; cur = GetWindow(cur, GW_HWNDNEXT)) {
            if (cur == target) return r;
            ++r;
        }
        return -1;
    };

    HWND app = CreateWindowExW(0, L"STATIC", L"DBLTestApp", WS_POPUP,
                               100, 100, 180, 180, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    HWND b0 = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"DBLTestBox0", WS_POPUP,
                              300, 100, 120, 120, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    HWND b1 = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"DBLTestBox1", WS_POPUP,
                              440, 100, 120, 120, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!app || !b0 || !b1) {
        if (b1) DestroyWindow(b1);
        if (b0) DestroyWindow(b0);
        if (app) DestroyWindow(app);
        EXPECT(false);
        return;
    }

    ShowWindow(b0, SW_SHOWNOACTIVATE);
    ShowWindow(app, SW_SHOWNOACTIVATE);
    ShowWindow(b1, SW_SHOWNOACTIVATE);

    // Intentionally sandwich `app` between `b0` and `b1`.
    SetWindowPos(b0, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(app, b0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(b1, app, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    std::vector<HWND> group{b0, b1};
    EXPECT(dbl::win::AreWindowsSplitByOtherWindow(group));

    // Non-topmost cohesive group raise (DynamicDesktop click/reveal)
    dbl::win::RaiseWindowGroup(group, b0, false, false);
    EXPECT(!dbl::win::AreWindowsSplitByOtherWindow(group));
    EXPECT(!dbl::win::IsWindowTopMost(b0));
    EXPECT(!dbl::win::IsWindowTopMost(b1));
    EXPECT(rankOf(b0) >= 0 && rankOf(b1) >= 0 && rankOf(app) >= 0);
    EXPECT(rankOf(b0) < rankOf(app));
    EXPECT(rankOf(b1) < rankOf(app));

    // Re-sandwich `app` and test topmost cohesive raise (QuickReveal)
    SetWindowPos(b0, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(app, b0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(b1, app, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    EXPECT(dbl::win::AreWindowsSplitByOtherWindow(group));

    dbl::win::RaiseWindowGroup(group, b0, true, false);
    EXPECT(!dbl::win::AreWindowsSplitByOtherWindow(group));
    EXPECT(rankOf(b0) < rankOf(app));
    EXPECT(rankOf(b1) < rankOf(app));
    EXPECT(!dbl::win::IsWindowAboveTaskbar(b0));
    EXPECT(!dbl::win::IsWindowAboveTaskbar(b1));

    // Place boxes directly underneath `app` (simulating newly opened Explorer/app window from QuickReveal)
    SetWindowPos(b0, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(b1, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    dbl::win::PlaceWindowGroupBelow(group, app);
    EXPECT(!dbl::win::AreWindowsSplitByOtherWindow(group));
    EXPECT(!dbl::win::IsWindowTopMost(b0));
    EXPECT(!dbl::win::IsWindowTopMost(b1));
    EXPECT(dbl::win::AreWindowsBelowAnchor(group, app));
    EXPECT(rankOf(app) < rankOf(b0));
    EXPECT(rankOf(b0) < rankOf(b1));

    // Verify reversed order (b1 first, b0 second) also stays unsplit directly below `app`
    SetWindowPos(b0, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SetWindowPos(b1, app, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    dbl::win::PlaceWindowGroupBelow({b1, b0}, app);
    EXPECT(!dbl::win::AreWindowsSplitByOtherWindow(group));
    EXPECT(!dbl::win::IsWindowTopMost(b0));
    EXPECT(!dbl::win::IsWindowTopMost(b1));
    EXPECT(dbl::win::AreWindowsBelowAnchor(group, app));
    EXPECT(rankOf(app) < rankOf(b1));
    EXPECT(rankOf(b1) < rankOf(b0));

    // Monitor filter and guest window placement above QuickReveal group
    const auto sameMon = dbl::win::FilterWindowsOnMonitor(group, b0);
    EXPECT(sameMon.size() == 2);
    dbl::win::RaiseWindowGroup(group, b0, true, false);
    dbl::win::PlaceWindowAboveGroup(app, group, true);
    EXPECT(dbl::win::IsWindowTopMost(app));
    EXPECT(!dbl::win::IsWindowAboveTaskbar(app));
    EXPECT(rankOf(app) < rankOf(b0));
    EXPECT(rankOf(app) < rankOf(b1));
    dbl::win::EnsureTopMostBelowTaskbar(app, false);
    EXPECT(!dbl::win::IsWindowTopMost(app));

    DestroyWindow(b1);
    DestroyWindow(b0);
    DestroyWindow(app);
}

} // namespace

int main() {
    TestJsonRoundTrip();
    TestConfigStoreAtomicSaveLoad();
    TestTypesHelpers();
    TestAnimationMath();
    TestFileOperations();
    TestIconCacheKeys();
    TestSnapCalculator();
    TestDesktopDoubleClickStateMachine();
    TestTaskbarAndShortcutDisplayHelpers();
    TestRaiseWindowGroup();

    std::cout << "Core tests finished: " << g_passed << " passed, " << g_failed << " failed.\n";
    return (g_failed == 0) ? 0 : 1;
}
