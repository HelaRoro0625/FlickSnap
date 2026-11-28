#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WINVER
#define WINVER 0x0601
#endif

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>

#include "about.h"
#include "gesture.h"
#include "logging.h"
#include "resource.h"
#include "settings.h"
#include "theme.h"

namespace {

constexpr wchar_t kWindowClass[] = L"FlickSnap.HiddenWindow";
constexpr wchar_t kWindowTitle[] = L"FlickSnap";
constexpr wchar_t kAppDisplayName[] = L"FlickSnap";
constexpr wchar_t kTrayTip[] = L"FlickSnap - 拖动窗口时向四周甩动";

constexpr UINT kTrayIconId = 1;
constexpr UINT kTrayCallbackMessage = WM_APP + 1;
constexpr UINT kSwipeFinishedMessage = WM_APP + 2;
constexpr UINT kShowSettingsMessage = WM_APP + 3;
constexpr UINT_PTR kTrayRetryTimer = 1;
constexpr UINT_PTR kSnapActionTimer = 2;
constexpr UINT kSnapDelayMs = 70;

constexpr int kMinDistanceLow = 40;
constexpr int kMinDistanceHigh = 1000;
constexpr int kMinSpeedLow = 100;
constexpr int kMinSpeedHigh = 5000;

// 设置窗口宽度（逻辑像素）：与 SingleStart 的设置窗口一致
constexpr int kSettingsWidth = 340;
constexpr int kBaseDpi = 96;

// 设置页排版（逻辑像素）
constexpr int kDialogMargin = 14;
constexpr int kDialogTop = 16;
constexpr int kDialogColumnGap = 16;
constexpr int kDialogLeftWidth = 172;
constexpr int kDialogButtonGap = 10;
constexpr int kDialogButtonHeight = 30;

void EnableDpiAwareness();

struct DragState {
    bool active = false;
    HWND window = nullptr;
    DWORD processId = 0;
    RECT startRect{};
    swipe::Detector detector;
};

struct PendingSwipe {
    HWND window = nullptr;
    DWORD processId = 0;
    RECT startRect{};
    swipe::Detector detector;
};

struct PendingAction {
    HWND window = nullptr;
    swipe::Direction direction = swipe::Direction::None;
};

// 设置页排版游标：所有坐标都是逻辑像素，创建控件时按窗口 DPI 换算
struct DialogLayout {
    HWND dialog = nullptr;
    HINSTANCE instance = nullptr;
    HFONT font = nullptr;
    int dpi = kBaseDpi;
    int x = 0;
    int y = 0;
    int width = 0;

    int Scaled(int logical) const { return MulDiv(logical, dpi, kBaseDpi); }

    HWND AddAt(int left, int top, int controlWidth, int height,
               const wchar_t* className, const wchar_t* text, DWORD style,
               int id) {
        HWND control = CreateWindowExW(
            0, className, text, WS_CHILD | WS_VISIBLE | style, Scaled(left),
            Scaled(top), Scaled(controlWidth), Scaled(height), dialog,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance,
            nullptr);
        if (control != nullptr && font != nullptr) {
            SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font),
                         TRUE);
        }
        return control;
    }

    HWND Add(const wchar_t* className, const wchar_t* text, DWORD style, int id,
             int height, int gapAfter) {
        HWND control = AddAt(x, y, width, height, className, text, style, id);
        y += height + gapAfter;
        return control;
    }

    // 分组标题 + 分割线（22 + 2 + 2 + 16 = 42 逻辑像素）
    void Section(const wchar_t* title, int id) {
        Add(L"STATIC", title, 0, id, 22, 2);
        Add(L"STATIC", L"", SS_ETCHEDHORZ, -1, 2, 16);
    }
};

void SetLogRadiosEnabled(HWND dialog, bool enabled) {
    for (int id = IDC_LOG_DEBUG; id <= IDC_LOG_ERROR; ++id) {
        HWND control = GetDlgItem(dialog, id);
        if (control == nullptr) {
            continue;
        }
        EnableWindow(control, enabled ? TRUE : FALSE);
        InvalidateRect(control, nullptr, TRUE);
    }
}

void InvalidateLogRadios(HWND dialog) {
    for (int id = IDC_LOG_DEBUG; id <= IDC_LOG_ERROR; ++id) {
        InvalidateRect(GetDlgItem(dialog, id), nullptr, TRUE);
    }
}

class App;

App* g_app = nullptr;

class App {
public:
    explicit App(HINSTANCE instance) : instance_(instance) {}
    ~App() { RemoveHook(); }

    int Run();

private:
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam,
                                       LPARAM lParam);
    static LRESULT CALLBACK MouseHookProc(int code, WPARAM wParam,
                                          LPARAM lParam);
    static INT_PTR CALLBACK SettingsProc(HWND dialog, UINT message,
                                         WPARAM wParam, LPARAM lParam);

    LRESULT HandleMessage(HWND window, UINT message, WPARAM wParam,
                          LPARAM lParam);
    bool RegisterWindowClass();
    bool CreateHiddenWindow();
    void InstallHook();
    void RemoveHook();

    bool AddTrayIcon();
    void RemoveTrayIcon();
    void ShowTrayMenu();
    void ShowSettings();
    void OnTrayMessage(WPARAM wParam, LPARAM lParam);
    void OnTimer(UINT_PTR timerId);

    void BuildSettingsDialog(HWND dialog);
    void SaveSettingsFromDialog(HWND dialog);

    void OnMouseDown(POINT point);
    void OnMouseMove(POINT point);
    void OnMouseUp(POINT point);
    void CancelDrag();

    HWND FindTargetWindow(POINT point) const;
    LRESULT HitTestWindow(HWND window, POINT point) const;
    void EvaluateSwipe(PendingSwipe* pending);
    void ScheduleSystemAction(HWND window, swipe::Direction direction);
    void PerformSystemAction(HWND window, swipe::Direction direction);
    int ApplySettingsElevated(const Settings& settings, bool autoStart);
    void CenterDialog(HWND dialog) const;

    static bool IsExcludedWindowClass(const wchar_t* className);

    HINSTANCE instance_ = nullptr;
    HWND window_ = nullptr;
    HHOOK hook_ = nullptr;
    Settings settings_;
    DragState drag_;
    UINT taskbarCreatedMessage_ = 0;
    bool trayAdded_ = false;
    UINT_PTR trayRetryTimer_ = 0;
    int trayRetryCount_ = 0;
    bool settingsOpen_ = false;
    HWND settingsDialog_ = nullptr;
    PendingAction pendingAction_;
    UINT_PTR snapTimer_ = 0;
    DWORD dialogLogLevel_ = kLogLevelInfo;
    int dialogDpi_ = kBaseDpi;
};

