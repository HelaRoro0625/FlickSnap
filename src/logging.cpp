// logging.cpp - 运行日志（设置里可开关、可选级别，也可由命令行临时覆盖）
//
// 日志写到程序所在目录的 FlickSnap.log（不可写时退回 %TEMP%），UTF-16LE 带 BOM，
// 记事本可直接打开。单文件超过 1 MB 时在本次运行首次写入前轮转为 FlickSnap.log.old。
//
// 设置里的“启用日志记录 / 日志级别”在关闭设置窗口保存后即时生效；
// 命令行 /log:debug（或 --log=debug）只对本次运行生效，并忽略设置里的开关与级别。
// 环境变量 FLICKSNAP_DEBUG_LOG=<路径> 仍然保留：指定日志文件并强制打开 debug 级别。
#include "logging.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <vector>

namespace {

CRITICAL_SECTION g_logLock;
bool g_logLockReady = false;
volatile LONG g_logEnabled = 0;
volatile LONG g_logLevel = static_cast<LONG>(kLogLevelInfo);
volatile LONG g_logOverride = 0;
std::wstring g_logPath;
bool g_logPathReady = false;
bool g_logRotated = false;

const wchar_t* LevelTag(DWORD level) {
    switch (level) {
        case kLogLevelDebug:
            return L"DEBUG";
        case kLogLevelWarning:
            return L"WARN ";
        case kLogLevelError:
            return L"ERROR";
        default:
            return L"INFO ";
    }
}

std::wstring ExeDirectory() {
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const DWORD length = GetModuleFileNameW(
            nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return std::wstring();
        }
        if (length < buffer.size() - 1) {
            std::wstring path(buffer.data(), length);
            const size_t slash = path.find_last_of(L"\\/");
            return slash == std::wstring::npos ? std::wstring()
                                               : path.substr(0, slash);
        }
        if (buffer.size() >= 32768) {
            return std::wstring();
        }
        buffer.resize(buffer.size() * 2);
    }
}

std::wstring Lower(const std::wstring& text) {
    std::wstring result = text;
    for (wchar_t& c : result) {
        c = static_cast<wchar_t>(towlower(c));
    }
    return result;
}

bool StartsWith(const std::wstring& text, const wchar_t* prefix) {
    const size_t length = wcslen(prefix);
    return text.size() >= length && text.compare(0, length, prefix) == 0;
}

// 解析日志文件路径（在锁内调用）：优先程序目录，不可写时退回 %TEMP%
const std::wstring& LogPathLocked() {
    if (g_logPathReady) {
        return g_logPath;
    }

    std::wstring path = ExeDirectory() + L"\\FlickSnap.log";
    HANDLE file = CreateFileW(path.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        CloseHandle(file);
        g_logPath = path;
    } else {
        wchar_t temp[MAX_PATH] = {};
        GetTempPathW(MAX_PATH, temp);
        g_logPath = std::wstring(temp) + L"FlickSnap.log";
    }
    g_logPathReady = true;
    return g_logPath;
}

// 单文件超过 1 MB 时轮转一次（在锁内调用，本次运行只尝试一次）
void RotateIfNeededLocked() {
    if (g_logRotated) {
        return;
    }
    g_logRotated = true;

    const std::wstring& path = LogPathLocked();
    HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    LARGE_INTEGER size{};
    const BOOL ok = GetFileSizeEx(file, &size);
    CloseHandle(file);
    if (!ok || size.QuadPart <= 1024 * 1024) {
        return;
    }

    const std::wstring oldPath = path + L".old";
    DeleteFileW(oldPath.c_str());
    MoveFileW(path.c_str(), oldPath.c_str());  // 失败就继续追加，不影响记录
}

// 把 "debug" / "info" / "warning" / "error" / "off" 解析为开关与级别
bool ParseLevelToken(const std::wstring& raw, bool* enabled, DWORD* level) {
    const std::wstring token = Lower(raw);
    if (token == L"debug" || token == L"d") {
        *enabled = true;
        *level = kLogLevelDebug;
        return true;
    }
    if (token == L"info" || token == L"information" || token == L"i") {
        *enabled = true;
        *level = kLogLevelInfo;
        return true;
    }
    if (token == L"warning" || token == L"warn" || token == L"w") {
        *enabled = true;
        *level = kLogLevelWarning;
        return true;
    }
    if (token == L"error" || token == L"err" || token == L"e") {
        *enabled = true;
        *level = kLogLevelError;
        return true;
    }
    if (token == L"off" || token == L"none" || token == L"disable" ||
        token == L"0") {
        *enabled = false;
        *level = kLogLevelInfo;
        return true;
    }
    return false;
}

void SplitArgs(const std::wstring& text, std::vector<std::wstring>* out) {
    size_t index = 0;
    while (index < text.size()) {
        while (index < text.size() && iswspace(text[index])) {
            ++index;
        }
        if (index >= text.size()) {
            break;
        }
        std::wstring token;
        if (text[index] == L'"') {
            ++index;
            while (index < text.size() && text[index] != L'"') {
                token += text[index++];
            }
            if (index < text.size()) {
                ++index;
            }
        } else {
            while (index < text.size() && !iswspace(text[index])) {
                token += text[index++];
            }
        }
        out->push_back(token);
    }
}

