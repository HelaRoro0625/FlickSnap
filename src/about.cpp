// about.cpp - “关于”窗口（文案 + GitHub 入口 + AI 使用标识）
#include "about.h"

#include <windows.h>

#include <cstring>
#include <string>

#include "logging.h"
#include "resource.h"
#include "theme.h"

namespace {

constexpr wchar_t kAboutClass[] = L"FlickSnap.AboutWindow";
constexpr wchar_t kAboutTitle[] = L"关于 FlickSnap";
constexpr int kAboutContentWidth = 280;  // 内容宽度（逻辑像素），与设置页一致

// 关于文案
constexpr wchar_t kAboutText[] =
    L"FlickSnap 0.1，由HelaRoro开发，使用DeepSeek Flash系列模型，"
    L"配合DeepSeek Harness进行代码生成。";

HWND g_aboutWindow = nullptr;

LRESULT CALLBACK AboutProc(HWND window, UINT message, WPARAM wParam,
                           LPARAM lParam);

bool EnsureClassRegistered() {
    static bool registered = false;
    if (registered) {
        return true;
    }

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = AboutProc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.hIcon = LoadAppIcon(false);
    windowClass.hIconSm = LoadAppIcon(true);
    windowClass.hbrBackground = nullptr;  // 底色由 WM_ERASEBKGND 按明暗填充
    windowClass.lpszClassName = kAboutClass;

    if (RegisterClassExW(&windowClass) != 0) {
        registered = true;
        return true;
    }
    registered = GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    return registered;
}

// 与设置窗口一致的正文排版：9 磅 Microsoft YaHei，按窗口所在显示器 DPI 缩放
HFONT CreateAboutFont(UINT dpi) {
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);

    LOGFONTW logFont = metrics.lfMessageFont;
    logFont.lfHeight = -MulDiv(9, static_cast<int>(dpi), 72);
    logFont.lfWeight = FW_NORMAL;
    lstrcpynW(logFont.lfFaceName, L"Microsoft YaHei", LF_FACESIZE);
    return CreateFontIndirectW(&logFont);
}

// 正文按实际字体重排一次，得到多行文本需要的高度
int MeasureTextHeight(HFONT font, int width) {
    HDC dc = GetDC(nullptr);
    if (dc == nullptr || font == nullptr) {
        return 0;
    }

    const HGDIOBJ previous = SelectObject(dc, font);
    RECT rect = {0, 0, width, 0};
    DrawTextW(dc, kAboutText, -1, &rect,
              DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, previous);
    ReleaseDC(nullptr, dc);
    return rect.bottom - rect.top;
}

void CreateAboutChildren(HWND window) {
    const UINT dpi = GetWindowDpiCompat(window);
    const int scale = static_cast<int>(dpi);

    HFONT font = reinterpret_cast<HFONT>(GetWindowLongPtrW(window,
                                                           GWLP_USERDATA));
    if (font == nullptr) {
        font = CreateAboutFont(dpi);
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(font));
    }

    RECT client{};
    GetClientRect(window, &client);
    const int width = client.right;
    const int pad = MulDiv(16, scale, 96);
    const int gap = MulDiv(8, scale, 96);
    const int buttonHeight = MulDiv(30, scale, 96);
    const int contentWidth = width - pad * 2;
    const int badgeHeight = contentWidth / 3;  // AI_Used.png 是 3:1

    int textHeight = MeasureTextHeight(font, contentWidth);
    if (textHeight < MulDiv(40, scale, 96)) {
        textHeight = MulDiv(40, scale, 96);
    }

    HWND text = CreateWindowExW(
        0, L"STATIC", kAboutText, WS_CHILD | WS_VISIBLE | SS_LEFT | SS_NOPREFIX,
        pad, pad, contentWidth, textHeight, window,
        reinterpret_cast<HMENU>(IDC_ABOUT_TEXT), GetModuleHandleW(nullptr),
        nullptr);
    SendMessageW(text, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);

    int y = pad + textHeight + MulDiv(12, scale, 96);
    HWND github = CreateWindowExW(
        0, L"BUTTON", L"访问HelaRoro的GitHub主页",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, pad, y, contentWidth,
        buttonHeight, window, reinterpret_cast<HMENU>(IDC_ABOUT_GITHUB),
        GetModuleHandleW(nullptr), nullptr);
    SendMessageW(github, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);

    y += buttonHeight + gap;
    HWND close = CreateWindowExW(
        0, L"BUTTON", L"关闭",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_TABSTOP, pad, y,
        contentWidth, buttonHeight, window,
        reinterpret_cast<HMENU>(IDC_ABOUT_CLOSE), GetModuleHandleW(nullptr),
        nullptr);
    SendMessageW(close, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);

    y += buttonHeight + MulDiv(12, scale, 96);
    CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_OWNERDRAW,
                    pad, y, contentWidth, badgeHeight, window,
                    reinterpret_cast<HMENU>(IDC_ABOUT_BADGE),
                    GetModuleHandleW(nullptr), nullptr);

    // 打开时把焦点放到“关闭”，回车即可关闭
    SetFocus(close);
}