int App::Run() {
    if (!RegisterWindowClass()) {
        MessageBoxW(nullptr, L"无法注册窗口类。", kAppDisplayName,
                    MB_OK | MB_ICONERROR);
        return 1;
    }
    if (!CreateHiddenWindow()) {
        MessageBoxW(nullptr, L"无法创建后台窗口。", kAppDisplayName,
                    MB_OK | MB_ICONERROR);
        return 1;
    }

    g_app = this;
    InstallHook();
    if (hook_ == nullptr) {
        LOGE(L"安装鼠标钩子失败，GetLastError=%lu",
             static_cast<unsigned long>(GetLastError()));
        MessageBoxW(nullptr,
                    L"无法安装鼠标钩子，FlickSnap 无法运行。\n"
                    L"请确认程序没有被安全软件拦截。",
                    kAppDisplayName, MB_OK | MB_ICONERROR);
        g_app = nullptr;
        DestroyWindow(window_);
        return 1;
    }
    LOGI(L"已启动：pid=%lu hook=%p",
         static_cast<unsigned long>(GetCurrentProcessId()),
         reinterpret_cast<void*>(hook_));
    if (LogIsEnabled()) {
        LOGI(L"日志文件：%ls", LogFilePath().c_str());
    }

    if (!AddTrayIcon()) {
        // Explorer may still be starting (for example at sign-in).  Retry.
        trayRetryCount_ = 1;
        trayRetryTimer_ = SetTimer(window_, kTrayRetryTimer, 1000, nullptr);
        LOGW(L"添加托盘图标失败，稍后重试");
    }

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    g_app = nullptr;
    return static_cast<int>(message.wParam);
}

bool App::RegisterWindowClass() {
    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = instance_;
    windowClass.hIcon = LoadAppIcon(false);
    windowClass.hIconSm = LoadAppIcon(true);
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kWindowClass;

    if (RegisterClassExW(&windowClass) != 0) {
        return true;
    }
    return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

bool App::CreateHiddenWindow() {
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW, kWindowClass, kWindowTitle,
                              WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                              instance_, this);
    return window_ != nullptr;
}

LRESULT CALLBACK App::WindowProc(HWND window, UINT message, WPARAM wParam,
                                 LPARAM lParam) {
    App* app = reinterpret_cast<App*>(
        GetWindowLongPtrW(window, GWLP_USERDATA));

    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(lParam);
        app = static_cast<App*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(app));
    }

    if (app != nullptr) {
        return app->HandleMessage(window, message, wParam, lParam);
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

LRESULT CALLBACK App::MouseHookProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION && g_app != nullptr) {
        const auto* mouse = reinterpret_cast<MSLLHOOKSTRUCT*>(lParam);
        switch (wParam) {
            case WM_LBUTTONDOWN:
                g_app->OnMouseDown(mouse->pt);
                break;

            case WM_MOUSEMOVE:
                g_app->OnMouseMove(mouse->pt);
                break;

            case WM_LBUTTONUP:
                g_app->OnMouseUp(mouse->pt);
                break;

            case WM_RBUTTONDOWN:
            case WM_MBUTTONDOWN:
            case WM_XBUTTONDOWN:
                g_app->CancelDrag();
                break;

            default:
                break;
        }
    }

    return CallNextHookEx(nullptr, code, wParam, lParam);
}

LRESULT App::HandleMessage(HWND window, UINT message, WPARAM wParam,
                           LPARAM lParam) {
    if (taskbarCreatedMessage_ != 0 && message == taskbarCreatedMessage_) {
        trayAdded_ = false;
        if (AddTrayIcon() && trayRetryTimer_ != 0) {
            KillTimer(window_, kTrayRetryTimer);
            trayRetryTimer_ = 0;
            trayRetryCount_ = 0;
        }
        return 0;
    }

    switch (message) {
        case WM_CREATE:
            settings_ = LoadSettings();
            LogApplySettings(settings_.logEnabled, settings_.logLevel);
            LOGI(L"设置生效：甩动=%ls 距离=%d 速度=%d 左=%d 右=%d 上=%d 下=%d 日志=%ls/%lu",
                 settings_.enabled ? L"开" : L"关", settings_.minDistancePx,
                 settings_.minSpeedPxPerSecond, settings_.snapLeft ? 1 : 0,
                 settings_.snapRight ? 1 : 0, settings_.snapMaximize ? 1 : 0,
                 settings_.snapMinimize ? 1 : 0,
                 settings_.logEnabled ? L"开" : L"关",
                 static_cast<unsigned long>(settings_.logLevel));
            taskbarCreatedMessage_ = RegisterWindowMessageW(L"TaskbarCreated");
            return 0;

        case WM_TIMER:
            OnTimer(static_cast<UINT_PTR>(wParam));
            return 0;

        case kTrayCallbackMessage:
            OnTrayMessage(wParam, lParam);
            return 0;

        case kSwipeFinishedMessage:
            EvaluateSwipe(reinterpret_cast<PendingSwipe*>(lParam));
            return 0;

        case kShowSettingsMessage:
            ShowSettings();
            return 0;

        case WM_COMMAND:
            switch (LOWORD(wParam)) {
                case IDM_SETTINGS:
                    ShowSettings();
                    return 0;
                case IDM_EXIT:
                    DestroyWindow(window_);
                    return 0;
                default:
                    break;
            }
            break;

        case WM_CLOSE:
            DestroyWindow(window_);
            return 0;

        case WM_QUERYENDSESSION:
            return TRUE;

        case WM_ENDSESSION:
            if (wParam != 0) {
                RemoveTrayIcon();
                RemoveHook();
            }
            return 0;

        case WM_DESTROY:
            if (trayRetryTimer_ != 0) {
                KillTimer(window_, kTrayRetryTimer);
                trayRetryTimer_ = 0;
            }
            if (snapTimer_ != 0) {
                KillTimer(window_, kSnapActionTimer);
                snapTimer_ = 0;
            }
            pendingAction_ = PendingAction{};
            RemoveTrayIcon();
            RemoveHook();
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }

    return DefWindowProcW(window, message, wParam, lParam);
}

void App::InstallHook() {
    if (hook_ != nullptr) {
        return;
    }
    hook_ = SetWindowsHookExW(WH_MOUSE_LL, MouseHookProc, instance_, 0);
}

void App::RemoveHook() {
    if (hook_ != nullptr) {
        UnhookWindowsHookEx(hook_);
        hook_ = nullptr;
    }
}

