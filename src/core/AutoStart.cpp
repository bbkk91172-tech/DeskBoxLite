#include "core/AutoStart.h"

#include <windows.h>

#include <cstdint>

namespace dbl {

namespace {

std::wstring GetCurrentExePath() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len =
            GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (len == 0) {
            return {};
        }
        if (len < path.size()) {
            path.resize(len);
            return path;
        }
        if (path.size() >= 32768) {
            path.resize(len);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

bool ReadRunCommand(std::wstring& outCmd) {
    outCmd.clear();
    DWORD type = 0;
    DWORD size = 0;
    LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        AutoStart::kRunKeyPath,
        AutoStart::kValueName,
        RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
        &type,
        nullptr,
        &size);
    if (st != ERROR_SUCCESS || size <= sizeof(wchar_t)) {
        return false;
    }
    outCmd.resize(size / sizeof(wchar_t), L'\0');
    st = RegGetValueW(
        HKEY_CURRENT_USER,
        AutoStart::kRunKeyPath,
        AutoStart::kValueName,
        RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
        &type,
        outCmd.data(),
        &size);
    if (st != ERROR_SUCCESS) {
        outCmd.clear();
        return false;
    }
    outCmd.resize(wcslen(outCmd.c_str()));
    return !outCmd.empty();
}

std::wstring ExtractCommandExePath(const std::wstring& cmd) {
    size_t i = 0;
    while (i < cmd.size() && (cmd[i] == L' ' || cmd[i] == L'\t')) ++i;
    if (i >= cmd.size()) return {};
    if (cmd[i] == L'"') {
        size_t end = cmd.find(L'"', i + 1);
        return (end == std::wstring::npos) ? cmd.substr(i + 1) : cmd.substr(i + 1, end - i - 1);
    }
    size_t end = cmd.find_first_of(L" \t", i);
    return (end == std::wstring::npos) ? cmd.substr(i) : cmd.substr(i, end - i);
}

void ClearDisabledStartupApproved() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, AutoStart::kApprovedKeyPath, 0,
                      KEY_READ | KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return;
    }

    DWORD type = 0;
    DWORD size = 0;
    if (RegQueryValueExW(hKey, AutoStart::kValueName, nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
        type == REG_BINARY && size >= 1) {
        std::wstring buf(std::max<DWORD>(12, (size + 1) / 2), L'\0');
        BYTE* bytes = reinterpret_cast<BYTE*>(buf.data());
        DWORD readSize = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
        if (RegQueryValueExW(hKey, AutoStart::kValueName, nullptr, &type, bytes, &readSize) == ERROR_SUCCESS &&
            type == REG_BINARY && readSize >= 1 && (bytes[0] & 0x01) != 0) {
            BYTE enabledData[12] = {};
            enabledData[0] = 0x02;
            RegSetValueExW(hKey, AutoStart::kValueName, 0, REG_BINARY, enabledData, sizeof(enabledData));
        }
    }
    RegCloseKey(hKey);
}

} // namespace

std::wstring AutoStart::BuildStartupCommand(const std::wstring& exePath, bool silent) {
    std::wstring cmd = L"\"" + exePath + L"\"";
    if (silent) {
        cmd += L" --startup";
    }
    return cmd;
}

bool AutoStart::IsDisabledByStartupApproved() {
    BYTE data[16] = {};
    DWORD size = sizeof(data);
    const LSTATUS st = RegGetValueW(
        HKEY_CURRENT_USER,
        kApprovedKeyPath,
        kValueName,
        RRF_RT_REG_BINARY,
        nullptr,
        data,
        &size);
    if (st != ERROR_SUCCESS || size < 1) {
        return false;
    }
    // Windows uses odd values (e.g. 0x03) in byte 0 for Disabled, even (0x02) for Enabled.
    return (data[0] & 0x01) != 0;
}

bool AutoStart::IsEnabled() {
    std::wstring cmd;
    if (!ReadRunCommand(cmd)) {
        return false;
    }
    const std::wstring registeredExe = ExtractCommandExePath(cmd);
    const std::wstring currentExe = GetCurrentExePath();
    if (registeredExe.empty() || currentExe.empty()) {
        return false;
    }
    if (CompareStringOrdinal(registeredExe.c_str(), -1, currentExe.c_str(), -1, TRUE) != CSTR_EQUAL) {
        return false;
    }
    return !IsDisabledByStartupApproved();
}

void AutoStart::RemoveStartupApprovedValue() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kApprovedKeyPath, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, kValueName);
        RegCloseKey(hKey);
    }
}

bool AutoStart::SetEnabled(bool enabled, bool silent) {
    HKEY hKey = nullptr;
    const LSTATUS openStatus = RegCreateKeyExW(
        HKEY_CURRENT_USER,
        kRunKeyPath,
        0,
        nullptr,
        REG_OPTION_NON_VOLATILE,
        KEY_SET_VALUE,
        nullptr,
        &hKey,
        nullptr);
    if (openStatus != ERROR_SUCCESS) {
        return false;
    }

    bool ok = false;
    if (enabled) {
        const std::wstring exePath = GetCurrentExePath();
        if (!exePath.empty()) {
            const std::wstring cmd = BuildStartupCommand(exePath, silent);
            const DWORD bytes = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));
            ok = (RegSetValueExW(
                      hKey,
                      kValueName,
                      0,
                      REG_SZ,
                      reinterpret_cast<const BYTE*>(cmd.c_str()),
                      bytes) == ERROR_SUCCESS);
            if (ok) {
                ClearDisabledStartupApproved();
            }
        }
    } else {
        const LSTATUS delStatus = RegDeleteValueW(hKey, kValueName);
        ok = (delStatus == ERROR_SUCCESS || delStatus == ERROR_FILE_NOT_FOUND);
    }

    RegCloseKey(hKey);
    return ok;
}

} // namespace dbl
