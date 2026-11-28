#pragma once

#include <windows.h>

// 设置窗口 / 关于窗口共用的配色（浅色、深色两套）
struct UiPalette {
    COLORREF pageBg = RGB(240, 240, 240);
    COLORREF text = RGB(0, 0, 0);
    COLORREF subText = RGB(100, 100, 100);
    COLORREF fieldBg = RGB(255, 255, 255);
    COLORREF fieldText = RGB(0, 0, 0);
    COLORREF sep = RGB(200, 200, 200);
    HBRUSH brPage = nullptr;
    HBRUSH brField = nullptr;
    HBRUSH brSep = nullptr;
};

extern UiPalette g_ui;
extern bool g_systemDark;   // 系统当前是否为深色

// 初始化：深色接口、GDI+、配色。返回 GDI+ 是否可用（不可用时关于窗口不画图片）。
bool ThemeInit();
void ThemeShutdown();

// 现在是否应该用深色界面（系统深色且本机深色接口可用）
bool ThemeIsDark();
void RebuildPalette();

// 给窗口及其全部子控件套用当前明暗（同时处理标题栏）
void ApplyWindowTheme(HWND top);
void RedrawWindowTree(HWND top);

// 用系统主题画单选圆点，并让文字使用当前配色的文字色
void DrawRadioDot(HWND control, HDC dc, int x, int y, int diameter,
                  bool checked, bool disabled);

// 把 AI_Used.png 等比缩放并居中画进指定矩形（调用方先铺底色）
void DrawAiBadge(HDC dc, const RECT& rect);

// 程序图标（资源里的 app.ico）。small=true 取小图标尺寸（托盘 / 标题栏），
// 返回的是共享句柄，不需要 DestroyIcon。
HICON LoadAppIcon(bool small);

UINT GetWindowDpiCompat(HWND window);
// 系统 DPI：对话框在 WM_INITDIALOG 阶段还没落到具体显示器上，GetDpiForWindow
// 会返回 96，这时用它来换算（与对话框管理器按系统 DPI 缩放模板保持一致）。
UINT GetSystemDpiCompat();
