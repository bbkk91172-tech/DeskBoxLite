#pragma once

#include <string>

namespace dbl {

// Manages HKCU\Software\Microsoft\Windows\CurrentVersion\Run\DeskBoxLite
// and checks StartupApproved\Run state.
class AutoStart {
public:
    static constexpr const wchar_t* kValueName = L"DeskBoxLite";
    static constexpr const wchar_t* kRunKeyPath =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
    static constexpr const wchar_t* kApprovedKeyPath =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

    // Returns the command line registered for auto-start: "<exePath>" (with optional --startup)
    static std::wstring BuildStartupCommand(const std::wstring& exePath, bool silent = true);

    // Returns true if the Run entry exists and is not disabled in StartupApproved\Run.
    static bool IsEnabled();

    // Enables or disables auto-start in HKCU Run. When enabling, also clears a
    // disabled flag in StartupApproved\Run if present.
    static bool SetEnabled(bool enabled, bool silent = true);

    // Checks whether StartupApproved\Run explicitly disables the entry.
    static bool IsDisabledByStartupApproved();

    // Removes the StartupApproved\Run entry (used by uninstaller).
    static void RemoveStartupApprovedValue();
};

} // namespace dbl
