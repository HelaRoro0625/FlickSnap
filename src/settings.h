#pragma once

#include <windows.h>

#include <string>

struct Settings {
    bool enabled = true;
    int minDistancePx = 100;
    int minSpeedPxPerSecond = 1000;
    bool snapLeft = true;
    bool snapRight = true;
    bool snapMaximize = true;
    bool snapMinimize = true;
    bool logEnabled = false;
    DWORD logLevel = 1;  // kLogLevelInfo
};

Settings LoadSettings();
bool SaveSettings(const Settings& settings);

std::wstring GetExecutablePath();

bool IsAutoStartEnabled();
bool SetAutoStart(bool enabled);