bool App::AddTrayIcon() {
    if (trayAdded_) {
        return true;
    }

    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = window_;
    icon.uID = kTrayIconId;
    icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = kTrayCallbackMessage;
    icon.hIcon = LoadAppIcon(true);
    lstrcpynW(icon.szTip, kTrayTip, ARRAYSIZE(icon.szTip));

    if (!Shell_NotifyIconW(NIM_ADD, &icon)) {
        LOGW(L"Shell_NotifyIcon(NIM_ADD) 失败：GetLastError=%lu hwnd=%p icon=%p",
             static_cast<unsigned long>(GetLastError()),
             reinterpret_cast<void*>(window_),
             reinterpret_cast<void*>(icon.hIcon));
        return false;
    }

    trayAdded_ = true;
    LOGI(L"托盘图标已添加");
    return true;
}

void App::RemoveTrayIcon() {
    if (!trayAdded_) {
        return;
    }

    NOTIFYICONDATAW icon{};
    icon.cbSize = sizeof(icon);
    icon.hWnd = window_;
    icon.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &icon);
    trayAdded_ = false;
}

void App::OnTimer(UINT_PTR timerId) {
    if (timerId == kSnapActionTimer) {
        KillTimer(window_, kSnapActionTimer);
        snapTimer_ = 0;
        const PendingAction pending = pendingAction_;
        pendingAction_ = PendingAction{};
        PerformSystemAction(pending.window, pending.direction);
        return;
    }

    if (timerId != kTrayRetryTimer) {
        return;
    }

    if (AddTrayIcon()) {
        KillTimer(window_, kTrayRetryTimer);
        trayRetryTimer_ = 0;
        trayRetryCount_ = 0;
        return;
    }

    ++trayRetryCount_;
    if (trayRetryCount_ >= 10) {
        KillTimer(window_, kTrayRetryTimer);
        trayRetryTimer_ = 0;
        LOGE(L"托盘图标创建失败，程序退出");
        MessageBoxW(nullptr, L"无法创建任务栏托盘图标，程序将退出。",
                    kAppDisplayName, MB_OK | MB_ICONERROR);
        DestroyWindow(window_);
    }
}

void App::OnTrayMessage(WPARAM /*wParam*/, LPARAM lParam) {
    const UINT event = LOWORD(lParam);
    if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
        ShowTrayMenu();
    } else if (event == WM_LBUTTONDBLCLK) {
        ShowSettings();
    }
}

void App::ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }

    AppendMenuW(menu, MF_STRING, IDM_SETTINGS, L"设置");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"退出");

    SetForegroundWindow(window_);
    POINT point{};
    GetCursorPos(&point);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_LEFTALIGN | TPM_TOPALIGN,
                   point.x, point.y, 0, window_, nullptr);
    DestroyMenu(menu);
    PostMessageW(window_, WM_NULL, 0, 0);
}

void App::ShowSettings() {
    LOGD(L"打开设置窗口");
    if (settingsOpen_) {
        if (settingsDialog_ != nullptr && IsWindow(settingsDialog_)) {
            SetForegroundWindow(settingsDialog_);
        }
        return;
    }

    settingsOpen_ = true;
    DialogBoxParamW(instance_, MAKEINTRESOURCEW(IDD_SETTINGS), window_,
                    SettingsProc, reinterpret_cast<LPARAM>(this));
    settingsOpen_ = false;
    settingsDialog_ = nullptr;
}