LRESULT CALLBACK AboutProc(HWND window, UINT message, WPARAM wParam,
                           LPARAM lParam) {
    switch (message) {
        case WM_CREATE: {
            const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(window, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(create->lpCreateParams));
            CreateAboutChildren(window);
            ApplyWindowTheme(window);
            return 0;
        }

        case WM_ERASEBKGND: {
            RECT rect{};
            GetClientRect(window, &rect);
            FillRect(reinterpret_cast<HDC>(wParam), &rect, g_ui.brPage);
            return 1;
        }

        case WM_CTLCOLORSTATIC: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, g_ui.text);
            SetBkColor(dc, g_ui.pageBg);
            return reinterpret_cast<LRESULT>(g_ui.brPage);
        }

        case WM_CTLCOLORBTN: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, g_ui.text);
            SetBkColor(dc, g_ui.pageBg);
            return reinterpret_cast<LRESULT>(g_ui.brPage);
        }

        case WM_DRAWITEM: {
            const auto* item = reinterpret_cast<LPDRAWITEMSTRUCT>(lParam);
            if (item->CtlType == ODT_STATIC &&
                item->CtlID == IDC_ABOUT_BADGE) {
                FillRect(item->hDC, &item->rcItem, g_ui.brPage);
                DrawAiBadge(item->hDC, item->rcItem);
                return TRUE;
            }
            break;
        }

        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case IDC_ABOUT_GITHUB:
                    LOGI(L"关于：打开 HelaRoro 的 GitHub 主页");
                    ShellExecuteW(window, L"open",
                                  L"https://github.com/HelaRoro0625", nullptr,
                                  nullptr, SW_SHOWNORMAL);
                    return 0;
                case IDC_ABOUT_CLOSE:
                case IDCANCEL:
                    DestroyWindow(window);
                    return 0;
                default:
                    break;
            }
            break;

        case WM_CLOSE:
            DestroyWindow(window);
            return 0;

        case WM_DESTROY: {
            HWND owner = GetWindow(window, GW_OWNER);
            g_aboutWindow = nullptr;
            if (owner != nullptr) {
                // 解除模态，把焦点还给设置窗口
                EnableWindow(owner, TRUE);
                SetForegroundWindow(owner);
            }
            return 0;
        }

        case WM_NCDESTROY: {
            HFONT font = reinterpret_cast<HFONT>(
                GetWindowLongPtrW(window, GWLP_USERDATA));
            if (font != nullptr) {
                DeleteObject(font);
                SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            }
            break;
        }

        default:
            break;
    }

    return DefWindowProcW(window, message, wParam, lParam);
}

}  // namespace

void ShowAboutDialog(HWND owner) {
    LOGI(L"打开关于窗口");

    if (g_aboutWindow != nullptr) {
        if (IsIconic(g_aboutWindow)) {
            ShowWindow(g_aboutWindow, SW_RESTORE);
        }
        ShowWindow(g_aboutWindow, SW_SHOW);
        SetForegroundWindow(g_aboutWindow);
        return;
    }

    if (!EnsureClassRegistered()) {
        LOGE(L"注册关于窗口类失败，GetLastError=%lu",
             static_cast<unsigned long>(GetLastError()));
        return;
    }

    const UINT dpi = GetWindowDpiCompat(owner);
    const int scale = static_cast<int>(dpi);
    const int pad = MulDiv(16, scale, 96);
    const int gap = MulDiv(8, scale, 96);
    const int buttonHeight = MulDiv(30, scale, 96);
    const int contentWidth = MulDiv(kAboutContentWidth, scale, 96);
    const int badgeHeight = contentWidth / 3;

    // 字体随窗口生命周期：WM_NCDESTROY 里删除
    HFONT font = CreateAboutFont(dpi);
    int textHeight = font != nullptr ? MeasureTextHeight(font, contentWidth) : 0;
    if (textHeight < MulDiv(40, scale, 96)) {
        textHeight = MulDiv(40, scale, 96);
    }

    RECT client = {
        0, 0, contentWidth + pad * 2,
        pad + textHeight + MulDiv(12, scale, 96) + buttonHeight + gap +
            buttonHeight + MulDiv(12, scale, 96) + badgeHeight + pad};

    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_TOOLWINDOW;
    AdjustWindowRectEx(&client, style, FALSE, exStyle);
    const int width = client.right - client.left;
    const int height = client.bottom - client.top;

    int x = 0;
    int y = 0;
    RECT ownerRect{};
    if (owner != nullptr && GetWindowRect(owner, &ownerRect)) {
        x = ownerRect.left + ((ownerRect.right - ownerRect.left) - width) / 2;
        y = ownerRect.top + ((ownerRect.bottom - ownerRect.top) - height) / 2;
    } else {
        RECT workArea{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
        x = workArea.left + ((workArea.right - workArea.left) - width) / 2;
        y = workArea.top + ((workArea.bottom - workArea.top) - height) / 2;
    }

    g_aboutWindow = CreateWindowExW(exStyle, kAboutClass, kAboutTitle, style, x,
                                    y, width, height, owner, nullptr,
                                    GetModuleHandleW(nullptr), font);
    if (g_aboutWindow == nullptr) {
        LOGE(L"创建关于窗口失败，GetLastError=%lu",
             static_cast<unsigned long>(GetLastError()));
        if (font != nullptr) {
            DeleteObject(font);
        }
        return;
    }

    if (owner != nullptr) {
        EnableWindow(owner, FALSE);  // 模态：关于窗口关闭前禁用设置窗口
    }
    ShowWindow(g_aboutWindow, SW_SHOW);
    SetForegroundWindow(g_aboutWindow);
    UpdateWindow(g_aboutWindow);
}
