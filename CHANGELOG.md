# Changelog

本文件记录 InputStatus 的主要变更。日期为对应版本提交到仓库的日期。

## [0.3.1] - 2026-12-31

### 变更

- 托盘菜单“重新加载配置”改名为“重新加载”；点击后重新读取 `config.json`，并销毁重建悬浮窗、重启 IME UIA 监听与预测状态（软重启，托盘进程不退出）。

## [0.3.0] - 2026-12-29

### 新增

- 托盘右键菜单新增“开机自动启动”项：开启时写入 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run\InputStatus`，关闭时删除；菜单按当前注册表状态显示勾选。
- 开机自动启动直接指向当前运行的 `InputStatus.exe`（无版本号稳定路径），并携带 `--config` 参数以保留用户配置文件；程序支持 `--config <path>` 覆盖配置路径。

### 变更

- 版本号统一以根目录 `VERSION` 为唯一来源；`build.ps1` 在构建时读取它并生成本地头文件，`main.cpp` 不再硬编码版本号。修改 `VERSION` 会触发重新编译。
- 项目目录改为无版本路径 `InputStatus`；编译/日志目录改为 `%LOCALAPPDATA%\InputStatus\`；单实例互斥体改为 `Local\InputStatus_SingleInstance`。升级版本只需修改 `VERSION`。

### 优化

- 开机自动启动菜单会校验 Run 值是否与当前 exe 及配置命令一致；旧路径或损坏项不再误显示为已启用。
- 删除未使用的 `SaveConfig` 及 JSON 写回辅助代码（配置始终只读），并修正 UTF-8 解码失败判断。
- UIA 工作线程 ID 改为原子访问，消除主线程、回调线程与工作线程之间的非同步读写。
- 缓存 IBeam 光标句柄与按显示器 DPI，并在显示/DPI/系统设置变化时失效缓存。
- Shift 按住期间注册鼠标 Raw Input，捕获短于 30 ms 的鼠标点击；原 30 ms 轮询保留为查询失败时的兜底。
- 托盘图标添加失败时记录真实失败原因并允许后续重试；移除未持有 mutex 的 `ReleaseMutex` 调用。

### 构建

- `run.cmd` 统一把最终 `InputStatus.exe` 编译到项目根目录（与 `config.json` 同目录）；`obj\`、版本生成头文件与 `build-last.cmd` 仍放在 `%LOCALAPPDATA%\InputStatus\`。
- `build.ps1` 新增可选参数 `-ExeDir` 指定 exe 输出目录，默认仍为 `-OutDir`。
- `run-debug.cmd` 的日志路径改为项目根目录 `debug.log`。

## [0.2.27] - 2026-12-22

### 内部与测试

- 将 Shift 乐观预测的判定与状态转换提取为纯状态机 `src\shift_predict.h`；`main.cpp` 仅保留 Win32 按键、定时器与日志适配。运行行为与 v0.2.25 一致。
- 将任务栏输入指示器的三级优先级策略抽为纯函数 `ImeIndicatorTier` / `SelectImeIndicatorIndex`，`FindIndicator` 与测试共用同一策略。
- 新增 `tests\` 轻量测试与 `tests\run-tests.ps1`，覆盖 IME 名称解析、指示器候选优先级，以及 Shift 预测的干净触发、组合键跳过、确认、拒绝、超时和连续失败停用。
- 版本号、单实例互斥体、缓存/日志目录和项目目录同步到 `v0.2.27`。

## [0.2.25] - 2026-12-22

### 优化

- UIA 500 ms 兜底回读现在**仅在光标为 IBeam 时运行**：
  - 光标离开 IBeam 时暂停 500 ms 轮询，并取消仍在进行的 15 ms 快查；
  - 光标进入 IBeam 时立即回读一次当前输入模式，并恢复 500 ms 轮询。
- 30 ms 的光标 IBeam 跟踪、Shift / Ctrl+Space 即时回读，以及干净 Shift 乐观预测规则保持不变。

### 内部

- 新增 `SetImePollingActive()` 原子状态，并在调试日志中记录 `UIA: polling active=1/0`。
- 版本号、单实例互斥体、缓存/日志目录和项目目录同步到 `v0.2.25`。

## [0.2.2] - 2026-12-21

### 新增

- 支持微软商店版“中文输入法”（BingKeyboard 1.0.0.20590）：识别任务栏输入指示的 `中文模式` / `英文模式`。
- 任务栏指示器改为三级选择：优先名称包含 `任务栏输入指示` 且可解析中/英模式的 `SystemTray.NormalButton`，避免误绑静态系统语言按钮。

### 修复与优化

- 新版输入法不发送 UIA `NameProperty` 变化事件：增加 500 ms `CurrentName` 回读兜底；光标进入 IBeam 或 Shift / Ctrl+Space 切换键释放时立即回读，并在 300 ms 内以 15 ms 间隔快查。
- Shift 切换响应优化：对干净的 Shift 释放（无其他键或鼠标介入）做乐观预测并立即显示 `中/a`；由 UIA 在 300 ms 内确认或回滚，连续两次预测失败自动停用预测。`Shift+字母` 等组合键不参与预测。

## [0.2.1] - 2026-12-17

### 新增

- 托盘右键菜单新增“悬浮窗持续时间”子菜单：`常驻`、`0.5秒`、`1秒`、`2秒`、`3秒`，当前选项带勾选。
- 持续时间选择保存在当前用户设置 `HKCU\Software\InputStatus\OverlayDurationMs`，不写入 `config.json`。

### 变更

- 删除 `config.json` 的 `overlayEnabled` 参数；悬浮窗持续时间只能通过托盘右键菜单更改。
- 非“常驻”模式下，在输入状态变化或重新进入 IBeam 时显示并自动隐藏。

## [0.2.0] - 2026-12-17

### 新增

- 原生 C++/Win32 的 v0.2 系列基线；单字符显示 `中` / `a` / `A`，沿用 Shift 长按临时覆盖规则（`shiftThresholdMs` 默认 200 ms）。
- IBeam 跟踪悬浮窗：仅当鼠标光标为 IBeam 时显示，以 IBeam 中心与悬浮窗中心为锚点，支持 `overlayOffsetX/Y`（DIP）。
- 自定义应用图标、`run.cmd` 按需构建与排错日志。

### 变更

- 固定位置常驻悬浮窗与拖动交互改为仅 IBeam 时显示的跟踪悬浮窗。

## [0.1.0]

- 初始版本：基于任务栏输入指示 UIA 名称的固定位置输入状态悬浮窗。
