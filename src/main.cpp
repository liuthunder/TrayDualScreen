#include <windows.h>
#include <shellapi.h>

#include <string>

#pragma comment(lib, "gdi32.lib")

namespace {

constexpr wchar_t kWindowClassName[] = L"TrayDualScreenWindowClass";
constexpr wchar_t kWindowTitle[] = L"TrayDualScreen";
constexpr wchar_t kTrayTooltip[] = L"TrayDualScreen: \u79FB\u52A8\u6FC0\u6D3B\u7A97\u53E3\u5230\u53E6\u4E00\u663E\u793A\u5668";
constexpr wchar_t kMoveMenuText[] = L"\u79FB\u52A8\u5230\u53E6\u4E00\u663E\u793A\u5668(&M)";
constexpr wchar_t kStartupMenuText[] = L"\u5F00\u673A\u81EA\u542F\u52A8(&S)";
constexpr wchar_t kExitMenuText[] = L"\u9000\u51FA(&X)";
constexpr wchar_t kStartupRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kStartupRunValueName[] = L"TrayDualScreen";
constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\TrayDualScreenSingleInstance";
constexpr UINT kTrayCallbackMessage = WM_APP + 1;
constexpr UINT kRestoreFocusMessage = WM_APP + 2;
constexpr UINT kTrayIconId = 1;
constexpr UINT kMenuExitCommand = 2000;
constexpr UINT kMenuStartupCommand = 2001;
constexpr UINT kMenuMoveCommand = 2002;
constexpr int kDesignIconSize = 16;

UINT gTaskbarCreatedMessage = 0;
HICON gTrayIcon = nullptr;
bool gLaunchAtStartupEnabled = false;
DWORD gLastClickTick = 0;
HANDLE gSingleInstanceMutex = nullptr;
HWINEVENTHOOK gForegroundHook = nullptr;
HWND gTrackedWindow = nullptr;
HWND gMenuTargetWindow = nullptr;
HWND gWinTargetWindow = nullptr;
HWND gMainWindow = nullptr;
HHOOK gKeyboardHook = nullptr;
bool gWinKeyDown = false;
bool gSuppressWinUp = false;

bool AcquireSingleInstanceMutex() {
    gSingleInstanceMutex = CreateMutexW(nullptr, TRUE, kSingleInstanceMutexName);
    if (gSingleInstanceMutex == nullptr) {
        return true;
    }

    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(gSingleInstanceMutex);
        gSingleInstanceMutex = nullptr;
        return false;
    }

    return true;
}

void ReleaseSingleInstanceMutex() {
    if (gSingleInstanceMutex == nullptr) {
        return;
    }

    ReleaseMutex(gSingleInstanceMutex);
    CloseHandle(gSingleInstanceMutex);
    gSingleInstanceMutex = nullptr;
}

std::wstring GetStartupCommandValue() {
    wchar_t executablePath[MAX_PATH]{};
    const DWORD pathLength = GetModuleFileNameW(nullptr, executablePath, static_cast<DWORD>(std::size(executablePath)));
    if (pathLength == 0 || pathLength >= std::size(executablePath)) {
        return {};
    }

    return std::wstring(L"\"") + executablePath + L"\"";
}

bool IsLaunchAtStartupEnabled() {
    wchar_t valueData[1024]{};
    DWORD valueSize = sizeof(valueData);
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        kStartupRunKeyPath,
        kStartupRunValueName,
        RRF_RT_REG_SZ,
        nullptr,
        valueData,
        &valueSize);

    return status == ERROR_SUCCESS && valueData[0] != L'\0';
}

