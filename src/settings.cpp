#include "settings.h"

#include <windows.h>

#include <algorithm>
#include <vector>

#include "logging.h"

namespace {

constexpr wchar_t kSettingsKey[] = L"SOFTWARE\\HelaRoro\\FlickSnap";
constexpr wchar_t kRunKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValueName[] = L"FlickSnap";
constexpr DWORD kSettingsVersion = 5;

int ClampInt(int value, int low, int high) {
    return std::max(low, std::min(high, value));
}

DWORD ReadDword(HKEY key, const wchar_t* name, DWORD fallback) {
    DWORD type = 0;
    DWORD value = 0;
    DWORD size = static_cast<DWORD>(sizeof(value));
    const LONG result =
        RegQueryValueExW(key, name, nullptr, &type,
                         reinterpret_cast<BYTE*>(&value), &size);
    if (result != ERROR_SUCCESS || type != REG_DWORD ||
        size != sizeof(value)) {
        return fallback;
    }
    return value;
}

bool WriteDword(HKEY key, const wchar_t* name, DWORD value) {
    const LONG result =
        RegSetValueExW(key, name, 0, REG_DWORD,
                       reinterpret_cast<const BYTE*>(&value),
                       static_cast<DWORD>(sizeof(value)));
    if (result != ERROR_SUCCESS) {
        LOGW(L"写注册表失败：%ls（错误码 %ld）", name,
             static_cast<long>(result));
        return false;
    }
    return true;
}

}  // namespace

std::wstring GetExecutablePath() {
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const DWORD length =
            GetModuleFileNameW(nullptr, buffer.data(),
                               static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return std::wstring();
        }
        if (length < buffer.size() - 1) {
            return std::wstring(buffer.data(), length);
        }
        if (buffer.size() >= 32768) {
            return std::wstring(buffer.data(), length);
        }
        buffer.resize(buffer.size() * 2);
    }
}

Settings LoadSettings() {
    Settings settings;

    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_QUERY_VALUE,
                      &key) != ERROR_SUCCESS) {
        LOGI(L"未找到已保存的设置，使用默认值");
        return settings;
    }

    settings.enabled = ReadDword(key, L"Enabled", 1) != 0;
    settings.minDistancePx = ClampInt(
        static_cast<int>(ReadDword(key, L"MinDistance", 100)), 40, 1000);
    settings.minSpeedPxPerSecond = ClampInt(
        static_cast<int>(ReadDword(key, L"MinSpeed", 1000)), 100, 5000);
    settings.snapLeft = ReadDword(key, L"SnapLeft", 1) != 0;
    settings.snapRight = ReadDword(key, L"SnapRight", 1) != 0;
    settings.snapMaximize = ReadDword(key, L"SnapMaximize", 1) != 0;
    settings.snapMinimize = ReadDword(key, L"SnapMinimize", 1) != 0;
    settings.logEnabled = ReadDword(key, L"LogEnabled", 0) != 0;
    const DWORD level = ReadDword(key, L"LogLevel", kLogLevelInfo);
    settings.logLevel = level <= kLogLevelError ? level : kLogLevelInfo;

    // The first FlickSnap build used 600 as the default speed.  Migrate that
    // exact old default once, otherwise normal window drags remain too easy
    // to mistake for flicks for users who had saved settings.
    if (ReadDword(key, L"Version", 0) < 2 &&
        settings.minDistancePx == 100 &&
        settings.minSpeedPxPerSecond == 600) {
        settings.minSpeedPxPerSecond = 1000;
    }

    RegCloseKey(key);
    LOGI(L"设置已加载：启用=%d 距离=%d 速度=%d 左=%d 右=%d 上=%d 下=%d 日志=%d/%lu",
         settings.enabled ? 1 : 0, settings.minDistancePx,
         settings.minSpeedPxPerSecond, settings.snapLeft ? 1 : 0,
         settings.snapRight ? 1 : 0, settings.snapMaximize ? 1 : 0,
         settings.snapMinimize ? 1 : 0, settings.logEnabled ? 1 : 0,
         static_cast<unsigned long>(settings.logLevel));
    return settings;
}

bool SaveSettings(const Settings& settings) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, 0,
                        KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS) {
        LOGE(L"打开设置注册表键失败");
        return false;
    }

    // 每个值单独写入：某个值写不进去时其余值仍会保存（与 SingleStart 一致）
    bool ok = true;
    const struct {
        const wchar_t* name;
        DWORD value;
    } values[] = {
        {L"Version", kSettingsVersion},
        {L"Enabled", settings.enabled ? 1u : 0u},
        {L"MinDistance", static_cast<DWORD>(settings.minDistancePx)},
        {L"MinSpeed", static_cast<DWORD>(settings.minSpeedPxPerSecond)},
        {L"SnapLeft", settings.snapLeft ? 1u : 0u},
        {L"SnapRight", settings.snapRight ? 1u : 0u},
        {L"SnapMaximize", settings.snapMaximize ? 1u : 0u},
        {L"SnapMinimize", settings.snapMinimize ? 1u : 0u},
        {L"LogEnabled", settings.logEnabled ? 1u : 0u},
        {L"LogLevel", settings.logLevel},
    };
    for (const auto& entry : values) {
        if (!WriteDword(key, entry.name, entry.value)) {
            ok = false;
        }
    }

    RegCloseKey(key);
    if (ok) {
        LOGI(L"设置已保存：启用=%d 距离=%d 速度=%d 左=%d 右=%d 上=%d 下=%d 日志=%d/%lu",
             settings.enabled ? 1 : 0, settings.minDistancePx,
             settings.minSpeedPxPerSecond, settings.snapLeft ? 1 : 0,
             settings.snapRight ? 1 : 0, settings.snapMaximize ? 1 : 0,
             settings.snapMinimize ? 1 : 0, settings.logEnabled ? 1 : 0,
             static_cast<unsigned long>(settings.logLevel));
    } else {
        LOGE(L"设置保存失败（部分值可能未写入）");
    }
    return ok;
}

bool IsAutoStartEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &key) !=
        ERROR_SUCCESS) {
        return false;
    }

    wchar_t value[1024]{};
    DWORD type = 0;
    DWORD size = static_cast<DWORD>(sizeof(value));
    const LONG result =
        RegQueryValueExW(key, kRunValueName, nullptr, &type,
                         reinterpret_cast<BYTE*>(value), &size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS && type == REG_SZ && size > sizeof(wchar_t);
}

bool SetAutoStart(bool enabled) {
    HKEY key = nullptr;
    const LONG openResult = RegCreateKeyExW(
        HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
        nullptr);
    if (openResult != ERROR_SUCCESS) {
        LOGW(L"打开开机自启注册表键失败（错误码 %ld）",
             static_cast<long>(openResult));
        return false;
    }

    LONG result = ERROR_SUCCESS;
    if (enabled) {
        std::wstring command = L"\"";
        command += GetExecutablePath();
        command += L"\"";
        result = RegSetValueExW(
            key, kRunValueName, 0, REG_SZ,
            reinterpret_cast<const BYTE*>(command.c_str()),
            static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    } else {
        result = RegDeleteValueW(key, kRunValueName);
        if (result == ERROR_FILE_NOT_FOUND) {
            result = ERROR_SUCCESS;
        }
    }

    RegCloseKey(key);
    if (result != ERROR_SUCCESS) {
        LOGW(L"开机自启写入失败（错误码 %ld）", static_cast<long>(result));
        return false;
    }
    LOGI(L"开机自启已%ls", enabled ? L"启用" : L"关闭");
    return true;
}