void App::BuildSettingsDialog(HWND dialog) {
    // 对话框在 WM_INITDIALOG 阶段还没落到具体显示器上，GetDpiForWindow 会返回 96，
    // 因此用系统 DPI 换算（与对话框管理器按系统 DPI 缩放模板的规则一致）。
    const UINT dpi = GetSystemDpiCompat();
    dialogDpi_ = static_cast<int>(dpi);

    // 宽度改成与 SingleStart 的设置窗口一致（340 逻辑像素，含边框）；高度沿用
    // 对话框模板，只加宽不改高（多出来的宽度用来并排放日志设置）。
    RECT windowRect{};
    RECT clientRect{};
    GetWindowRect(dialog, &windowRect);
    GetClientRect(dialog, &clientRect);
    SetWindowPos(dialog, nullptr, 0, 0,
                 MulDiv(kSettingsWidth, static_cast<int>(dpi), kBaseDpi),
                 windowRect.bottom - windowRect.top,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

    GetClientRect(dialog, &clientRect);
    const int clientWidth =
        MulDiv(clientRect.right, kBaseDpi, static_cast<int>(dpi));
    const int clientHeight =
        MulDiv(clientRect.bottom, kBaseDpi, static_cast<int>(dpi));

    DialogLayout layout;
    layout.dialog = dialog;
    layout.instance = instance_;
    layout.font =
        reinterpret_cast<HFONT>(SendMessageW(dialog, WM_GETFONT, 0, 0));
    layout.dpi = static_cast<int>(dpi);

    // ---- 左列：甩动
    layout.x = kDialogMargin;
    layout.width = kDialogLeftWidth;
    layout.y = kDialogTop;
    layout.Section(L"基本", IDC_SECTION_BASIC);
    layout.Add(L"BUTTON", L"启用甩动操作", BS_AUTOCHECKBOX | WS_TABSTOP,
               IDC_ENABLED, 24, 14);
    layout.Add(L"STATIC", L"最小甩动距离（逻辑像素）", 0, -1, 18, 6);
    layout.Add(L"EDIT", L"", ES_AUTOHSCROLL | ES_NUMBER, IDC_MIN_DISTANCE, 24,
               18);
    layout.Add(L"STATIC", L"最低甩动速度（逻辑像素/秒）", 0, -1, 18, 6);
    layout.Add(L"EDIT", L"", ES_AUTOHSCROLL | ES_NUMBER, IDC_MIN_SPEED, 24, 18);
    layout.Add(L"BUTTON", L"开机时自动启动", BS_AUTOCHECKBOX | WS_TABSTOP,
               IDC_AUTOSTART, 24, 18);
    layout.Section(L"操作开关", IDC_SECTION_ACTION);
    layout.Add(L"BUTTON", L"左半屏", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_SNAP_LEFT,
               22, 12);
    layout.Add(L"BUTTON", L"右半屏", BS_AUTOCHECKBOX | WS_TABSTOP,
               IDC_SNAP_RIGHT, 22, 12);
    layout.Add(L"BUTTON", L"上甩最大化（全屏）", BS_AUTOCHECKBOX | WS_TABSTOP,
               IDC_ACTION_MAXIMIZE, 22, 12);
    layout.Add(L"BUTTON", L"下甩最小化", BS_AUTOCHECKBOX | WS_TABSTOP,
               IDC_ACTION_MINIMIZE, 22, 0);

    // ---- 右列：日志
    const int rightX = kDialogMargin + kDialogLeftWidth + kDialogColumnGap;
    const int rightWidth = clientWidth - rightX - kDialogMargin;
    layout.x = rightX;
    layout.width = rightWidth;
    layout.y = kDialogTop;
    layout.Section(L"日志", IDC_SECTION_LOG);
    layout.Add(L"BUTTON", L"启用日志记录", BS_AUTOCHECKBOX | WS_TABSTOP,
               IDC_LOG_ENABLED, 24, 12);
    layout.Add(L"STATIC", L"日志级别", 0, -1, 18, 6);
    layout.Add(L"BUTTON", L"debug", BS_OWNERDRAW | WS_TABSTOP, IDC_LOG_DEBUG, 22,
               8);
    layout.Add(L"BUTTON", L"info", BS_OWNERDRAW | WS_TABSTOP, IDC_LOG_INFO, 22,
               8);
    layout.Add(L"BUTTON", L"warning", BS_OWNERDRAW | WS_TABSTOP,
               IDC_LOG_WARNING, 22, 8);
    layout.Add(L"BUTTON", L"error", BS_OWNERDRAW | WS_TABSTOP, IDC_LOG_ERROR, 22,
               0);

    // ---- 底部：关于 / 关闭（关闭即保存，没有单独的“保存”按钮）
    const int buttonTop = clientHeight - kDialogMargin - kDialogButtonHeight;
    const int buttonWidth =
        (clientWidth - kDialogMargin * 2 - kDialogButtonGap) / 2;
    layout.AddAt(kDialogMargin, buttonTop, buttonWidth, kDialogButtonHeight,
                 L"BUTTON", L"关于", BS_PUSHBUTTON | WS_TABSTOP,
                 IDC_ABOUT_BUTTON);
    layout.AddAt(kDialogMargin + buttonWidth + kDialogButtonGap, buttonTop,
                 buttonWidth, kDialogButtonHeight, L"BUTTON", L"关闭",
                 BS_PUSHBUTTON | WS_TABSTOP, IDC_CLOSE_BUTTON);

    // ---- 载入当前设置
    CheckDlgButton(dialog, IDC_ENABLED,
                   settings_.enabled ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dialog, IDC_AUTOSTART,
                   IsAutoStartEnabled() ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dialog, IDC_SNAP_LEFT,
                   settings_.snapLeft ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dialog, IDC_SNAP_RIGHT,
                   settings_.snapRight ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dialog, IDC_ACTION_MAXIMIZE,
                   settings_.snapMaximize ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(dialog, IDC_ACTION_MINIMIZE,
                   settings_.snapMinimize ? BST_CHECKED : BST_UNCHECKED);
    SetDlgItemInt(dialog, IDC_MIN_DISTANCE,
                  static_cast<UINT>(settings_.minDistancePx), FALSE);
    SetDlgItemInt(dialog, IDC_MIN_SPEED,
                  static_cast<UINT>(settings_.minSpeedPxPerSecond), FALSE);

    dialogLogLevel_ = settings_.logLevel <= kLogLevelError
                          ? settings_.logLevel
                          : kLogLevelInfo;
    CheckDlgButton(dialog, IDC_LOG_ENABLED,
                   settings_.logEnabled ? BST_CHECKED : BST_UNCHECKED);
    SetLogRadiosEnabled(dialog, settings_.logEnabled);
    InvalidateLogRadios(dialog);

    ApplyWindowTheme(dialog);
    SetFocus(GetDlgItem(dialog, IDC_ENABLED));
}

void App::SaveSettingsFromDialog(HWND dialog) {
    Settings updated = settings_;

    BOOL distanceValid = FALSE;
    const UINT distance =
        GetDlgItemInt(dialog, IDC_MIN_DISTANCE, &distanceValid, FALSE);
    int minDistance =
        distanceValid ? static_cast<int>(distance) : updated.minDistancePx;
    minDistance = std::max(kMinDistanceLow, std::min(kMinDistanceHigh, minDistance));
    if (!distanceValid || static_cast<UINT>(minDistance) != distance) {
        SetDlgItemInt(dialog, IDC_MIN_DISTANCE,
                      static_cast<UINT>(minDistance), FALSE);
    }

    BOOL speedValid = FALSE;
    const UINT speed = GetDlgItemInt(dialog, IDC_MIN_SPEED, &speedValid, FALSE);
    int minSpeed = speedValid ? static_cast<int>(speed)
                              : updated.minSpeedPxPerSecond;
    minSpeed = std::max(kMinSpeedLow, std::min(kMinSpeedHigh, minSpeed));
    if (!speedValid || static_cast<UINT>(minSpeed) != speed) {
        SetDlgItemInt(dialog, IDC_MIN_SPEED, static_cast<UINT>(minSpeed), FALSE);
    }

    updated.enabled =
        IsDlgButtonChecked(dialog, IDC_ENABLED) == BST_CHECKED;
    updated.minDistancePx = minDistance;
    updated.minSpeedPxPerSecond = minSpeed;
    updated.snapLeft = IsDlgButtonChecked(dialog, IDC_SNAP_LEFT) == BST_CHECKED;
    updated.snapRight =
        IsDlgButtonChecked(dialog, IDC_SNAP_RIGHT) == BST_CHECKED;
    updated.snapMaximize =
        IsDlgButtonChecked(dialog, IDC_ACTION_MAXIMIZE) == BST_CHECKED;
    updated.snapMinimize =
        IsDlgButtonChecked(dialog, IDC_ACTION_MINIMIZE) == BST_CHECKED;
    updated.logEnabled =
        IsDlgButtonChecked(dialog, IDC_LOG_ENABLED) == BST_CHECKED;
    updated.logLevel = dialogLogLevel_;
    const bool autoStart =
        IsDlgButtonChecked(dialog, IDC_AUTOSTART) == BST_CHECKED;

    bool settingsSaved = SaveSettings(updated);
    bool autoStartSaved = SetAutoStart(autoStart);
    if (!settingsSaved || !autoStartSaved) {
        const int choice = MessageBoxW(
            dialog,
            L"写入注册表失败。\n是否以管理员身份重试？", L"FlickSnap",
            MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON1);
        if (choice == IDYES) {
            const int result = ApplySettingsElevated(updated, autoStart);
            if (result == 0) {
                settingsSaved = true;
                autoStartSaved = true;
            } else if (result == 4) {
                settingsSaved = true;
                autoStartSaved = false;
            }
        }
    }

    settings_ = updated;
    LogApplySettings(updated.logEnabled, updated.logLevel);

    if (!settingsSaved) {
        MessageBoxW(dialog,
                    L"设置未能写入注册表，本次运行仍会使用新设置。\n"
                    L"请确认当前用户有权限写入 "
                    L"HKEY_CURRENT_USER\\SOFTWARE\\HelaRoro\\FlickSnap。",
                    L"FlickSnap", MB_OK | MB_ICONERROR);
    } else if (!autoStartSaved) {
        MessageBoxW(dialog, L"设置已保存，但开机自动启动写入失败。",
                    L"FlickSnap", MB_OK | MB_ICONWARNING);
    }
}

int App::ApplySettingsElevated(const Settings& settings, bool autoStart) {
    const std::wstring executable = GetExecutablePath();
    if (executable.empty()) {
        return -1;
    }

    wchar_t parameters[320]{};
    wsprintfW(parameters,
              L"--apply-settings %d %d %d %d %d %d %d %d %d %u",
              settings.enabled ? 1 : 0, settings.minDistancePx,
              settings.minSpeedPxPerSecond, autoStart ? 1 : 0,
              settings.snapLeft ? 1 : 0, settings.snapRight ? 1 : 0,
              settings.snapMaximize ? 1 : 0,
              settings.snapMinimize ? 1 : 0, settings.logEnabled ? 1 : 0,
              static_cast<unsigned>(settings.logLevel));

    SHELLEXECUTEINFOW execute{};
    execute.cbSize = sizeof(execute);
    execute.fMask = SEE_MASK_NOCLOSEPROCESS;
    execute.lpVerb = L"runas";
    execute.lpFile = executable.c_str();
    execute.lpParameters = parameters;
    execute.nShow = SW_HIDE;

    if (!ShellExecuteExW(&execute)) {
        LOGW(L"提权失败，GetLastError=%lu",
             static_cast<unsigned long>(GetLastError()));
        return -1;
    }
    if (execute.hProcess == nullptr) {
        return -1;
    }

    const DWORD waitResult = WaitForSingleObject(execute.hProcess, 120000);
    DWORD exitCode = 1;
    if (waitResult == WAIT_OBJECT_0) {
        GetExitCodeProcess(execute.hProcess, &exitCode);
    } else {
        exitCode = static_cast<DWORD>(-2);
    }
    CloseHandle(execute.hProcess);

    LOGI(L"提权写入完成，退出码=%lu", static_cast<unsigned long>(exitCode));
    return static_cast<int>(exitCode);
}

void App::CenterDialog(HWND dialog) const {
    RECT rect{};
    if (!GetWindowRect(dialog, &rect)) {
        return;
    }

    HMONITOR monitor = MonitorFromWindow(dialog, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) {
        return;
    }

    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    const int workWidth = info.rcWork.right - info.rcWork.left;
    const int workHeight = info.rcWork.bottom - info.rcWork.top;
    const int x = info.rcWork.left + (workWidth - width) / 2;
    const int y = info.rcWork.top + (workHeight - height) / 2;
    SetWindowPos(dialog, nullptr, x, y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

INT_PTR CALLBACK App::SettingsProc(HWND dialog, UINT message, WPARAM wParam,
                                   LPARAM lParam) {
    App* app = reinterpret_cast<App*>(
        GetWindowLongPtrW(dialog, GWLP_USERDATA));

    switch (message) {
        case WM_INITDIALOG: {
            app = reinterpret_cast<App*>(lParam);
            SetWindowLongPtrW(dialog, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(app));
            app->settingsDialog_ = dialog;

            HICON icon = LoadAppIcon(true);
            SendMessageW(dialog, WM_SETICON, ICON_BIG,
                         reinterpret_cast<LPARAM>(icon));
            SendMessageW(dialog, WM_SETICON, ICON_SMALL,
                         reinterpret_cast<LPARAM>(icon));

            app->BuildSettingsDialog(dialog);
            app->CenterDialog(dialog);
            return TRUE;
        }

        case WM_ERASEBKGND: {
            RECT rect{};
            GetClientRect(dialog, &rect);
            FillRect(reinterpret_cast<HDC>(wParam), &rect, g_ui.brPage);
            return TRUE;
        }

        case WM_CTLCOLORDLG:
            return reinterpret_cast<LRESULT>(g_ui.brPage);

        case WM_CTLCOLORSTATIC: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            const int id = GetDlgCtrlID(reinterpret_cast<HWND>(lParam));
            const bool section =
                id >= IDC_SECTION_FIRST && id <= IDC_SECTION_LAST;
            SetTextColor(dc, section ? g_ui.text : g_ui.subText);
            SetBkColor(dc, g_ui.pageBg);
            return reinterpret_cast<LRESULT>(g_ui.brPage);
        }

        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, g_ui.fieldText);
            SetBkColor(dc, g_ui.fieldBg);
            return reinterpret_cast<LRESULT>(g_ui.brField);
        }

        case WM_CTLCOLORBTN: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, g_ui.text);
            SetBkColor(dc, g_ui.pageBg);
            return reinterpret_cast<LRESULT>(g_ui.brPage);
        }

        case WM_DRAWITEM: {
            const auto* item = reinterpret_cast<LPDRAWITEMSTRUCT>(lParam);
            if (app == nullptr || item->CtlType != ODT_BUTTON ||
                item->CtlID < IDC_LOG_DEBUG || item->CtlID > IDC_LOG_ERROR) {
                break;
            }

            HDC dc = item->hDC;
            const RECT rect = item->rcItem;
            FillRect(dc, &rect, g_ui.brPage);

            const bool checked =
                app->dialogLogLevel_ ==
                static_cast<DWORD>(item->CtlID - IDC_LOG_DEBUG);
            const bool disabled = (item->itemState & ODS_DISABLED) != 0;
            const int diameter = MulDiv(14, app->dialogDpi_, kBaseDpi);
            const int dotX = rect.left + MulDiv(2, app->dialogDpi_, kBaseDpi);
            const int dotY =
                rect.top + ((rect.bottom - rect.top) - diameter) / 2;
            DrawRadioDot(item->hwndItem, dc, dotX, dotY, diameter, checked,
                         disabled);

            wchar_t text[64] = {};
            GetWindowTextW(item->hwndItem, text, ARRAYSIZE(text));
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, disabled ? g_ui.subText : g_ui.text);
            RECT textRect = rect;
            textRect.left =
                dotX + diameter + MulDiv(7, app->dialogDpi_, kBaseDpi);
            DrawTextW(dc, text, -1, &textRect,
                      DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            return TRUE;
        }

        case WM_COMMAND:
            if (app == nullptr) {
                return FALSE;
            }

            switch (LOWORD(wParam)) {
                case IDC_ABOUT_BUTTON:
                    ShowAboutDialog(dialog);
                    return TRUE;

                case IDC_CLOSE_BUTTON:
                case IDOK:
                case IDCANCEL:
                    // 关闭即保存（与 SingleStart 一致，没有单独的“保存”按钮）
                    app->SaveSettingsFromDialog(dialog);
                    EndDialog(dialog, LOWORD(wParam) == IDCANCEL ? IDCANCEL
                                                                 : IDOK);
                    return TRUE;

                case IDC_LOG_ENABLED:
                    if (HIWORD(wParam) == BN_CLICKED) {
                        const bool on =
                            IsDlgButtonChecked(dialog, IDC_LOG_ENABLED) ==
                            BST_CHECKED;
                        SetLogRadiosEnabled(dialog, on);
                    }
                    return TRUE;

                case IDC_LOG_DEBUG:
                case IDC_LOG_INFO:
                case IDC_LOG_WARNING:
                case IDC_LOG_ERROR:
                    if (HIWORD(wParam) == BN_CLICKED) {
                        app->dialogLogLevel_ = static_cast<DWORD>(
                            LOWORD(wParam) - IDC_LOG_DEBUG);
                        InvalidateLogRadios(dialog);
                    }
                    return TRUE;

                default:
                    break;
            }
            break;

        case WM_CLOSE:
            if (app != nullptr) {
                app->SaveSettingsFromDialog(dialog);
            }
            EndDialog(dialog, IDCANCEL);
            return TRUE;

        case WM_DESTROY:
            if (app != nullptr && app->settingsDialog_ == dialog) {
                app->settingsDialog_ = nullptr;
            }
            return FALSE;

        default:
            break;
    }

    return FALSE;
}

