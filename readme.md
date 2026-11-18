# TrayDualScreen

TrayDualScreen 是一个 Windows 双屏托盘工具。程序启动后在系统托盘显示一个绿色双屏图标（透明底，与任务栏背景自然融合）：

- 左键单击图标（或右键菜单中的“移动到另一显示器”）：把当前激活窗口移动到另一台显示器并最大化，同时把焦点还给这个窗口。
- 按 `Win+C`：与左键单击等效，不用去够托盘图标。
- 右键单击图标：弹出菜单，可选择“移动到另一显示器”、切换“开机自启动”或退出程序。

## 适用场景

- 双显示器办公时快速把窗口扔到另一块屏幕上
- 替代 Win+Shift+方向键 的鼠标操作方式

## 使用方法

1. 运行 `dist\TrayDualScreen.exe`（或 `build\Release\TrayDualScreen.exe`）。
2. 程序驻留系统托盘，不显示主窗口。
3. 激活任意窗口，左键点击托盘图标或按 `Win+C`，窗口即移动到另一台显示器并最大化，且保持激活。
4. 只有一台显示器时，窗口退化为在当前显示器最大化。
5. `Win+C` 由键盘钩子拦截实现（该组合已被系统 Copilot/搜索占用，无法用普通热键注册）；按下时系统搜索面板可能短暂闪现，程序会自动关闭并把焦点还给目标窗口。
6. 退出请使用托盘右键菜单中的“退出”。

## 目录结构

```text
src/main.cpp                   全部 Win32 源码
test/automation_regression.ps1 自动化回归脚本
docs/设计文档.md                设计与实现说明
dist/TrayDualScreen.exe        发布用 exe（构建后自动复制）
build/                         本地构建产物（不入库）
```

## 构建

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release
```

构建完成后 `dist\TrayDualScreen.exe` 会自动更新。（若使用 VS2022，把生成器换成 `"Visual Studio 17 2022"`。）

## 回归测试

```powershell
powershell -ExecutionPolicy Bypass -File .\test\automation_regression.ps1
```

脚本会自动启动程序，验证托盘图标、单实例、左键移动/最大化/焦点恢复、右键菜单、开机自启动切换和退出，结束后恢复注册表并清理测试窗口。

更多实现说明见 [docs/设计文档.md](docs/设计文档.md)。
