// theme.cpp - 深色模式、界面配色、DPI 辅助、自绘小工具
//
// 系统“应用模式”开关保存在 HKCU\...\Themes\Personalize\AppsUseLightTheme（0=深色，1=浅色）。
// 深色界面靠 uxtheme 未文档化的界面序号把标准控件一起变暗；取不到就整体保持浅色，
// 功能不受影响（自绘的窗口底色、文字色由本模块的配色决定，任何系统都能跟随）。
#include "theme.h"

#include <dwmapi.h>
#include <gdiplus.h>
#include <objidl.h>
#include <uxtheme.h>
#include <vsstyle.h>

#include <algorithm>
#include <cstring>

#include "logging.h"
#include "resource.h"

UiPalette g_ui;
bool g_systemDark = false;

namespace {

using AllowDarkModeForWindowFn = BOOL(WINAPI*)(HWND, BOOL);
using SetPreferredAppModeFn = int(WINAPI*)(int);
using FlushMenuThemesFn = void(WINAPI*)(void);

DWORD g_windowsBuild = 0;
bool g_darkSupported = false;
AllowDarkModeForWindowFn g_allowDarkModeForWindow = nullptr;
SetPreferredAppModeFn g_setPreferredAppMode = nullptr;
FlushMenuThemesFn g_flushMenuThemes = nullptr;

bool g_paletteBuilt = false;
bool g_paletteDark = false;

ULONG_PTR g_gdiplusToken = 0;
bool g_gdiplusReady = false;
Gdiplus::Bitmap* g_aiBadge = nullptr;
bool g_aiBadgeTried = false;

template <typename T>
T GetUxThemeOrdinal(int ordinal) {
    HMODULE module = GetModuleHandleW(L"uxtheme.dll");
    if (module == nullptr) {
        return nullptr;
    }
    const FARPROC address = GetProcAddress(module, MAKEINTRESOURCEA(ordinal));
    if (address == nullptr) {
        return nullptr;
    }
    T function = nullptr;
    static_assert(sizeof(function) == sizeof(address),
                  "unexpected function pointer size");
    std::memcpy(&function, &address, sizeof(function));
    return function;
}

// GetVersionEx 会被兼容性清单改写，这里改用 ntdll!RtlGetVersion 取真实版本号
DWORD GetWindowsBuild() {
    struct OsVersionInfo {
        ULONG size;
        ULONG major;
        ULONG minor;
        ULONG build;
        ULONG platform;
        wchar_t servicePack[128];
    };

    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    if (ntdll == nullptr) {
        return 0;
    }

    using RtlGetVersionFn = LONG(WINAPI*)(void*);
    const FARPROC address = GetProcAddress(ntdll, "RtlGetVersion");
    if (address == nullptr) {
        return 0;
    }
    RtlGetVersionFn getVersion = nullptr;
    static_assert(sizeof(getVersion) == sizeof(address),
                  "unexpected FARPROC size");
    std::memcpy(&getVersion, &address, sizeof(getVersion));

    OsVersionInfo info{};
    info.size = sizeof(info);
    if (getVersion(&info) == 0) {
        return info.build;
    }
    return 0;
}

bool SystemUsesDarkTheme() {
    DWORD value = 1;
    DWORD size = static_cast<DWORD>(sizeof(value));
    const LONG result = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size);
    return result == ERROR_SUCCESS && value == 0;
}

void ApplyControlTheme(HWND window, bool dark) {
    if (g_allowDarkModeForWindow != nullptr) {
        g_allowDarkModeForWindow(window, dark ? TRUE : FALSE);
    }
    if (dark) {
        SetWindowTheme(window, L"DarkMode_Explorer", nullptr);
    } else {
        SetWindowTheme(window, nullptr, nullptr);
    }
}

BOOL CALLBACK ApplyChildTheme(HWND child, LPARAM darkValue) {
    ApplyControlTheme(child, darkValue != 0);
    return TRUE;
}

void ApplyTitleBarTheme(HWND window, bool dark) {
    if (g_windowsBuild < 17763) {
        return;
    }
    const BOOL value = dark ? TRUE : FALSE;
    if (FAILED(DwmSetWindowAttribute(window,
                                     static_cast<DWMWINDOWATTRIBUTE>(20),
                                     &value, sizeof(value)))) {
        DwmSetWindowAttribute(window, static_cast<DWMWINDOWATTRIBUTE>(19),
                              &value, sizeof(value));
    }
}