void App::OnMouseDown(POINT point) {
    CancelDrag();
    if (!settings_.enabled) {
        return;
    }

    HWND target = FindTargetWindow(point);
    LOGD(L"按下 point=%ld,%ld target=%p", point.x, point.y,
         reinterpret_cast<void*>(target));
    if (target == nullptr) {
        return;
    }

    const LRESULT hit = HitTestWindow(target, point);
    if (hit >= HTLEFT && hit <= HTBORDER) {
        LOGD(L"忽略：按在缩放边框上");
        return;
    }

    RECT rect{};
    if (!GetWindowRect(target, &rect)) {
        return;
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(target, &processId);
    if (processId == 0 || processId == GetCurrentProcessId()) {
        return;
    }

    if (IsIconic(target)) {
        return;
    }

    drag_.active = true;
    drag_.window = target;
    drag_.processId = processId;
    drag_.startRect = rect;
    drag_.detector.Start(point.x, point.y, GetTickCount64());

    LOGD(L"开始拖动 pid=%lu rect=%ld,%ld,%ld,%ld",
         static_cast<unsigned long>(processId), rect.left, rect.top, rect.right,
         rect.bottom);
}

void App::OnMouseMove(POINT point) {
    if (!drag_.active) {
        return;
    }

    // Do not query the physical button state here.  A low-level hook receives
    // every button-up event, and GetAsyncKeyState can lag for injected or
    // remote input.  Relying on WM_LBUTTONUP keeps the gesture reliable.
    drag_.detector.AddSample(point.x, point.y, GetTickCount64());
}

void App::OnMouseUp(POINT point) {
    if (!drag_.active) {
        return;
    }

    drag_.active = false;

    if (!settings_.enabled) {
        CancelDrag();
        return;
    }

    if (!IsWindow(drag_.window) || IsIconic(drag_.window) ||
        !IsWindowVisible(drag_.window)) {
        CancelDrag();
        return;
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(drag_.window, &processId);
    if (processId != drag_.processId) {
        CancelDrag();
        return;
    }

    auto pending = std::unique_ptr<PendingSwipe>(new (std::nothrow)
                                                     PendingSwipe());
    if (!pending) {
        CancelDrag();
        return;
    }

    pending->window = drag_.window;
    pending->processId = drag_.processId;
    pending->startRect = drag_.startRect;
    pending->detector = drag_.detector;
    pending->detector.AddSample(point.x, point.y, GetTickCount64());

    LOGD(L"松开 point=%ld,%ld samples=%d", point.x, point.y,
         pending->detector.SampleCount());

    PendingSwipe* raw = pending.release();
    if (!PostMessageW(window_, kSwipeFinishedMessage, 0,
                      reinterpret_cast<LPARAM>(raw))) {
        delete raw;
    }

    CancelDrag();
}

void App::CancelDrag() {
    drag_.active = false;
    drag_.window = nullptr;
    drag_.processId = 0;
    drag_.startRect = RECT{};
    drag_.detector.Reset();
}

bool App::IsExcludedWindowClass(const wchar_t* className) {
    static const wchar_t* const kExcluded[] = {
        L"Progman",
        L"WorkerW",
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"NotifyIconOverflowWindow",
        L"TopLevelWindowForOverflowXamlIsland",
        L"Windows.UI.Core.CoreWindow",
        L"ApplicationManager_DesktopShellWindow",
        L"XamlExplorerHostIslandWindow",
        L"#32768",
        L"ComboLBox",
    };

    for (const wchar_t* excluded : kExcluded) {
        if (lstrcmpW(className, excluded) == 0) {
            return true;
        }
    }
    return false;
}

HWND App::FindTargetWindow(POINT point) const {
    HWND hit = WindowFromPoint(point);
    if (hit == nullptr) {
        return nullptr;
    }

    HWND root = GetAncestor(hit, GA_ROOT);
    if (root == nullptr || root == window_) {
        return nullptr;
    }

    if (!IsWindowVisible(root) || IsIconic(root)) {
        return nullptr;
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(root, &processId);
    if (processId == 0 || processId == GetCurrentProcessId()) {
        return nullptr;
    }

    const LONG_PTR style = GetWindowLongPtrW(root, GWL_STYLE);
    if ((style & WS_VISIBLE) == 0) {
        return nullptr;
    }

    const LONG_PTR extendedStyle = GetWindowLongPtrW(root, GWL_EXSTYLE);
    if ((extendedStyle & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) != 0) {
        return nullptr;
    }

    wchar_t className[256]{};
    if (GetClassNameW(root, className, ARRAYSIZE(className)) == 0) {
        return nullptr;
    }
    if (IsExcludedWindowClass(className)) {
        return nullptr;
    }

    RECT rect{};
    if (!GetWindowRect(root, &rect)) {
        return nullptr;
    }
    if (rect.right - rect.left < 40 || rect.bottom - rect.top < 40) {
        return nullptr;
    }

    return root;
}

LRESULT App::HitTestWindow(HWND window, POINT point) const {
    DWORD_PTR result = 0;
    const LRESULT sent = SendMessageTimeoutW(
        window, WM_NCHITTEST, 0, MAKELPARAM(point.x, point.y),
        SMTO_ABORTIFHUNG, 50, &result);
    if (sent != 0) {
        return static_cast<LRESULT>(result);
    }

    // Fallback for windows that do not answer WM_NCHITTEST in time.
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    if ((style & WS_THICKFRAME) == 0) {
        return HTCLIENT;
    }

    RECT rect{};
    if (!GetWindowRect(window, &rect)) {
        return HTCLIENT;
    }

    const int frameX =
        GetSystemMetrics(SM_CXSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
    const int frameY =
        GetSystemMetrics(SM_CYSIZEFRAME) + GetSystemMetrics(SM_CXPADDEDBORDER);
    const bool left = point.x < rect.left + frameX;
    const bool right = point.x >= rect.right - frameX;
    const bool top = point.y < rect.top + frameY;
    const bool bottom = point.y >= rect.bottom - frameY;

    if (top && left) {
        return HTTOPLEFT;
    }
    if (top && right) {
        return HTTOPRIGHT;
    }
    if (bottom && left) {
        return HTBOTTOMLEFT;
    }
    if (bottom && right) {
        return HTBOTTOMRIGHT;
    }
    if (left) {
        return HTLEFT;
    }
    if (right) {
        return HTRIGHT;
    }
    if (top) {
        return HTTOP;
    }
    if (bottom) {
        return HTBOTTOM;
    }
    return HTCLIENT;
}

void App::EvaluateSwipe(PendingSwipe* rawPending) {
    std::unique_ptr<PendingSwipe> pending(rawPending);
    if (!pending) {
        return;
    }

    if (!IsWindow(pending->window) || IsIconic(pending->window) ||
        !IsWindowVisible(pending->window)) {
        return;
    }

    DWORD processId = 0;
    GetWindowThreadProcessId(pending->window, &processId);
    if (processId != pending->processId) {
        return;
    }

    RECT endRect{};
    if (!GetWindowRect(pending->window, &endRect)) {
        return;
    }

    const int windowDx = endRect.left - pending->startRect.left;
    const int windowDy = endRect.top - pending->startRect.top;

    swipe::Config config;
    const int dpi = static_cast<int>(GetWindowDpiCompat(pending->window));
    config.minDistancePx = MulDiv(settings_.minDistancePx, dpi, kBaseDpi);
    config.minSpeedPxPerSecond =
        MulDiv(settings_.minSpeedPxPerSecond, dpi, kBaseDpi);

    const swipe::Direction direction = pending->detector.Finish(
        windowDx, windowDy, GetTickCount64(), config);
    LOGD(L"判定 dx=%d dy=%d samples=%d direction=%d dpi=%d", windowDx, windowDy,
         pending->detector.SampleCount(), static_cast<int>(direction), dpi);
    if (direction == swipe::Direction::None) {
        return;
    }

    ScheduleSystemAction(pending->window, direction);
}

void App::ScheduleSystemAction(HWND target, swipe::Direction direction) {
    if (!IsWindow(target) || direction == swipe::Direction::None) {
        return;
    }

    if (snapTimer_ != 0) {
        KillTimer(window_, kSnapActionTimer);
        snapTimer_ = 0;
    }

    pendingAction_.window = target;
    pendingAction_.direction = direction;
    snapTimer_ = SetTimer(window_, kSnapActionTimer, kSnapDelayMs, nullptr);
    if (snapTimer_ == 0) {
        pendingAction_ = PendingAction{};
        PerformSystemAction(target, direction);
    }
}

void App::PerformSystemAction(HWND target, swipe::Direction direction) {
    if (!IsWindow(target) || IsIconic(target) || !IsWindowVisible(target) ||
        direction == swipe::Direction::None) {
        return;
    }

    // Never act on a different foreground window: if the user moved focus
    // during the short delay, cancel instead.
    if (GetAncestor(GetForegroundWindow(), GA_ROOT) != target) {
        LOGD(L"跳过动作：目标已不在前台");
        return;
    }

    if ((GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0) {
        LOGD(L"跳过动作：又开始了新的拖动");
        return;
    }

    bool regionEnabled = true;
    switch (direction) {
        case swipe::Direction::Left:
            regionEnabled = settings_.snapLeft;
            break;
        case swipe::Direction::Right:
            regionEnabled = settings_.snapRight;
            break;
        case swipe::Direction::Up:
            regionEnabled = settings_.snapMaximize;
            break;
        case swipe::Direction::Down:
            regionEnabled = settings_.snapMinimize;
            break;
        default:
            break;
    }
    if (!regionEnabled) {
        LOGD(L"跳过动作：该方向已关闭 dir=%d",
             static_cast<int>(direction));
        return;
    }

    if (direction == swipe::Direction::Down) {
        ShowWindowAsync(target, SW_MINIMIZE);
        LOGI(L"执行系统动作：最小化");
        return;
    }

    // Left/right use native Aero Snap, which also provides restore-size
    // behavior and the system Snap Assist UI.  Up uses native maximize.
    WORD arrow = VK_LEFT;
    if (direction == swipe::Direction::Right) {
        arrow = VK_RIGHT;
    } else if (direction == swipe::Direction::Up) {
        arrow = VK_UP;
    }

    INPUT input[4]{};
    input[0].type = INPUT_KEYBOARD;
    input[0].ki.wVk = VK_LWIN;
    input[1].type = INPUT_KEYBOARD;
    input[1].ki.wVk = arrow;
    input[1].ki.dwFlags = KEYEVENTF_EXTENDEDKEY;
    input[2].type = INPUT_KEYBOARD;
    input[2].ki.wVk = arrow;
    input[2].ki.dwFlags = KEYEVENTF_EXTENDEDKEY | KEYEVENTF_KEYUP;
    input[3].type = INPUT_KEYBOARD;
    input[3].ki.wVk = VK_LWIN;
    input[3].ki.dwFlags = KEYEVENTF_KEYUP;

    const UINT sent = SendInput(ARRAYSIZE(input), input, sizeof(INPUT));
    LOGI(L"执行系统动作：dir=%d 快捷键发送=%u", static_cast<int>(direction),
         sent);
}

void EnableDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32 != nullptr) {
        using SetProcessDpiAwarenessContextFn = BOOL(WINAPI*)(HANDLE);
        const FARPROC address =
            GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        if (address != nullptr) {
            SetProcessDpiAwarenessContextFn setContext = nullptr;
            static_assert(sizeof(setContext) == sizeof(address),
                          "unexpected FARPROC size");
            std::memcpy(&setContext, &address, sizeof(setContext));

            constexpr INT_PTR kPerMonitorAwareV2 = -4;
            constexpr INT_PTR kPerMonitorAware = -3;
            if (setContext(reinterpret_cast<HANDLE>(kPerMonitorAwareV2))) {
                return;
            }
            if (setContext(reinterpret_cast<HANDLE>(kPerMonitorAware))) {
                return;
            }
        }
    }

    SetProcessDPIAware();
}

// Returns -1 when the process was not started as an elevated settings helper.
// Otherwise returns the helper process exit code.
int RunSettingsHelperIfRequested() {
    int argumentCount = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (arguments == nullptr) {
        return -1;
    }

    int result = -1;
    if (argumentCount >= 2 &&
        lstrcmpW(arguments[1], L"--apply-settings") == 0) {
        if (argumentCount < 12) {
            result = 2;
        } else {
            Settings settings;
            settings.enabled = _wtoi(arguments[2]) != 0;
            settings.minDistancePx =
                std::max(40, std::min(1000, _wtoi(arguments[3])));
            settings.minSpeedPxPerSecond =
                std::max(100, std::min(5000, _wtoi(arguments[4])));
            const bool autoStart = _wtoi(arguments[5]) != 0;
            settings.snapLeft = _wtoi(arguments[6]) != 0;
            settings.snapRight = _wtoi(arguments[7]) != 0;
            settings.snapMaximize = _wtoi(arguments[8]) != 0;
            settings.snapMinimize = _wtoi(arguments[9]) != 0;
            settings.logEnabled = _wtoi(arguments[10]) != 0;
            settings.logLevel = static_cast<DWORD>(
                std::max(0, std::min(3, _wtoi(arguments[11]))));

            result = SaveSettings(settings) ? 0 : 3;
            if (result == 0 && !SetAutoStart(autoStart)) {
                result = 4;
            }
        }
    }

    LocalFree(arguments);
    return result;
}

// 命令行里是否带了某个开关（用于识别“提权重启”标记）
bool HasCommandLineArgument(const wchar_t* expected) {
    int argumentCount = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (arguments == nullptr) {
        return false;
    }

    bool found = false;
    for (int i = 1; i < argumentCount; ++i) {
        if (lstrcmpiW(arguments[i], expected) == 0) {
            found = true;
            break;
        }
    }

    LocalFree(arguments);
    return found;
}

bool IsProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }

    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation,
                                        sizeof(elevation), &size);
    CloseHandle(token);
    return ok != FALSE && elevation.TokenIsElevated != 0;
}

