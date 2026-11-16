#include <windows.h>
#include <shellapi.h>

#include <string>

#pragma comment(lib, "gdi32.lib")

namespace {

constexpr wchar_t kWindowClassName[] = L"TrayDualScreenWindowClass";
constexpr wchar_t kWindowTitle[] = L"TrayDualScreen";
constexpr wchar_t kTooltipText[] = L"TrayDualScreen: \u79FB\u52A8\u6FC0\u6D3B\u7A97\u53E3\u5230\u53E6\u4E00\u663E\u793A\u5668";
constexpr UINT kTrayCallbackMessage = WM_APP + 1;
constexpr UINT kMenuExitCommand = 2000;
constexpr UINT kIconSize = 16;
constexpr UINT kTrayIconId = 1001;

UINT gTaskbarCreatedMessage = 0;

HWINEVENTHOOK gForegroundHook = nullptr;
HICON gTrayIcon = nullptr;
HWND gLastForegroundWindow = nullptr;
DWORD gLastForegroundTick = 0;

HWND GetMovableForegroundWindow() {
    HWND windowHandle = GetForegroundWindow();
    if (windowHandle == nullptr || IsWindow(windowHandle) == FALSE || IsWindowVisible(windowHandle) == FALSE) {
        return nullptr;
    }

    HWND rootWindow = GetAncestor(windowHandle, GA_ROOT);
    if (rootWindow != windowHandle) {
        return nullptr;
    }

    wchar_t className[64]{};
    GetClassNameW(rootWindow, className, static_cast<int>(std::size(className)));
    if (lstrcmpW(className, kWindowClassName) == 0 ||
        lstrcmpW(className, L"Shell_TrayWnd") == 0 ||
        lstrcmpW(className, L"NotifyIconOverflowWindow") == 0) {
        return nullptr;
    }

    if ((GetWindowLongW(rootWindow, GWL_STYLE) & WS_CAPTION) == 0) {
        return nullptr;
    }

    return rootWindow;
}

BOOL CALLBACK FindOtherMonitorProc(HMONITOR monitor, HDC, LPRECT, LPARAM lParam) {
    HMONITOR* otherMonitor = reinterpret_cast<HMONITOR*>(lParam);
    if (*otherMonitor == nullptr) {
        *otherMonitor = monitor;
    }
    return TRUE;
}

void MoveActiveWindowToOtherMonitor() {
    HWND windowHandle = GetMovableForegroundWindow();
    if (windowHandle == nullptr) {
        return;
    }

    const HMONITOR currentMonitor = MonitorFromWindow(windowHandle, MONITOR_DEFAULTTONEAREST);
    HMONITOR otherMonitor = nullptr;
    EnumDisplayMonitors(nullptr, nullptr, FindOtherMonitorProc, reinterpret_cast<LPARAM>(&otherMonitor));
    if (otherMonitor == nullptr) {
        return;
    }
    if (otherMonitor == currentMonitor) {
        // 只有一台显示器时，EnumDisplayMonitors 只返回当前显示器，直接放弃。
        return;
    }

    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (GetMonitorInfoW(otherMonitor, &monitorInfo) == FALSE) {
        return;
    }

    if (IsIconic(windowHandle) != FALSE) {
        ShowWindow(windowHandle, SW_RESTORE);
    }
    if (IsZoomed(windowHandle) != FALSE) {
        ShowWindow(windowHandle, SW_RESTORE);
    }

    RECT windowRect{};
    GetWindowRect(windowHandle, &windowRect);
    const int windowWidth = windowRect.right - windowRect.left;
    const int windowHeight = windowRect.bottom - windowRect.top;

    SetWindowPos(
        windowHandle,
        nullptr,
        monitorInfo.rcWork.left,
        monitorInfo.rcWork.top,
        windowWidth,
        windowHeight,
        SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(windowHandle, SW_MAXIMIZE);
    SetForegroundWindow(windowHandle);
}

void CALLBACK HandleWinEvent(HWINEVENTHOOK, DWORD event, HWND, LONG, LONG, DWORD, DWORD) {
    if (event != EVENT_SYSTEM_FOREGROUND) {
        return;
    }

    // 点击托盘图标时本进程窗口会成为前台窗口，记录点击前最后一次真实前台窗口，
    // 用于在无法取到前台窗口（如点击瞬间）时兜底。
    HWND foregroundWindow = GetForegroundWindow();
    if (foregroundWindow == nullptr || GetAncestor(foregroundWindow, GA_ROOT) != foregroundWindow) {
        return;
    }

    wchar_t className[64]{};
    GetClassNameW(foregroundWindow, className, static_cast<int>(std::size(className)));
    if (lstrcmpW(className, kWindowClassName) == 0) {
        return;
    }

    gLastForegroundWindow = foregroundWindow;
    gLastForegroundTick = GetTickCount();
}

void InstallWindowTrackingHooks() {
    gForegroundHook = SetWinEventHook(
        EVENT_SYSTEM_FOREGROUND,
        EVENT_SYSTEM_FOREGROUND,
        nullptr,
        HandleWinEvent,
        0,
        0,
        WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
}

void RemoveWindowTrackingHooks() {
    if (gForegroundHook != nullptr) {
        UnhookWinEvent(gForegroundHook);
        gForegroundHook = nullptr;
    }
}

bool ShouldSuppressDuplicateClick() {
    constexpr DWORD kDuplicateWindowMs = 250;
    const DWORD currentTick = GetTickCount();
    if (gLastForegroundTick != 0 && currentTick - gLastForegroundTick <= kDuplicateWindowMs &&
        gLastForegroundWindow != nullptr) {
        return true;
    }
    return false;
}

HICON CreateTrayIcon() {
    HDC screenDc = GetDC(nullptr);
    if (screenDc == nullptr) {
        return nullptr;
    }

    HDC colorDc = CreateCompatibleDC(screenDc);
    HDC maskDc = CreateCompatibleDC(screenDc);
    HBITMAP colorBitmap = CreateCompatibleBitmap(screenDc, kIconSize, kIconSize);
    HBITMAP maskBitmap = CreateBitmap(kIconSize, kIconSize, 1, 1, nullptr);
    HGDIOBJ previousColorBitmap = SelectObject(colorDc, colorBitmap);
    HGDIOBJ previousMaskBitmap = SelectObject(maskDc, maskBitmap);

    RECT iconBounds{0, 0, static_cast<LONG>(kIconSize), static_cast<LONG>(kIconSize)};
    FillRect(colorDc, &iconBounds, static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
    PatBlt(maskDc, 0, 0, kIconSize, kIconSize, WHITENESS);

    // 双屏图形：两块屏幕，一块实心（当前），一块空心（目标）。
    HBRUSH accentBrush = CreateSolidBrush(RGB(14, 165, 233));
    HPEN accentPen = CreatePen(PS_SOLID, 1, RGB(14, 165, 233));
    HGDIOBJ previousBrush = SelectObject(colorDc, accentBrush);
    HGDIOBJ previousPen = SelectObject(colorDc, accentPen);
    Rectangle(colorDc, 2, 4, 8, 10);
    HBRUSH whiteBrush = static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    SelectObject(colorDc, whiteBrush);
    Rectangle(colorDc, 9, 4, 15, 10);
    MoveToEx(colorDc, 4, 12, nullptr);
    LineTo(colorDc, 12, 12);
    SelectObject(colorDc, previousBrush);
    SelectObject(colorDc, previousPen);
    DeleteObject(accentBrush);
    DeleteObject(accentPen);

    ICONINFO iconInfo{};
    iconInfo.fIcon = TRUE;
    iconInfo.hbmColor = colorBitmap;
    iconInfo.hbmMask = maskBitmap;
    HICON iconHandle = CreateIconIndirect(&iconInfo);

    SelectObject(colorDc, previousColorBitmap);
    SelectObject(maskDc, previousMaskBitmap);
    DeleteObject(colorBitmap);
    DeleteObject(maskBitmap);
    DeleteDC(colorDc);
    DeleteDC(maskDc);
    ReleaseDC(nullptr, screenDc);
    return iconHandle;
}

bool UpdateTrayIcon(HWND windowHandle, DWORD message) {
    NOTIFYICONDATAW notifyIcon{};
    notifyIcon.cbSize = sizeof(notifyIcon);
    notifyIcon.hWnd = windowHandle;
    notifyIcon.uID = kTrayIconId;
    notifyIcon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    notifyIcon.uCallbackMessage = kTrayCallbackMessage;
    notifyIcon.hIcon = gTrayIcon != nullptr ? gTrayIcon : LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    lstrcpynW(notifyIcon.szTip, kTooltipText, static_cast<int>(std::size(notifyIcon.szTip)));
    return Shell_NotifyIconW(message, &notifyIcon) == TRUE;
}

void ShowContextMenu(HWND windowHandle, POINT cursorPosition) {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }

    AppendMenuW(menu, MF_STRING, kMenuExitCommand, L"\u9000\u51FA");

    SetForegroundWindow(windowHandle);
    const UINT command = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        cursorPosition.x,
        cursorPosition.y,
        0,
        windowHandle,
        nullptr);
    DestroyMenu(menu);

    if (command == kMenuExitCommand) {
        DestroyWindow(windowHandle);
    }
}

LRESULT CALLBACK WindowProcedure(HWND windowHandle, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == gTaskbarCreatedMessage) {
        UpdateTrayIcon(windowHandle, NIM_ADD);
        return 0;
    }

    switch (message) {
    case WM_CREATE:
        gTrayIcon = CreateTrayIcon();
        InstallWindowTrackingHooks();
        UpdateTrayIcon(windowHandle, NIM_ADD);
        return 0;

    case kTrayCallbackMessage:
        switch (static_cast<UINT>(lParam)) {
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
        case NIN_SELECT:
            if (ShouldSuppressDuplicateClick()) {
                return 0;
            }
            MoveActiveWindowToOtherMonitor();
            return 0;

        case WM_RBUTTONUP:
        case WM_CONTEXTMENU: {
            POINT cursorPosition{};
            GetCursorPos(&cursorPosition);
            ShowContextMenu(windowHandle, cursorPosition);
            return 0;
        }

        default:
            return 0;
        }

    case WM_DESTROY:
        UpdateTrayIcon(windowHandle, NIM_DELETE);
        RemoveWindowTrackingHooks();
        if (gTrayIcon != nullptr) {
            DestroyIcon(gTrayIcon);
            gTrayIcon = nullptr;
        }
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(windowHandle, message, wParam, lParam);
    }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instanceHandle, HINSTANCE, PWSTR, int) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"TrayDualScreen_SingleInstance");
    if (mutex == nullptr || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex != nullptr) {
            ReleaseMutex(mutex);
            CloseHandle(mutex);
        }
        return 0;
    }

    gTaskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProcedure;
    windowClass.hInstance = instanceHandle;
    windowClass.lpszClassName = kWindowClassName;
    windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));

    if (RegisterClassExW(&windowClass) == 0) {
        return 1;
    }

    HWND windowHandle = CreateWindowExW(
        0,
        kWindowClassName,
        kWindowTitle,
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        nullptr,
        nullptr,
        instanceHandle,
        nullptr);

    if (windowHandle == nullptr) {
        return 1;
    }

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (mutex != nullptr) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }

    return static_cast<int>(message.wParam);
}
