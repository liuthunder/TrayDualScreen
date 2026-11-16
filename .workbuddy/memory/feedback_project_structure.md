---
name: 小工具项目需含 dist/docs/test
description: 托盘类等 Windows 小工具项目的交付结构要求与托盘点击焦点问题的处理原则
type: feedback
---

Windows 托盘小工具项目交付时必须包含：`dist/`（发布 exe，由 CMake POST_BUILD 自动复制）、`docs/`（设计文档）、`test/`（PowerShell 自动化回归脚本）；不要只交付源码。托盘图标点击类工具必须验证「点击后原激活窗口保持激活」，不能因为点击托盘或弹右键菜单导致目标窗口失活。

**Why:** 用户 2026-11-16 明确指出当前项目缺少这些交付物，且曾遇到点击托盘后原激活窗口变得不激活、测试失败的问题。

**How to apply:** 新建/改造同类项目时按此结构组织；右键菜单弹菜单前锁定目标窗口快照，移动后用 AttachThreadInput + SetForegroundWindow/SetActiveWindow/SetFocus 恢复焦点；去重只针对托盘回调自身，不要用前台切换时间抑制点击。