bool SetLaunchAtStartupEnabled(bool enabled) {
    if (enabled) {
        const std::wstring commandValue = GetStartupCommandValue();
        if (commandValue.empty()) {
            return false;
        }

        HKEY runKey = nullptr;
        if (RegCreateKeyExW(
                HKEY_CURRENT_USER, kStartupRunKeyPath, 0, nullptr, REG_OPTION_NON_VOLATILE,
                KEY_SET_VALUE, nullptr, &runKey, nullptr) != ERROR_SUCCESS) {
            return false;
        }

        const LSTATUS setStatus = RegSetValueExW(
            runKey,
            kStartupRunValueName,
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(commandValue.c_str()),
            static_cast<DWORD>((commandValue.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(runKey);
        return setStatus == ERROR_SUCCESS;
    }

    HKEY runKey = nullptr;
    const LSTATUS openStatus = RegOpenKeyExW(HKEY_CURRENT_USER, kStartupRunKeyPath, 0, KEY_SET_VALUE, &runKey);
    if (openStatus == ERROR_FILE_NOT_FOUND) {
        return true;
    }
    if (openStatus != ERROR_SUCCESS) {
        return false;
    }

    const LSTATUS deleteStatus = RegDeleteValueW(runKey, kStartupRunValueName);
    RegCloseKey(runKey);
    return deleteStatus == ERROR_SUCCESS || deleteStatus == ERROR_FILE_NOT_FOUND;
}

void RefreshLaunchAtStartupState() {
    gLaunchAtStartupEnabled = IsLaunchAtStartupEnabled();
}

bool IsTargetWindow(HWND windowHandle) {
    if (windowHandle == nullptr || IsWindow(windowHandle) == FALSE || IsWindowVisible(windowHandle) == FALSE) {
        return false;
    }

    if (GetAncestor(windowHandle, GA_ROOT) != windowHandle) {
        return false;
    }

    wchar_t className[64]{};
    GetClassNameW(windowHandle, className, static_cast<int>(std::size(className)));
    if (lstrcmpW(className, kWindowClassName) == 0 ||
        lstrcmpW(className, L"Shell_TrayWnd") == 0 ||
        lstrcmpW(className, L"NotifyIconOverflowWindow") == 0 ||
        lstrcmpW(className, L"#32768") == 0) {
        return false;
    }

    return (GetWindowLongW(windowHandle, GWL_STYLE) & WS_CAPTION) != 0;
}

void CALLBACK HandleWinEvent(HWINEVENTHOOK, DWORD event, HWND eventWindow, LONG, LONG, DWORD, DWORD) {
    if (event != EVENT_SYSTEM_FOREGROUND) {
        return;
    }

    // 点击托盘图标可能让任务栏或本程序成为前台，这里持续记录用户最近激活过的真实窗口。
    if (IsTargetWindow(eventWindow)) {
        gTrackedWindow = eventWindow;
    }
}

// 优先使用当前前台窗口；若托盘点击已经让前台变成任务栏/菜单，则回退到点击前记录的窗口。
HWND GetTargetWindow() {
    HWND foregroundWindow = GetForegroundWindow();
    if (IsTargetWindow(foregroundWindow)) {
        return foregroundWindow;
    }

    if (IsTargetWindow(gTrackedWindow)) {
        return gTrackedWindow;
    }

    return nullptr;
}

struct OtherMonitorContext {
    HMONITOR current;
    HMONITOR other;
};

BOOL CALLBACK FindOtherMonitorProc(HMONITOR monitor, HDC, LPRECT, LPARAM lParam) {
    OtherMonitorContext* context = reinterpret_cast<OtherMonitorContext*>(lParam);
    if (context->other == nullptr && monitor != context->current) {
        context->other = monitor;
    }
    return TRUE;
}

void MoveWindowToOtherMonitor(HWND windowHandle) {
    const HMONITOR currentMonitor = MonitorFromWindow(windowHandle, MONITOR_DEFAULTTONEAREST);
    OtherMonitorContext monitorContext{currentMonitor, nullptr};
    EnumDisplayMonitors(nullptr, nullptr, FindOtherMonitorProc, reinterpret_cast<LPARAM>(&monitorContext));

    MONITORINFO monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    // 只有一台显示器时没有“另一块屏”，退化为在当前屏最大化。
    if (monitorContext.other == nullptr) {
        monitorContext.other = currentMonitor;
    }
    if (GetMonitorInfoW(monitorContext.other, &monitorInfo) == FALSE) {
        return;
    }

    if (IsIconic(windowHandle) != FALSE || IsZoomed(windowHandle) != FALSE) {
        ShowWindow(windowHandle, SW_RESTORE);
    }

    RECT windowRect{};
    GetWindowRect(windowHandle, &windowRect);
    SetWindowPos(
        windowHandle,
        nullptr,
        monitorInfo.rcWork.left,
        monitorInfo.rcWork.top,
        windowRect.right - windowRect.left,
        windowRect.bottom - windowRect.top,
        SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(windowHandle, SW_MAXIMIZE);
}

// 移动完成后把焦点和激活状态还给目标窗口，避免点击托盘后原窗口失活。
void ActivateWindow(HWND windowHandle) {
    const DWORD currentThreadId = GetCurrentThreadId();
    const DWORD targetThreadId = GetWindowThreadProcessId(windowHandle, nullptr);
    const bool attachInput = targetThreadId != 0 && targetThreadId != currentThreadId;
    if (attachInput) {
        AttachThreadInput(currentThreadId, targetThreadId, TRUE);
    }

    GUITHREADINFO threadInfo{};
    threadInfo.cbSize = sizeof(threadInfo);
    HWND focusWindow = nullptr;
    if (GetGUIThreadInfo(targetThreadId, &threadInfo) != FALSE) {
        focusWindow = threadInfo.hwndFocus;
    }

    BringWindowToTop(windowHandle);
    SetForegroundWindow(windowHandle);
    SetActiveWindow(windowHandle);
    if (IsWindow(focusWindow) != FALSE) {
        SetFocus(focusWindow);
    }

    if (attachInput) {
        AttachThreadInput(currentThreadId, targetThreadId, FALSE);
    }
}

void MoveActiveWindowToOtherMonitor(HWND explicitTarget = nullptr) {
    HWND windowHandle = IsTargetWindow(explicitTarget) ? explicitTarget : GetTargetWindow();
    if (windowHandle == nullptr) {
        return;
    }

    MoveWindowToOtherMonitor(windowHandle);
    ActivateWindow(windowHandle);
    gTrackedWindow = windowHandle;
}

// Win+C 被系统（Copilot/搜索）占用，RegisterHotKey 会失败，只能用低层键盘钩子拦截。
// 吞掉 C 的按下和抬起，避免再触发系统快捷键；Win 键本身照常传递，不影响其它 Win 组合键。
LRESULT CALLBACK KeyboardHookProc(int code, WPARAM wParam, LPARAM lParam) {
    if (code == HC_ACTION) {
        const auto* keyboard = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        const bool keyUp = (keyboard->flags & LLKHF_UP) != 0;
        if (keyboard->vkCode == VK_LWIN || keyboard->vkCode == VK_RWIN) {
            if (keyUp && gSuppressWinUp) {
                // Win 抬起交给系统（否则 Win 键状态会卡住），处理完再把目标窗口置前。
                gSuppressWinUp = false;
                PostMessageW(gMainWindow, kRestoreFocusMessage, 0, 0);
            }
            gWinKeyDown = !keyUp;
            // Win 按下就锁定当前窗口；随后系统可能把前台切到开始菜单。
            if (!keyUp) {
                gWinTargetWindow = IsTargetWindow(gTrackedWindow) ? gTrackedWindow : GetTargetWindow();
            }
        } else if (keyboard->vkCode == 'C' && gWinKeyDown) {
            static DWORD lastHotkeyTick = 0;
            const DWORD currentTick = GetTickCount();
            if (!keyUp && currentTick - lastHotkeyTick > 300) {
                if (IsTargetWindow(gWinTargetWindow)) {
                    MoveActiveWindowToOtherMonitor(gWinTargetWindow);
                }
                lastHotkeyTick = currentTick;
                gSuppressWinUp = true;
            }
            return 1;
        }
    }
    return CallNextHookEx(gKeyboardHook, code, wParam, lParam);
}

bool ShouldSuppressDuplicateClick() {
    constexpr DWORD kDuplicateWindowMs = 300;
    const DWORD currentTick = GetTickCount();
    if (currentTick - gLastClickTick <= kDuplicateWindowMs) {
        return true;
    }

    gLastClickTick = currentTick;
    return false;
}

bool InsideRoundedRect(float x, float y, float left, float top, float right, float bottom, float radius) {
    if (x < left || x > right || y < top || y > bottom) {
        return false;
    }

    const float dx = (x < left + radius) ? left + radius - x : (x > right - radius ? x - (right - radius) : 0.0f);
    const float dy = (y < top + radius) ? top + radius - y : (y > bottom - radius ? y - (bottom - radius) : 0.0f);
    return dx * dx + dy * dy <= radius * radius;
}

bool InsideTriangle(float x, float y, float ax, float ay, float bx, float by, float cx, float cy) {
    const float d1 = (x - bx) * (ay - by) - (ax - bx) * (y - by);
    const float d2 = (x - cx) * (by - cy) - (bx - cx) * (y - cy);
    const float d3 = (x - ax) * (cy - ay) - (cx - ax) * (y - ay);
    return !((d1 < 0 || d2 < 0 || d3 < 0) && (d1 > 0 || d2 > 0 || d3 > 0));
}

// 16x16 设计网格上的图形：左屏实心（当前屏）、右屏描边（目标屏）、下方右向箭头。
// 只留 0.5 的设计边距，尽可能占满图标，小尺寸下才显得够大。
bool IsInsideGlyph(float x, float y) {
    if (InsideRoundedRect(x, y, 0.5f, 0.9f, 7.6f, 8.7f, 1.5f)) {
        return true;
    }
    if (InsideRoundedRect(x, y, 8.4f, 0.9f, 15.5f, 8.7f, 1.5f) &&
        !InsideRoundedRect(x, y, 9.4f, 1.9f, 14.5f, 7.7f, 0.5f)) {
        return true;
    }
    if (x >= 1.2f && x <= 10.3f && y >= 11.3f && y <= 12.7f) {
        return true;
    }
    return InsideTriangle(x, y, 15.5f, 12.0f, 10.3f, 9.4f, 10.3f, 14.6f);
}

HICON CreateTrayIcon() {
    // 任务栏会把 SM_CXSMICON 的小图标再放大 1.5 倍绘制，按放大后的尺寸出图才不会被拉伸糊掉。
    int iconSize = MulDiv(GetSystemMetrics(SM_CXSMICON), 3, 2);
    if (iconSize < kDesignIconSize) {
        iconSize = kDesignIconSize;
    }

    // 32 位 DIB：背景完全透明，只画图形本身，天然与任务栏同色，且带 alpha 抗锯齿。
    BITMAPINFO bitmapInfo{};
    bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmapInfo.bmiHeader.biWidth = iconSize;
    bitmapInfo.bmiHeader.biHeight = -iconSize;
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;
    bitmapInfo.bmiHeader.biCompression = BI_RGB;

    void* pixels = nullptr;
    HDC screenDc = GetDC(nullptr);
    HBITMAP colorBitmap = CreateDIBSection(screenDc, &bitmapInfo, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (screenDc != nullptr) {
        ReleaseDC(nullptr, screenDc);
    }
    if (colorBitmap == nullptr || pixels == nullptr) {
        if (colorBitmap != nullptr) {
            DeleteObject(colorBitmap);
        }
        return nullptr;
    }

    constexpr int kSamples = 5;
    constexpr BYTE kRed = 34;
    constexpr BYTE kGreen = 197;
    constexpr BYTE kBlue = 94;
    const float step = static_cast<float>(kDesignIconSize) / static_cast<float>(iconSize);
    auto* pixelData = static_cast<DWORD*>(pixels);
    for (int y = 0; y < iconSize; ++y) {
        for (int x = 0; x < iconSize; ++x) {
            int covered = 0;
            for (int sampleY = 0; sampleY < kSamples; ++sampleY) {
                for (int sampleX = 0; sampleX < kSamples; ++sampleX) {
                    const float designX = (x + (sampleX + 0.5f) / kSamples) * step;
                    const float designY = (y + (sampleY + 0.5f) / kSamples) * step;
                    if (IsInsideGlyph(designX, designY)) {
                        ++covered;
                    }
                }
            }
            const BYTE alpha = static_cast<BYTE>(covered * 255 / (kSamples * kSamples));
            // 32bpp DIB 的内存顺序是 BGRA（低字节为 B），预乘 alpha 以免出现亮边。
            pixelData[y * iconSize + x] = (static_cast<DWORD>(alpha) << 24) |
                (static_cast<DWORD>(MulDiv(kRed, alpha, 255)) << 16) |
                (static_cast<DWORD>(MulDiv(kGreen, alpha, 255)) << 8) |
                static_cast<DWORD>(MulDiv(kBlue, alpha, 255));
        }
    }

    HBITMAP maskBitmap = CreateBitmap(iconSize, iconSize, 1, 1, nullptr);
    if (maskBitmap == nullptr) {
        DeleteObject(colorBitmap);
        return nullptr;
    }
    HDC maskDc = CreateCompatibleDC(nullptr);
    HGDIOBJ previousMaskBitmap = SelectObject(maskDc, maskBitmap);
    PatBlt(maskDc, 0, 0, iconSize, iconSize, BLACKNESS);
    SelectObject(maskDc, previousMaskBitmap);
    DeleteDC(maskDc);

    ICONINFO iconInfo{};
    iconInfo.fIcon = TRUE;
    iconInfo.hbmColor = colorBitmap;
    iconInfo.hbmMask = maskBitmap;
    HICON iconHandle = CreateIconIndirect(&iconInfo);

    DeleteObject(colorBitmap);
    DeleteObject(maskBitmap);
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
    lstrcpynW(notifyIcon.szTip, kTrayTooltip, static_cast<int>(std::size(notifyIcon.szTip)));
    return Shell_NotifyIconW(message, &notifyIcon) == TRUE;
}

void ShowContextMenu(HWND windowHandle, POINT cursorPosition) {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }

    RefreshLaunchAtStartupState();
    AppendMenuW(menu, MF_STRING, kMenuMoveCommand, kMoveMenuText);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(
        menu,
        MF_STRING | (gLaunchAtStartupEnabled ? MF_CHECKED : MF_UNCHECKED),
        kMenuStartupCommand,
        kStartupMenuText);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuExitCommand, kExitMenuText);
    SetMenuDefaultItem(menu, kMenuMoveCommand, FALSE);

    // 与托盘资源管理器一致：先用 AttachThreadInput 抢到前台，菜单才能正常弹出和消失。
    const DWORD currentThreadId = GetCurrentThreadId();
    HWND foregroundWindow = GetForegroundWindow();
    const DWORD foregroundThreadId = foregroundWindow != nullptr
        ? GetWindowThreadProcessId(foregroundWindow, nullptr) : 0;
    const bool attachInput = foregroundThreadId != 0 && foregroundThreadId != currentThreadId;
    if (attachInput) {
        AttachThreadInput(currentThreadId, foregroundThreadId, TRUE);
    }
    BringWindowToTop(windowHandle);
    SetForegroundWindow(windowHandle);
    SetActiveWindow(windowHandle);
    if (attachInput) {
        AttachThreadInput(currentThreadId, foregroundThreadId, FALSE);
    }

    const UINT command = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        cursorPosition.x,
        cursorPosition.y,
        0,
        windowHandle,
        nullptr);
    DestroyMenu(menu);
    PostMessageW(windowHandle, WM_NULL, 0, 0);

    switch (command) {
    case kMenuMoveCommand:
        MoveActiveWindowToOtherMonitor(gMenuTargetWindow);
        return;

    case kMenuStartupCommand: {
        const bool targetState = !gLaunchAtStartupEnabled;
        if (SetLaunchAtStartupEnabled(targetState)) {
            gLaunchAtStartupEnabled = targetState;
        } else {
            RefreshLaunchAtStartupState();
        }
        return;
    }

    case kMenuExitCommand:
        DestroyWindow(windowHandle);
        return;

    default:
        return;
    }
}

LRESULT CALLBACK WindowProcedure(HWND windowHandle, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == gTaskbarCreatedMessage) {
        UpdateTrayIcon(windowHandle, NIM_ADD);
        return 0;
    }

    if (message == kRestoreFocusMessage) {
        // 搜索面板在 Win 抬起之后才出现，延迟一点再把目标窗口抢回前台。
        SetTimer(windowHandle, 1, 200, nullptr);
        return 0;
    }
    if (message == WM_TIMER && wParam == 1) {
        KillTimer(windowHandle, 1);
        wchar_t className[64]{};
        HWND foregroundWindow = GetForegroundWindow();
        GetClassNameW(foregroundWindow, className, static_cast<int>(std::size(className)));
        if (lstrcmpW(className, L"Windows.UI.Core.CoreWindow") == 0) {
            keybd_event(VK_ESCAPE, 0, 0, 0);
            keybd_event(VK_ESCAPE, 0, 2, 0);
        }
        if (IsTargetWindow(gWinTargetWindow)) {
            ActivateWindow(gWinTargetWindow);
        }
        return 0;
    }

    switch (message) {
    case WM_CREATE:
        RefreshLaunchAtStartupState();
        gTrayIcon = CreateTrayIcon();
        gForegroundHook = SetWinEventHook(
            EVENT_SYSTEM_FOREGROUND,
            EVENT_SYSTEM_FOREGROUND,
            nullptr,
            HandleWinEvent,
            0,
            0,
            WINEVENT_OUTOFCONTEXT);
        gKeyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardHookProc, GetModuleHandleW(nullptr), 0);
        UpdateTrayIcon(windowHandle, NIM_ADD);
        return 0;

    case kTrayCallbackMessage: {
        if (static_cast<UINT>(wParam) != kTrayIconId) {
            return 0;
        }

        switch (static_cast<UINT>(lParam)) {
        case WM_LBUTTONUP:
        case NIN_SELECT:
        case NIN_KEYSELECT:
            if (ShouldSuppressDuplicateClick()) {
                return 0;
            }
            MoveActiveWindowToOtherMonitor();
            return 0;

        case WM_RBUTTONUP:
        case WM_CONTEXTMENU: {
            // 菜单会把前台切到 #32768，先锁定用户点击前正在使用的窗口。
            gMenuTargetWindow = GetTargetWindow();
            POINT cursorPosition{};
            GetCursorPos(&cursorPosition);
            ShowContextMenu(windowHandle, cursorPosition);
            gMenuTargetWindow = nullptr;
            return 0;
        }

        default:
            return 0;
        }
    }

    case WM_DESTROY:
        UpdateTrayIcon(windowHandle, NIM_DELETE);
        if (gForegroundHook != nullptr) {
            UnhookWinEvent(gForegroundHook);
            gForegroundHook = nullptr;
        }
        if (gKeyboardHook != nullptr) {
            UnhookWindowsHookEx(gKeyboardHook);
            gKeyboardHook = nullptr;
        }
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
    if (!AcquireSingleInstanceMutex()) {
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
        ReleaseSingleInstanceMutex();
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
        ReleaseSingleInstanceMutex();
        return 1;
    }
    gMainWindow = windowHandle;

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    ReleaseSingleInstanceMutex();
    return static_cast<int>(message.wParam);
}