// 从 RCDATA 资源读 PNG 交给 GDI+ 解码（调用前 GDI+ 必须已初始化）
Gdiplus::Bitmap* LoadPngResource(int id) {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    HRSRC resource = FindResourceW(instance, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (resource == nullptr) {
        LOGW(L"找不到 PNG 资源 id=%d", id);
        return nullptr;
    }

    const DWORD size = SizeofResource(instance, resource);
    HGLOBAL handle = LoadResource(instance, resource);
    void* source = handle != nullptr ? LockResource(handle) : nullptr;
    if (source == nullptr || size == 0) {
        return nullptr;
    }

    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
    if (memory == nullptr) {
        return nullptr;
    }
    void* target = GlobalLock(memory);
    if (target == nullptr) {
        GlobalFree(memory);
        return nullptr;
    }
    std::memcpy(target, source, size);
    GlobalUnlock(memory);

    IStream* stream = nullptr;
    if (FAILED(CreateStreamOnHGlobal(memory, TRUE, &stream)) ||
        stream == nullptr) {
        GlobalFree(memory);
        return nullptr;
    }
    Gdiplus::Bitmap* bitmap = Gdiplus::Bitmap::FromStream(stream);
    stream->Release();
    if (bitmap != nullptr && bitmap->GetLastStatus() != Gdiplus::Ok) {
        delete bitmap;
        bitmap = nullptr;
    }
    return bitmap;
}

void EnsureAiBadge() {
    if (g_aiBadgeTried) {
        return;
    }
    g_aiBadgeTried = true;
    if (!g_gdiplusReady) {
        return;
    }
    g_aiBadge = LoadPngResource(IDR_AI_BADGE);
    if (g_aiBadge == nullptr) {
        LOGW(L"AI_Used.png 资源加载失败，关于窗口将不显示该标识");
    }
}

}  // namespace

bool ThemeInit() {
    g_windowsBuild = GetWindowsBuild();
    LoadLibraryW(L"uxtheme.dll");
    g_allowDarkModeForWindow =
        GetUxThemeOrdinal<AllowDarkModeForWindowFn>(133);
    g_setPreferredAppMode = GetUxThemeOrdinal<SetPreferredAppModeFn>(135);
    g_flushMenuThemes = GetUxThemeOrdinal<FlushMenuThemesFn>(136);

    g_darkSupported = g_windowsBuild >= 17763 &&
                      g_allowDarkModeForWindow != nullptr &&
                      g_setPreferredAppMode != nullptr;
    g_systemDark = SystemUsesDarkTheme();
    if (g_darkSupported) {
        // 2 = ForceDark，1 = AllowDark：先按系统当前模式定下进程的默认表现
        g_setPreferredAppMode(g_systemDark ? 2 : 1);
    }

    Gdiplus::GdiplusStartupInput input;
    g_gdiplusReady =
        Gdiplus::GdiplusStartup(&g_gdiplusToken, &input, nullptr) ==
        Gdiplus::Ok;
    if (!g_gdiplusReady) {
        LOGW(L"GDI+ 初始化失败，关于窗口将不显示 AI 标识");
    }

    RebuildPalette();
    LOGI(L"界面初始化：系统版本=%lu 深色支持=%d 系统深色=%d GDI+=%d",
         static_cast<unsigned long>(g_windowsBuild), g_darkSupported ? 1 : 0,
         g_systemDark ? 1 : 0, g_gdiplusReady ? 1 : 0);
    return g_gdiplusReady;
}

void ThemeShutdown() {
    delete g_aiBadge;
    g_aiBadge = nullptr;
    if (g_gdiplusReady) {
        Gdiplus::GdiplusShutdown(g_gdiplusToken);
        g_gdiplusReady = false;
    }
}

bool ThemeIsDark() {
    return g_systemDark && g_darkSupported;
}

void RebuildPalette() {
    const bool dark = ThemeIsDark();
    if (g_paletteBuilt && dark == g_paletteDark) {
        return;
    }

    if (g_ui.brPage != nullptr) {
        DeleteObject(g_ui.brPage);
    }
    if (g_ui.brField != nullptr) {
        DeleteObject(g_ui.brField);
    }
    if (g_ui.brSep != nullptr) {
        DeleteObject(g_ui.brSep);
    }

    if (dark) {
        g_ui.pageBg = RGB(32, 32, 32);
        g_ui.text = RGB(240, 240, 240);
        g_ui.subText = RGB(160, 160, 160);
        g_ui.fieldBg = RGB(45, 45, 48);
        g_ui.fieldText = RGB(238, 238, 238);
        g_ui.sep = RGB(72, 72, 72);
    } else {
        g_ui.pageBg = GetSysColor(COLOR_BTNFACE);
        g_ui.text = GetSysColor(COLOR_WINDOWTEXT);
        g_ui.subText = GetSysColor(COLOR_GRAYTEXT);
        g_ui.fieldBg = GetSysColor(COLOR_WINDOW);
        g_ui.fieldText = GetSysColor(COLOR_WINDOWTEXT);
        g_ui.sep = RGB(214, 214, 214);
    }

    g_ui.brPage = CreateSolidBrush(g_ui.pageBg);
    g_ui.brField = CreateSolidBrush(g_ui.fieldBg);
    g_ui.brSep = CreateSolidBrush(g_ui.sep);
    g_paletteBuilt = true;
    g_paletteDark = dark;
}

