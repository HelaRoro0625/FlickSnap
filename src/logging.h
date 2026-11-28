#pragma once

#include <windows.h>
#include <string>

// 日志级别（数值越大越严重）：只记录不低于当前级别的日志。
constexpr DWORD kLogLevelDebug = 0;
constexpr DWORD kLogLevelInfo = 1;
constexpr DWORD kLogLevelWarning = 2;
constexpr DWORD kLogLevelError = 3;

// 初始化日志状态（在入口最开头调用；此时还没读设置，默认关闭）
void LogInit();
void LogShutdown();

// 直接指定运行期开关 / 级别
void LogSetRuntime(bool enabled, DWORD level);

// 按设置里的开关 / 级别应用；命令行指定过 /log 时忽略设置（以参数为准）
void LogApplySettings(bool enabled, DWORD level);

// 解析命令行里的日志参数：/log:debug、--log=debug、/log debug ...
// 返回是否覆盖了设置里的开关与级别。
bool LogParseCommandLine(const wchar_t* cmdLine);
bool LogCommandLineOverride();

// 当前是否真的在记录（避免为了取路径而创建空日志文件）
bool LogIsEnabled();

// 当前实际写入的日志文件（路径在首次写入时才确定）
std::wstring LogFilePath();

void LogWrite(DWORD level, const wchar_t* format, ...);

#define LOGD(...) LogWrite(kLogLevelDebug, __VA_ARGS__)
#define LOGI(...) LogWrite(kLogLevelInfo, __VA_ARGS__)
#define LOGW(...) LogWrite(kLogLevelWarning, __VA_ARGS__)
#define LOGE(...) LogWrite(kLogLevelError, __VA_ARGS__)
