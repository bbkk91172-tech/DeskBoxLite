#pragma once

#include "core/Types.h"

#include <string>
#include <vector>

namespace dbl {

class ConfigStore {
public:
    ConfigStore();
    explicit ConfigStore(std::wstring dataDir);

    const std::wstring& GetDataDir() const { return dataDir_; }
    std::wstring GetSettingsPath() const;
    std::wstring GetBoxesPath() const;

    bool EnsureDataDirectory() const;

    AppSettings LoadSettings() const;
    bool SaveSettings(const AppSettings& settings) const;

    std::vector<BoxConfig> LoadBoxes() const;
    bool SaveBoxes(const std::vector<BoxConfig>& boxes) const;

private:
    std::wstring dataDir_;

    static bool WriteFileAtomic(const std::wstring& path, const std::string& utf8Content);
    static bool ReadFileUtf8(const std::wstring& path, std::string& outContent);
};

} // namespace dbl
