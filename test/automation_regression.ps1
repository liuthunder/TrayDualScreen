param(
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing

$root = Split-Path -Parent $PSScriptRoot
$exePath = Join-Path $root "build\$Configuration\TrayDualScreen.exe"
if (-not (Test-Path $exePath)) {
    throw "Executable not found: $exePath. Build the project first."
}

Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class TrayDualScreenTestNative {
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

    [StructLayout(LayoutKind.Sequential)]
    public struct RECT {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct NOTIFYICONIDENTIFIER {
        public uint cbSize;
        public IntPtr hWnd;
        public uint uID;
        public Guid guidItem;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct MENUITEMINFOW {
        public uint cbSize;
        public uint fMask;
        public uint fType;
        public uint fState;
        public uint wID;
        public IntPtr hSubMenu;
        public IntPtr hbmpChecked;
        public IntPtr hbmpUnchecked;
        public IntPtr dwItemData;
        public string dwTypeData;
        public uint cch;
        public IntPtr hbmpItem;
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindow(string className, string windowTitle);

    [DllImport("user32.dll")]
    public static extern bool EnumWindows(EnumWindowsProc callback, IntPtr lParam);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetClassName(IntPtr hWnd, StringBuilder className, int maxCount);

    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern bool IsWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern bool IsZoomed(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern IntPtr GetForegroundWindow();

    [DllImport("user32.dll")]
    public static extern bool SetForegroundWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint processId);

    [DllImport("user32.dll")]
    public static extern bool AttachThreadInput(uint attachId, uint attachToId, bool attach);

    [DllImport("kernel32.dll")]
    public static extern uint GetCurrentThreadId();

    [DllImport("user32.dll")]
    public static extern bool PostMessage(IntPtr hWnd, uint message, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern IntPtr SendMessage(IntPtr hWnd, uint message, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern bool SetCursorPos(int x, int y);

    [DllImport("user32.dll")]
    public static extern void keybd_event(byte virtualKey, byte scanCode, uint flags, UIntPtr extraInfo);

    [DllImport("user32.dll")]
    public static extern int GetMenuItemCount(IntPtr hMenu);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern bool GetMenuItemInfoW(IntPtr hMenu, uint item, bool byPosition, ref MENUITEMINFOW itemInfo);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetMenuStringW(IntPtr hMenu, uint commandId, StringBuilder text, int maxCount, uint flags);

    [DllImport("user32.dll")]
    public static extern bool GetMenuItemRect(IntPtr hWnd, IntPtr hMenu, uint item, out RECT itemRect);

    [DllImport("user32.dll")]
    public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, UIntPtr extraInfo);

    [DllImport("shell32.dll")]
    public static extern int Shell_NotifyIconGetRect(ref NOTIFYICONIDENTIFIER identifier, out RECT iconLocation);

    public static uint GetProcessId(IntPtr hWnd) {
        uint processId;
        GetWindowThreadProcessId(hWnd, out processId);
        return processId;
    }

    public static IntPtr[] FindVisibleWindowsByClass(string targetClass) {
        List<IntPtr> result = new List<IntPtr>();
        EnumWindows(delegate(IntPtr hWnd, IntPtr lParam) {
            if (!IsWindowVisible(hWnd)) {
                return true;
            }
            StringBuilder className = new StringBuilder(256);
            GetClassName(hWnd, className, className.Capacity);
            if (className.ToString() == targetClass) {
                result.Add(hWnd);
            }
            return true;
        }, IntPtr.Zero);
        return result.ToArray();
    }

    public static void ForceForeground(IntPtr hWnd) {
        uint currentThreadId = GetCurrentThreadId();
        uint ignoredProcessId;
        uint targetThreadId = GetWindowThreadProcessId(hWnd, out ignoredProcessId);
        uint foregroundThreadId = GetWindowThreadProcessId(GetForegroundWindow(), out ignoredProcessId);
        bool attachForeground = foregroundThreadId != 0 && foregroundThreadId != currentThreadId;
        bool attachTarget = targetThreadId != 0 && targetThreadId != currentThreadId && targetThreadId != foregroundThreadId;
        if (attachForeground) {
            AttachThreadInput(currentThreadId, foregroundThreadId, true);
        }
        if (attachTarget) {
            AttachThreadInput(currentThreadId, targetThreadId, true);
        }
        SetForegroundWindow(hWnd);
        if (attachTarget) {
            AttachThreadInput(currentThreadId, targetThreadId, false);
        }
        if (attachForeground) {
            AttachThreadInput(currentThreadId, foregroundThreadId, false);
        }
    }
}
'@

$trayCallbackMessage = [uint32]0x8001
$trayIconId = [IntPtr]1
$wmLeftButtonUp = [uint32]0x0202
$wmRightButtonUp = [uint32]0x0205
$wmClose = [uint32]0x0010
$menuExitCommand = [uint32]2000
$menuStartupCommand = [uint32]2001
$menuMoveCommand = [uint32]2002
$mnGetHMenu = [uint32]0x01E1
$miiId = [uint32]0x00000002

$runKeyPath = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$startupValueName = 'TrayDualScreen'

$script:passCount = 0
$script:failCount = 0
$script:process = $null
$script:trayWindow = [IntPtr]::Zero
$script:testForm = $null
$script:originalStartupValue = $null

function Write-TestResult {
    param([bool]$Condition, [string]$Message)

    if ($Condition) {
        $script:passCount++
        Write-Host "PASS: $Message"
    } else {
        $script:failCount++
        Write-Host "FAIL: $Message"
    }
}

function Get-TrayWindow {
    param([int]$ProcessId)

    $window = [TrayDualScreenTestNative]::FindWindow('TrayDualScreenWindowClass', 'TrayDualScreen')
    if ($window -eq [IntPtr]::Zero -or
        [TrayDualScreenTestNative]::GetProcessId($window) -ne $ProcessId) {
        return [IntPtr]::Zero
    }
    return $window
}

function Wait-TrayWindow {
    param([int]$ProcessId, [int]$TimeoutMilliseconds = 10000)

    $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMilliseconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        $window = Get-TrayWindow -ProcessId $ProcessId
        if ($window -ne [IntPtr]::Zero) {
            return $window
        }
        Start-Sleep -Milliseconds 100
    }
    return [IntPtr]::Zero
}

function Test-TrayIconRegistered {
    param([IntPtr]$TrayWindow)

    $identifier = New-Object TrayDualScreenTestNative+NOTIFYICONIDENTIFIER
    $identifier.cbSize = [System.Runtime.InteropServices.Marshal]::SizeOf($identifier)
    $identifier.hWnd = $TrayWindow
    $identifier.uID = 1
    $identifier.guidItem = [Guid]::Empty

    $iconRect = New-Object TrayDualScreenTestNative+RECT
    return [TrayDualScreenTestNative]::Shell_NotifyIconGetRect([ref]$identifier, [ref]$iconRect) -eq 0
}

function Get-StartupValue {
    $value = (Get-ItemProperty -Path $runKeyPath -Name $startupValueName -ErrorAction SilentlyContinue).$startupValueName
    if ($null -eq $value -or [string]$value -eq '') {
        return $null
    }
    return [string]$value
}

function Set-StartupValue {
    param([object]$Value)

    if ($null -eq $Value) {
        Remove-ItemProperty -Path $runKeyPath -Name $startupValueName -ErrorAction SilentlyContinue
        return
    }
    if (-not (Test-Path $runKeyPath)) {
        New-Item -Path $runKeyPath -Force | Out-Null
    }
    Set-ItemProperty -Path $runKeyPath -Name $startupValueName -Value ([string]$Value) -Type String
}

function Wait-MenuWindow {
    param([int]$ProcessId, [int]$TimeoutMilliseconds = 5000)

    $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMilliseconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        $candidate = [TrayDualScreenTestNative]::FindWindow('#32768', $null)
        if ($candidate -ne [IntPtr]::Zero -and
            [TrayDualScreenTestNative]::GetProcessId($candidate) -eq $ProcessId) {
            return $candidate
        }
        Start-Sleep -Milliseconds 50
    }
    return [IntPtr]::Zero
}

function Get-MenuHandle {
    param([IntPtr]$MenuWindow)

    return [TrayDualScreenTestNative]::SendMessage($MenuWindow, $mnGetHMenu, [IntPtr]::Zero, [IntPtr]::Zero)
}

function Open-TrayMenu {
    [TrayDualScreenTestNative]::SetCursorPos(100, 100) | Out-Null
    [TrayDualScreenTestNative]::PostMessage(
        $script:trayWindow,
        $trayCallbackMessage,
        $trayIconId,
        $wmRightButtonUp) | Out-Null
    return Wait-MenuWindow -ProcessId $script:process.Id
}

function Get-MenuItemText {
    param([IntPtr]$MenuHandle, [uint32]$CommandId)

    $text = New-Object System.Text.StringBuilder 128
    [TrayDualScreenTestNative]::GetMenuStringW($MenuHandle, $CommandId, $text, $text.Capacity, 1) | Out-Null
    return $text.ToString()
}

function Invoke-TrayMenuItem {
    param([uint32]$CommandId, [int]$TimeoutMilliseconds = 5000)

    $menuWindow = Open-TrayMenu
    if ($menuWindow -eq [IntPtr]::Zero) {
        return $false
    }

    $menuHandle = Get-MenuHandle -MenuWindow $menuWindow
    if ($menuHandle -eq [IntPtr]::Zero) {
        return $false
    }

    $itemCount = [TrayDualScreenTestNative]::GetMenuItemCount($menuHandle)
    $itemIndex = -1
    for ($index = 0; $index -lt $itemCount; $index++) {
        $itemInfo = New-Object TrayDualScreenTestNative+MENUITEMINFOW
        $itemInfo.cbSize = [System.Runtime.InteropServices.Marshal]::SizeOf($itemInfo)
        $itemInfo.fMask = $miiId
        if ([TrayDualScreenTestNative]::GetMenuItemInfoW(
                $menuHandle, [uint32]$index, $true, [ref]$itemInfo) -and
            $itemInfo.wID -eq $CommandId) {
            $itemIndex = $index
            break
        }
    }
    if ($itemIndex -lt 0) {
        return $false
    }

    $itemRect = New-Object TrayDualScreenTestNative+RECT
    if (-not [TrayDualScreenTestNative]::GetMenuItemRect(
            $menuWindow, $menuHandle, [uint32]$itemIndex, [ref]$itemRect)) {
        return $false
    }

    [TrayDualScreenTestNative]::SetCursorPos(
        [int](($itemRect.Left + $itemRect.Right) / 2),
        [int](($itemRect.Top + $itemRect.Bottom) / 2)) | Out-Null
    Start-Sleep -Milliseconds 150
    [TrayDualScreenTestNative]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 50
    [TrayDualScreenTestNative]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)

    $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMilliseconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        if (-not [TrayDualScreenTestNative]::IsWindow($menuWindow)) {
            return $true
        }
        Start-Sleep -Milliseconds 50
    }
    return $false
}

function Wait-WindowMovedAndMaximized {
    param([IntPtr]$Window, [string]$InitialMonitor, [int]$TimeoutMilliseconds = 5000)

    $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMilliseconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        $currentMonitor = [System.Windows.Forms.Screen]::FromHandle($Window).DeviceName
        if ($currentMonitor -ne $InitialMonitor -and
            [TrayDualScreenTestNative]::IsZoomed($Window)) {
            return $true
        }
        Start-Sleep -Milliseconds 100
    }
    return $false
}

