# TrayDualScreen

TrayDualScreen 是一个 Windows 双屏托盘工具。程序启动后在系统托盘显示一个双屏图标，左键点击托盘图标即可把当前激活窗口移动到另一台显示器并最大化。

## 功能

- 左键点击托盘图标：当前激活窗口移动到另一台显示器，并在目标显示器上最大化。
- 只有一台显示器时不做任何操作。
- 右键点击托盘图标打开菜单，可选择退出。
- 托盘图标被 explorer 重启（TaskbarCreated）后自动重建。

## 适用场景

- 双显示器办公时快速把窗口扔到另一块屏幕上
- 替代 Win+Shift+方向键 的鼠标操作方式

## 使用方法

1. 启动 TrayDualScreen，程序最小化到系统托盘，不显示主窗口。
2. 让目标窗口处于激活状态。
3. 左键点击托盘图标，窗口即被移动到另一台显示器并最大化。
4. 退出请使用托盘右键菜单中的退出项。

## 编译

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release
.\build\Release\TrayDualScreen.exe
```

（若使用 VS2022，把生成器换成 `"Visual Studio 17 2022"`。）

## 设计说明

- 参考同目录下 `托盘键盘` 项目的结构：Win32 + 单文件 `src/main.cpp`，无第三方依赖。
- 移动逻辑：先 `MonitorFromWindow` 取激活窗口所在显示器，`EnumDisplayMonitors` 找另一台显示器；若窗口处于最大化/最小化则先还原，`SetWindowPos` 移到目标显示器工作区后 `SW_MAXIMIZE`，保证最大化发生在目标显示器。
- 通过 `EVENT_SYSTEM_FOREGROUND` 钩子跟踪真实前台窗口，避免点击托盘图标瞬间前台窗口变成自身。