// 环境变量 FLICKSNAP_DEBUG_LOG：指定日志文件并强制 debug 级别
bool ApplyEnvironmentOverride() {
    wchar_t path[MAX_PATH] = {};
    const DWORD length =
        GetEnvironmentVariableW(L"FLICKSNAP_DEBUG_LOG", path, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return false;
    }

    EnterCriticalSection(&g_logLock);
    g_logPath.assign(path, length);
    g_logPathReady = true;
    g_logRotated = false;  // 环境变量指定的文件不轮转，直接覆盖式续写
    LeaveCriticalSection(&g_logLock);

    InterlockedExchange(&g_logOverride, 1);
    LogSetRuntime(true, kLogLevelDebug);
    return true;
}

}  // namespace

void LogInit() {
    if (g_logLockReady) {
        return;
    }
    InitializeCriticalSection(&g_logLock);
    g_logLockReady = true;
    ApplyEnvironmentOverride();
}

void LogShutdown() {
    // 进程即将退出：只关闭记录，不销毁锁，避免并发访问已销毁的临界区。
    InterlockedExchange(&g_logEnabled, 0);
}

void LogSetRuntime(bool enabled, DWORD level) {
    if (level > kLogLevelError) {
        level = kLogLevelInfo;
    }
    InterlockedExchange(&g_logLevel, static_cast<LONG>(level));
    InterlockedExchange(&g_logEnabled, enabled ? 1 : 0);
}

bool LogCommandLineOverride() {
    return InterlockedCompareExchange(&g_logOverride, 0, 0) != 0;
}

bool LogIsEnabled() {
    return InterlockedCompareExchange(&g_logEnabled, 0, 0) != 0;
}

void LogApplySettings(bool enabled, DWORD level) {
    if (LogCommandLineOverride()) {
        return;
    }
    LogSetRuntime(enabled, level);
}

bool LogParseCommandLine(const wchar_t* cmdLine) {
    if (cmdLine == nullptr) {
        return false;
    }

    std::vector<std::wstring> args;
    SplitArgs(cmdLine, &args);

    bool found = false;
    bool enabled = true;
    DWORD level = kLogLevelInfo;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring token = Lower(args[i]);
        std::wstring value;
        bool hasValue = false;

        if (StartsWith(token, L"--log=")) {
            value = token.substr(6);
            hasValue = true;
        } else if (StartsWith(token, L"/log=")) {
            value = token.substr(5);
            hasValue = true;
        } else if (StartsWith(token, L"/log:")) {
            value = token.substr(5);
            hasValue = true;
        } else if (StartsWith(token, L"-log=")) {
            value = token.substr(5);
            hasValue = true;
        } else if (StartsWith(token, L"-log:")) {
            value = token.substr(5);
            hasValue = true;
        } else if (token == L"--log" || token == L"/log" ||
                   token == L"-log") {
            if (i + 1 < args.size()) {
                value = args[++i];
                hasValue = true;
            }
        }

        if (!hasValue) {
            continue;
        }

        bool tokenEnabled = true;
        DWORD tokenLevel = kLogLevelInfo;
        if (ParseLevelToken(value, &tokenEnabled, &tokenLevel)) {
            found = true;
            enabled = tokenEnabled;
            level = tokenLevel;
        }
    }

    if (found) {
        InterlockedExchange(&g_logOverride, 1);
        LogSetRuntime(enabled, level);
    }
    return found;
}

std::wstring LogFilePath() {
    if (!g_logLockReady) {
        return std::wstring();
    }
    std::wstring path;
    EnterCriticalSection(&g_logLock);
    path = LogPathLocked();
    LeaveCriticalSection(&g_logLock);
    return path;
}

void LogWrite(DWORD level, const wchar_t* format, ...) {
    if (!g_logLockReady) {
        return;
    }
    if (InterlockedCompareExchange(&g_logEnabled, 0, 0) == 0) {
        return;
    }
    if (static_cast<LONG>(level) <
        InterlockedCompareExchange(&g_logLevel, 0, 0)) {
        return;
    }

    wchar_t message[4096] = {};
    va_list args;
    va_start(args, format);
    const int written = _vsnwprintf(message, 4094, format, args);
    va_end(args);
    if (written < 0 || written >= 4094) {
        message[4094] = L'\0';
    }

    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t head[160] = {};
    wsprintfW(head,
              L"[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] [pid:%lu tid:%lu] ",
              time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute,
              time.wSecond, time.wMilliseconds, LevelTag(level),
              static_cast<unsigned long>(GetCurrentProcessId()),
              static_cast<unsigned long>(GetCurrentThreadId()));

    const std::wstring line = std::wstring(head) + message + L"\r\n";

    EnterCriticalSection(&g_logLock);
    RotateIfNeededLocked();
    HANDLE file = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        LARGE_INTEGER size{};
        if (GetFileSizeEx(file, &size) && size.QuadPart == 0) {
            // 空文件先写 UTF-16LE BOM，方便记事本识别
            const wchar_t bom = 0xFEFF;
            DWORD count = 0;
            WriteFile(file, &bom, sizeof(bom), &count, nullptr);
        }
        DWORD count = 0;
        WriteFile(file, line.c_str(),
                  static_cast<DWORD>(line.size() * sizeof(wchar_t)), &count,
                  nullptr);
        FlushFileBuffers(file);
        CloseHandle(file);
    }
    LeaveCriticalSection(&g_logLock);
}