try {
    $script:originalStartupValue = Get-StartupValue

    # 清理上次运行可能残留的搜索面板，否则它会抢占前台让窗口激活断言失败。
    [TrayDualScreenTestNative]::keybd_event(0x1B, 0, 0, [UIntPtr]::Zero)
    [TrayDualScreenTestNative]::keybd_event(0x1B, 0, 2, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 200

    # 清理上次测试可能残留的实例，否则单实例互斥体会让本次进程静默退出。
    Get-Process -Name 'TrayDualScreen' -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 300

    $script:process = Start-Process -FilePath $exePath -PassThru
    $script:trayWindow = Wait-TrayWindow -ProcessId $script:process.Id

    Write-TestResult ($script:trayWindow -ne [IntPtr]::Zero) 'tray window created'
    if ($script:trayWindow -eq [IntPtr]::Zero) {
        throw 'Tray window was not created.'
    }
    Write-TestResult (Test-TrayIconRegistered -TrayWindow $script:trayWindow) 'tray icon registered'

    Start-Process -FilePath $exePath | Out-Null
    $singleInstanceKept = $false
    $deadline = [DateTime]::UtcNow.AddSeconds(5)
    while ([DateTime]::UtcNow -lt $deadline) {
        $instances = @(Get-Process -Name 'TrayDualScreen' -ErrorAction SilentlyContinue)
        if ($instances.Count -eq 1) {
            $singleInstanceKept = $true
            break
        }
        Start-Sleep -Milliseconds 100
    }
    Start-Sleep -Milliseconds 500
    $finalInstances = @(Get-Process -Name 'TrayDualScreen' -ErrorAction SilentlyContinue)
    $stillAlive = $null -ne (Get-Process -Id $script:process.Id -ErrorAction SilentlyContinue)
    Write-TestResult `
        ($singleInstanceKept -and $finalInstances.Count -eq 1 -and $stillAlive) `
        'second launch exits and keeps a single tray icon'

    $script:testForm = New-Object System.Windows.Forms.Form
    $script:testForm.Text = 'TrayDualScreenTestWindow'
    $script:testForm.StartPosition = 'Manual'
    $script:testForm.Location = New-Object System.Drawing.Point(100, 100)
    $script:testForm.Size = New-Object System.Drawing.Size(600, 400)
    $script:testForm.Show() | Out-Null
    [System.Windows.Forms.Application]::DoEvents()
    Start-Sleep -Milliseconds 200
    [TrayDualScreenTestNative]::ForceForeground($script:testForm.Handle)
    Start-Sleep -Milliseconds 200

    $activeBeforeClick = [TrayDualScreenTestNative]::GetForegroundWindow()
    Write-TestResult ($activeBeforeClick -eq $script:testForm.Handle) 'test window is active before tray click'

    $monitorBeforeClick = [System.Windows.Forms.Screen]::FromHandle($script:testForm.Handle).DeviceName
    [TrayDualScreenTestNative]::SendMessage(
        $script:trayWindow,
        $trayCallbackMessage,
        $trayIconId,
        $wmLeftButtonUp) | Out-Null

    $moved = Wait-WindowMovedAndMaximized -Window $script:testForm.Handle -InitialMonitor $monitorBeforeClick
    $afterMonitor = [System.Windows.Forms.Screen]::FromHandle($script:testForm.Handle).DeviceName
    $zoomedState = [TrayDualScreenTestNative]::IsZoomed($script:testForm.Handle)
    Write-TestResult $moved "left click moves the active window to the other monitor and maximizes it (from=$monitorBeforeClick to=$afterMonitor zoomed=$zoomedState)"
    Write-TestResult `
        ([TrayDualScreenTestNative]::GetForegroundWindow() -eq $script:testForm.Handle) `
        'left click keeps the moved window active (focus restored)'

    $menuWindow = Open-TrayMenu
    Write-TestResult ($menuWindow -ne [IntPtr]::Zero) 'right click opens the tray context menu'
    if ($menuWindow -ne [IntPtr]::Zero) {
        $menuHandle = Get-MenuHandle -MenuWindow $menuWindow
        $moveText = Get-MenuItemText -MenuHandle $menuHandle -CommandId $menuMoveCommand
        $startupText = Get-MenuItemText -MenuHandle $menuHandle -CommandId $menuStartupCommand
        $exitText = Get-MenuItemText -MenuHandle $menuHandle -CommandId $menuExitCommand
        Write-TestResult `
            ($moveText -match '\u79FB\u52A8' -and $startupText -match '\u81EA\u542F\u52A8' -and $exitText -match '\u9000\u51FA') `
            "menu items present: $moveText / $startupText / $exitText"
        [TrayDualScreenTestNative]::PostMessage($menuWindow, $wmClose, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
        Start-Sleep -Milliseconds 200
    }

    $monitorBeforeMenuMove = [System.Windows.Forms.Screen]::FromHandle($script:testForm.Handle).DeviceName
    $menuMoveClicked = Invoke-TrayMenuItem -CommandId $menuMoveCommand
    $movedByMenu = Wait-WindowMovedAndMaximized -Window $script:testForm.Handle -InitialMonitor $monitorBeforeMenuMove
    Write-TestResult ($menuMoveClicked -and $movedByMenu) 'menu item moves the window back to the other monitor'
    Write-TestResult `
        ([TrayDualScreenTestNative]::GetForegroundWindow() -eq $script:testForm.Handle) `
        'menu move keeps the window active (focus restored)'

    $toggleOnSucceeded = Invoke-TrayMenuItem -CommandId $menuStartupCommand
    $expectedEnabled = $null -eq $script:originalStartupValue
    $startupValue = $null
    $deadline = [DateTime]::UtcNow.AddSeconds(5)
    while ([DateTime]::UtcNow -lt $deadline) {
        $startupValue = Get-StartupValue
        if (($expectedEnabled -and $null -ne $startupValue) -or (-not $expectedEnabled -and $null -eq $startupValue)) {
            break
        }
        Start-Sleep -Milliseconds 100
    }
    $expectedCommand = '"' + $exePath + '"'
    $startupStateMatches = if ($expectedEnabled) {
        $null -ne $startupValue -and $startupValue -ieq $expectedCommand
    } else {
        $null -eq $startupValue
    }
    Write-TestResult ($toggleOnSucceeded -and $startupStateMatches) 'startup menu toggles the Run registry value'

    $toggleBackSucceeded = Invoke-TrayMenuItem -CommandId $menuStartupCommand
    $restoredValue = $null
    $deadline = [DateTime]::UtcNow.AddSeconds(5)
    while ([DateTime]::UtcNow -lt $deadline) {
        $restoredValue = Get-StartupValue
        if (($null -eq $script:originalStartupValue -and $null -eq $restoredValue) -or
            ($null -ne $script:originalStartupValue -and $null -ne $restoredValue)) {
            break
        }
        Start-Sleep -Milliseconds 100
    }
    # 原值可能指向别的路径（例如 dist 里的发布副本），切回来只要求启用状态一致、命令指向当前 exe。
    $expectedRestoredValue = if ($null -eq $script:originalStartupValue) { $null } else { $expectedCommand }
    Write-TestResult `
        ($toggleBackSucceeded -and ($restoredValue -eq $expectedRestoredValue)) `
        'startup menu toggles back to the original state'

    # Win+C 是全局低层键盘钩子拦截的（系统热键已被占用），用真实按键注入验证。
    [void][TrayDualScreenTestNative]::SetForegroundWindow($script:testForm.Handle)
    Start-Sleep -Milliseconds 200
    $monitorBeforeHotkey = [System.Windows.Forms.Screen]::FromHandle($script:testForm.Handle).DeviceName
    [TrayDualScreenTestNative]::keybd_event(0x5B, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 80
    [TrayDualScreenTestNative]::keybd_event(0x43, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 80
    [TrayDualScreenTestNative]::keybd_event(0x43, 0, 2, [UIntPtr]::Zero)
    [TrayDualScreenTestNative]::keybd_event(0x5B, 0, 2, [UIntPtr]::Zero)
    $hotkeyMoved = Wait-WindowMovedAndMaximized `
        -Window $script:testForm.Handle -InitialMonitor $monitorBeforeHotkey
    # Win+C 会先弹出系统搜索面板，程序随后关闭它并抢回焦点，这里等焦点恢复完成。
    $hotkeyFocusRestored = $false
    $deadline = [DateTime]::UtcNow.AddSeconds(2)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ([TrayDualScreenTestNative]::GetForegroundWindow() -eq $script:testForm.Handle) {
            $hotkeyFocusRestored = $true
            break
        }
        Start-Sleep -Milliseconds 100
    }
    Write-TestResult ($hotkeyMoved -and $hotkeyFocusRestored) `
        'Win+C hotkey moves the window and keeps it active'

    $exitSucceeded = Invoke-TrayMenuItem -CommandId $menuExitCommand
    $processExited = $false
    $deadline = [DateTime]::UtcNow.AddSeconds(5)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ($null -eq (Get-Process -Id $script:process.Id -ErrorAction SilentlyContinue)) {
            $processExited = $true
            break
        }
        Start-Sleep -Milliseconds 100
    }
    Write-TestResult ($exitSucceeded -and $processExited) 'exit menu closes the program'
} finally {
    if ($null -ne $script:testForm) {
        $script:testForm.Close()
        $script:testForm.Dispose()
    }

    if ($null -ne $script:process -and
        $null -ne (Get-Process -Id $script:process.Id -ErrorAction SilentlyContinue)) {
        if ($script:trayWindow -ne [IntPtr]::Zero) {
            try {
                [TrayDualScreenTestNative]::PostMessage(
                    $script:trayWindow,
                    $wmClose,
                    [IntPtr]::Zero,
                    [IntPtr]::Zero) | Out-Null
            } catch {
            }
            Start-Sleep -Milliseconds 500
        }
        if ($null -ne (Get-Process -Id $script:process.Id -ErrorAction SilentlyContinue)) {
            Stop-Process -Id $script:process.Id -Force
        }
    }

    Set-StartupValue -Value $script:originalStartupValue
}

Write-Host ''
Write-Host "Passed: $script:passCount, Failed: $script:failCount"

if ($script:failCount -gt 0) {
    exit 1
}
exit 0