void ApplyWindowTheme(HWND top) {
    if (top == nullptr) {
        return;
    }

    RebuildPalette();
    const bool dark = ThemeIsDark();
    if (g_darkSupported) {
        ApplyControlTheme(top, dark);
        EnumChildWindows(top, ApplyChildTheme, dark ? 1 : 0);
    }
    ApplyTitleBarTheme(top, dark);
    if (dark && g_flushMenuThemes != nullptr) {
        g_flushMenuThemes();
    }
    RedrawWindowTree(top);
}

void RedrawWindowTree(HWND top) {
    if (top == nullptr) {
        return;
    }
    RedrawWindow(top, nullptr, nullptr,
                 RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void DrawRadioDot(HWND control, HDC dc, int x, int y, int diameter,
                  bool checked, bool disabled) {
    RECT rect = {x, y, x + diameter, y + diameter};
    HTHEME theme = OpenThemeData(control, L"Button");
    if (theme != nullptr) {
        int state = 0;
        if (disabled) {
            state = checked ? RBS_CHECKEDDISABLED : RBS_UNCHECKEDDISABLED;
        } else {
            state = checked ? RBS_CHECKEDNORMAL : RBS_UNCHECKEDNORMAL;
        }
        const HRESULT result = DrawThemeBackground(theme, dc, BP_RADIOBUTTON,
                                                   state, &rect, nullptr);
        CloseThemeData(theme);
        if (SUCCEEDED(result)) {
            return;
        }
    }

    const UINT state = DFCS_BUTTONRADIO | (checked ? DFCS_CHECKED : 0) |
                       (disabled ? DFCS_INACTIVE : 0);
    DrawFrameControl(dc, &rect, DFC_BUTTON, state);
}

void DrawAiBadge(HDC dc, const RECT& rect) {
    EnsureAiBadge();
    if (g_aiBadge == nullptr || rect.right <= rect.left ||
        rect.bottom <= rect.top) {
        return;
    }

    const double sourceWidth = static_cast<double>(g_aiBadge->GetWidth());
    const double sourceHeight = static_cast<double>(g_aiBadge->GetHeight());
    if (sourceWidth <= 0.0 || sourceHeight <= 0.0) {
        return;
    }

    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    const double scale =
        std::min(width / sourceWidth, height / sourceHeight);
    int drawWidth = static_cast<int>(sourceWidth * scale + 0.5);
    int drawHeight = static_cast<int>(sourceHeight * scale + 0.5);
    if (drawWidth < 1) {
        drawWidth = 1;
    }
    if (drawHeight < 1) {
        drawHeight = 1;
    }

    const int x = rect.left + (width - drawWidth) / 2;
    const int y = rect.top + (height - drawHeight) / 2;

    Gdiplus::Graphics graphics(dc);
    graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
    graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
    graphics.DrawImage(g_aiBadge, Gdiplus::Rect(x, y, drawWidth, drawHeight));
}

UINT GetWindowDpiCompat(HWND window) {    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 != nullptr) {
        using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
        const FARPROC address = GetProcAddress(user32, "GetDpiForWindow");
        if (address != nullptr) {
            GetDpiForWindowFn getDpi = nullptr;
            static_assert(sizeof(getDpi) == sizeof(address),
                          "unexpected FARPROC size");
            std::memcpy(&getDpi, &address, sizeof(getDpi));
            const UINT dpi = getDpi(window);
            if (dpi != 0) {
                return dpi;
            }
        }
    }

    HDC dc = GetDC(nullptr);
    const int dpi = dc != nullptr ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc != nullptr) {
        ReleaseDC(nullptr, dc);
    }
    return dpi > 0 ? static_cast<UINT>(dpi) : 96;
}

HICON LoadAppIcon(bool small) {
    const int size = small ? GetSystemMetrics(SM_CXSMICON)
                           : GetSystemMetrics(SM_CXICON);
    HINSTANCE instance = GetModuleHandleW(nullptr);

    HICON icon = static_cast<HICON>(LoadImageW(
        instance, reinterpret_cast<LPCWSTR>(MAKEINTRESOURCEW(IDI_APP)),
        IMAGE_ICON, size, size, LR_DEFAULTCOLOR | LR_SHARED));
    if (icon == nullptr) {
        icon = LoadIconW(nullptr, IDI_APPLICATION);
    }
    return icon;
}

UINT GetSystemDpiCompat() {    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 != nullptr) {
        using GetDpiForSystemFn = UINT(WINAPI*)();
        const FARPROC address = GetProcAddress(user32, "GetDpiForSystem");
        if (address != nullptr) {
            GetDpiForSystemFn getDpi = nullptr;
            static_assert(sizeof(getDpi) == sizeof(address),
                          "unexpected FARPROC size");
            std::memcpy(&getDpi, &address, sizeof(getDpi));
            const UINT dpi = getDpi();
            if (dpi != 0) {
                return dpi;
            }
        }
    }

    HDC dc = GetDC(nullptr);
    const int dpi = dc != nullptr ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc != nullptr) {
        ReleaseDC(nullptr, dc);
    }
    return dpi > 0 ? static_cast<UINT>(dpi) : 96;
}