// 把当前命令行（去掉 exe 路径）原样传给提权后的实例，并加上标记避免反复重启
std::wstring BuildElevatedParameters() {
    int argumentCount = 0;
    LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argumentCount);
    if (arguments == nullptr) {
        return std::wstring(L"--elevated");
    }

    std::wstring parameters;
    for (int i = 1; i < argumentCount; ++i) {
        if (!parameters.empty()) {
            parameters += L' ';
        }
        parameters += L'"';
        parameters += arguments[i];
        parameters += L'"';
    }
    if (!parameters.empty()) {
        parameters += L' ';
    }
    parameters += L"--elevated";

    LocalFree(arguments);
    return parameters;
}

// 以管理员身份重新启动自己。返回 true 表示已经拉起提权实例，本进程应当退出；
// 返回 false（例如用户在 UAC 里点了“否”）时按普通权限继续运行。
bool RelaunchElevated() {
    const std::wstring executable = GetExecutablePath();
    if (executable.empty()) {
        return false;
    }

    const std::wstring parameters = BuildElevatedParameters();
    SHELLEXECUTEINFOW execute{};
    execute.cbSize = sizeof(execute);
    execute.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
    execute.lpVerb = L"runas";
    execute.lpFile = executable.c_str();
    execute.lpParameters = parameters.c_str();
    execute.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&execute)) {
        LOGW(L"提权重启失败（可能取消了 UAC 提示），GetLastError=%lu",
             static_cast<unsigned long>(GetLastError()));
        return false;
    }
    if (execute.hProcess != nullptr) {
        CloseHandle(execute.hProcess);
    }
    return true;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE /*previousInstance*/,
                    PWSTR /*commandLine*/, int /*showCommand*/) {
    LogInit();
    LogParseCommandLine(GetCommandLineW());

    const int helperResult = RunSettingsHelperIfRequested();
    if (helperResult >= 0) {
        LogShutdown();
        return helperResult;
    }

    // 以管理员身份运行：普通权限下无法操作以管理员权限打开的窗口，所以启动时先尝试提权。
    // 已经提权（带 --elevated 标记）或在 UAC 里被拒绝时不再重试，避免反复重启。
    if (!HasCommandLineArgument(L"--elevated") && !IsProcessElevated()) {
        if (RelaunchElevated()) {
            LOGI(L"已用管理员身份重新启动");
            LogShutdown();
            return 0;
        }
    }

    EnableDpiAwareness();
    ThemeInit();
    // 这里不查日志路径：查询会为了试探可写性而创建日志文件，未启用日志时不应留下空文件
    LOGI(L"FlickSnap 启动");

    HANDLE instanceMutex =
        CreateMutexW(nullptr, FALSE, L"Local\\FlickSnap.SingleInstance");
    if (instanceMutex == nullptr) {
        MessageBoxW(nullptr, L"无法创建程序互斥体。", kAppDisplayName,
                    MB_OK | MB_ICONERROR);
        ThemeShutdown();
        LogShutdown();
        return 1;
    }

    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(kWindowClass, nullptr);
        if (existing != nullptr) {
            PostMessageW(existing, kShowSettingsMessage, 0, 0);
        } else {
            MessageBoxW(nullptr, L"FlickSnap 已经在运行。", kAppDisplayName,
                        MB_OK | MB_ICONINFORMATION);
        }
        CloseHandle(instanceMutex);
        ThemeShutdown();
        LogShutdown();
        return 0;
    }

    INITCOMMONCONTROLSEX commonControls{};
    commonControls.dwSize = sizeof(commonControls);
    commonControls.dwICC = ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&commonControls);

    int result = 0;
    {
        App app(instance);
        result = app.Run();
    }

    LOGI(L"FlickSnap 退出");
    CloseHandle(instanceMutex);
    ThemeShutdown();
    LogShutdown();
    return result;
}
