# InputStatus

Windows 中文输入法（微软拼音 / 微软商店版“中文输入法”）状态提示小工具。原生 C++/Win32 源码；由 `run.cmd` 在本机按需编译，exe 输出到项目根目录。

> 当前版本：见 [VERSION](VERSION)。版本号只维护在该文件中；项目目录、缓存/日志目录和单实例互斥体均不带版本号。

完整版本变更见 [CHANGELOG.md](CHANGELOG.md)。

## 效果图

鼠标光标为 I-beam（文本输入形态）时，悬浮窗会跟随光标并在其右侧显示当前输入状态（实际运行截图）：

| 中文模式 | 英文模式 | 大写锁定 |
|:---:|:---:|:---:|
| <img src="docs/images/effect-cn.png" width="210" alt="中文模式：中"> | <img src="docs/images/effect-en.png" width="190" alt="英文模式：a"> | <img src="docs/images/effect-caps.png" width="190" alt="大写锁定：A"> |
| `中` | `a` | `A` |

## 功能

- 单字符状态显示：`中`（中文模式）/ `a`（英文模式）/ `A`（大写锁定）。
- 状态来源：任务栏输入指示器 UIA Name（优先事件驱动；对不发送事件的商店版“中文输入法”，在 Shift / Ctrl+Space 切换按键、进入 IBeam 时即时回读；500 ms 定时兜底仅在光标为 IBeam 时运行，离开 IBeam 暂停、进入时立即恢复；支持微软拼音与微软商店版“中文输入法”）；CapsLock 经 Raw Input + `GetKeyState` 读取。
- Shift 长按临时状态：按住超过阈值（默认 200 ms）时临时切换显示，松开立即恢复；不改变实际 IME / CapsLock 状态。
- 仅当鼠标光标为 IBeam（`IDC_IBEAM` 32513）时，在光标旁显示悬浮窗；其余时候隐藏。悬浮窗点击穿透、不抢焦点、不进任务栏/Alt+Tab。
- 托盘右键菜单的“悬浮窗持续时间”子菜单可选择 `常驻` / `0.5秒` / `1秒` / `2秒` / `3秒`；“开机自动启动”可切换当前用户开机启动；“重新加载”和“退出”。
- 统一自定义应用图标（exe / 窗口类 / 托盘）。

## 显示规则

`shiftThresholdMs` 默认 200 ms；按住达到阈值且仍按住才算“长按”，释放立即恢复；未到阈值就松开不会触发长按。该规则是临时显示切换，不改变实际 IME 状态或 CapsLock。

| CapsLock | Shift | 显示 |
|---|---|---|
| 开 | 未按住 / 按住未满阈值 | `A` |
| 开 | 长按 ≥ 阈值 | `a` |
| 关 | 长按 ≥ 阈值 | `A` |
| 关 | 未长按，IME 中文 | `中` |
| 关 | 未长按，IME 英文 | `a` |
| 关 | 未长按，IME 未知 | 不显示状态字符 |

## 运行

必需文件：`run.cmd`、`run-debug.cmd`、`build.ps1`、`config.json`、`README.md`、`src\`。

- **双击 `run.cmd` 运行**：
  - 首次运行或 `src\` 源码/资源有改动时，`build.ps1` 会自动查找本机 VS 2022 Build Tools（C++ 生成工具）并编译；
  - 源码未变时直接使用缓存，不再重复编译；
- 最终 exe 输出到项目根目录 `InputStatus.exe`（与 `config.json` 同目录）；`obj\`、`build-last.cmd`、版本生成头文件放在 `%LOCALAPPDATA%\InputStatus\`；删除项目根目录的 exe 或缓存目录后下次运行会重新编译；
  - 启动由 cmd 的 `start` 完成。
- **双击 `run-debug.cmd`**：带 `INPUTSTATUS_DEBUG=1` 运行，日志位于项目根目录 `debug.log`（脚本结束时会打印完整路径）。
- 依赖：Windows 10/11、系统自带的 Windows PowerShell 5.1、Visual Studio 2022 Build Tools（MSVC v143，x64）与 Windows SDK；不需要 .NET/WPF 运行时。
- 环境变量：`run.cmd` 自动设置 `INPUTSTATUS_CONFIG=<本文件夹>\config.json`；未设置时程序默认读取 exe 同目录的 `config.json`；`run-debug.cmd` 会设置 `INPUTSTATUS_DEBUG=1`。
- 命令行参数：支持 `--config <path>`（或 `--config=<path>`）覆盖配置文件路径；开机自动启动使用该参数，使直接启动 exe 时仍读取项目配置。

## 交互

- 悬浮窗始终点击穿透、不抢焦点、不进任务栏/Alt+Tab；本程序不修改系统鼠标指针样式。
- **IBeam 旁跟踪悬浮窗**：程序周期读取 `GetCursorInfo`；只有当前鼠标光标是 IBeam（`IDC_IBEAM` 32513）且输入状态可读（状态字符非空）时才具备显示条件，鼠标离开文本区域（光标不是 IBeam）或状态未知时立即隐藏。
- **悬浮窗持续时间**（通过托盘右键菜单的子菜单选择）：
  - `常驻`：只要光标是 IBeam 且状态可读，就一直显示；
  - `0.5秒` / `1秒` / `2秒` / `3秒`：在输入状态改变或光标进入 IBeam 时开始显示并跟随光标，经过所选时间后自动隐藏；隐藏后若光标仍停留在同一个 IBeam 区域不会重复弹出，下一次状态改变或重新进入 IBeam 时再次显示。使用 Shift 长按临时切换状态时，到达阈值和松开时也会重新触发对应显示。
  - 选择结果持久化在当前用户设置 `HKCU\Software\InputStatus\OverlayDurationMs`（DWORD，毫秒，`0` = 常驻），默认 `常驻`；它不从 `config.json` 读取，也不会写入 `config.json`。
- 定位锚点为 **IBeam 光标中心** 与 **悬浮窗中心**：`悬浮窗中心 = 光标屏幕坐标 + overlayOffsetX/Y × 显示器缩放`。其中光标屏幕坐标是 `GetCursorInfo().ptScreenPos`（IBeam 的热点即其中心），偏移单位为 DIP，正值分别向右、向下；最后按目标显示器工作区夹紧，保证窗口完整可见。
- **托盘图标右键菜单**：
  - `悬浮窗持续时间`：子菜单包含 `常驻`、`0.5秒`、`1秒`、`2秒`、`3秒`，当前选项带勾选；
  - `重新加载`：重新读取 `config.json`，并重建悬浮窗、重新启动 IME UIA 监听与预测状态（软重启，托盘进程保持运行）；
  - `开机自动启动`：切换当前用户注册表 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` 下的 `InputStatus` 值；开启时指向当前运行的 `InputStatus.exe`，并带 `--config` 保留当前使用的配置文件，关闭时删除该值。菜单仅在 Run 值与当前 exe 及其配置命令一致时显示勾选；若 exe 或项目路径已变化，旧项会显示为未勾选，点击一次即覆盖为当前路径。直接启动不经过 `run.cmd`，因此请使用已经构建好的稳定 exe，移动或删除该 exe 后需要重新开关；
  - `退出`。
- 托盘菜单选项即时生效；悬浮窗持续时间保存到当前用户设置，不写入 `config.json`。配置文件只读，运行中的修改点“重新加载”生效。
- **Shift 切换跟手性**：微软商店版“中文输入法”在单独释放 Shift（无其他键或鼠标键介入，无论短按还是长按）时切换中/英，但任务栏 UIA 名称比实际切换晚约 70–90 ms。光标在 IBeam 时，对干净的 Shift 释放做乐观显示预测（立即显示反向的 `中`/`a`），随后以 UIA 实际模式确认；300 ms 未确认或确认不一致则回滚真实值，连续两次预测失败自动停用预测。实测 `Shift+字母` 等组合键不会切换模式，因此这类 Shift 不参与预测，也不会产生预测延迟或闪现。

## 配置 `config.json`

位于本文件夹；启动时读一次；修改后点托盘“重新加载”生效（程序不写回此文件）。
单位：`width/height/paddingX/paddingY/cornerRadius/fontSize/overlayOffsetX/overlayOffsetY` 为 DIP（96 DPI 下的像素）。

| 键 | 默认值 | 说明 |
|---|---|---|
| `width`, `height` | `0`, `0` | 0 = 自动：字形实测尺寸 + `paddingX/Y`；>0 时固定盒子尺寸（DIP），文字居中 |
| `paddingX`, `paddingY` | `12`, `6` | 自动尺寸时，背景框边缘到提示词布局边缘的间距（DIP） |
| `shiftThresholdMs` | `200` | Shift 按住达到该毫秒数才视为长按并切换 A/a；`0` = 按下立即生效；范围 0–5000 |
| `cornerRadius` | `8` | 背景圆角（DIP） |
| `fontSize` | `16` | 提示词字号（DIP） |
| `fontFace` | `"Microsoft YaHei UI"` | 字体族名；缺失时回退 Microsoft YaHei UI / Segoe UI |
| `backgroundColor` | `"#50000000"` | `#AARRGGBB`；**AA 即透明度**（支持 `#RRGGBB`，此时不透明） |
| `chineseColor` | `"#FFFFFF00"` | `中` 的颜色 |
| `englishColor` | `"#FF55FEFF"` | `a` 的颜色 |
| `upperCaseColor` | `"#FF21FF09"` | `A` 的颜色 |
| `overlayOffsetX`, `overlayOffsetY` | `48`, `0` | 悬浮窗中心相对 IBeam 光标中心的 DIP 偏移；x 向右、y 向下为正，范围 -2000–2000 |

配置错误处理：`overlayOffsetX/Y` 支持浮点数并夹紧到 -2000–2000。`config.json` 的颜色为 `#AARRGGBB`（注意与 SVG/Inkscape 的 `#RRGGBBAA` 不同）。

## 应用图标

- 图标源文件为 `src\icon.png`；`src\app.ico` 是由它生成的 16–256 多尺寸图标，`src\app.rc` 在构建时把该图标编入 exe。
- exe/窗口图标和托盘图标统一使用该图标；悬浮窗仍是工具窗，不显示任务栏按钮。

## 调试日志

`run-debug.cmd` 或设置 `INPUTSTATUS_DEBUG=1` 后运行，日志写入 exe 同目录的 `debug.log`（通过 run-debug 启动时为项目根目录 `debug.log`，每次启动覆盖），记录完整性级别、配置路径与参数、UIA 候选/选中指示器、UIA 轮询启停（`UIA: polling active=...`）、UIA 状态变化（含 `UIA: refresh/poll/fastpoll name=...`）、Shift 预测日志（`IME predict ...`）、Shift/CapsLock 读数、悬浮窗 show/hide 及位置（只记录变化，不按鼠标移动刷屏）。

## 构建与缓存

- 正常无需手动构建：`run.cmd` 自动判断并编译。
- 强制重新编译：删除项目根目录的 `InputStatus.exe` 后再次双击 `run.cmd`；也可删除 `%LOCALAPPDATA%\InputStatus\` 重建编译中间文件。
- `VERSION` 是唯一的版本号来源：`build.ps1` 构建时读取它并生成本地头文件，再把版本号编入 exe；修改 `VERSION` 会触发重新编译。升级版本只需修改该文件，不必重命名项目目录、缓存目录或互斥体。
- `build.ps1` 通过 `vswhere` 查找已安装的 VS（含 C++ 工具），回退查找 VS 2022 BuildTools/Community 默认路径，然后调用 `rc.exe` 编译图标资源、调用 `cl.exe`（`/O2 /MT`，静态 CRT）生成单个 exe；`-ExeDir` 指定 exe 输出目录（默认与 `-OutDir` 相同；`run.cmd` 传项目根目录）；链接 `shcore.lib` 用于按显示器读取 DPI。

## 测试

`tests\` 下是纯逻辑测试，不参与 exe 构建，也不影响程序运行：

- `tests\test_ime_match.cpp`：`ParseImeName` 名称解析、任务栏指示器三级候选优先级与回退；
- `tests\test_shift_predict.cpp`：Shift 预测状态机（干净 Shift、组合键跳过、确认、拒绝、超时、连续失败停用）。

在项目目录下运行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\tests\run-tests.ps1
```

脚本使用同样的 VS Build Tools 将测试编译到 `%TEMP%\InputStatus-tests\`，全部通过后清理临时产物。

## 已知限制

- 中/英文状态来自任务栏输入指示器的 UIA 名称事件，进程需以 Medium 完整性运行（`run.cmd` 路径满足）；任务栏输入指示器需常显。
- 支持简体中文 Windows 的微软拼音指示器名称（`中文模式` / `英语模式`，兼容 `英文输入`）以及微软商店版“中文输入法”（BingKeyboard 1.0.0.20590 实测：`中文模式` / `英文模式`）。同时存在多个任务栏输入指示按钮时，优先选择能解析出模式的按钮；其他未按上述名称暴露模式的输入法不支持。
- 微软商店版“中文输入法”实测不发送 UIA `NameProperty` 变更事件，因此绑定后仅在光标为 IBeam 时每 500 ms 回读一次该元素的 `CurrentName`；光标离开 IBeam 时暂停 500 ms 回读并取消进行中的快查，进入 IBeam 时立即恢复轮询并先读取一次。Shift / Ctrl+Space 切换按键释放时在 IBeam 状态下即时回读；若任务栏名称尚未更新，会在 300 ms 内以 15 ms 间隔快查。仅在解析出的模式与原状态不同时更新状态（常驻调试日志只记录变化，不逐次刷屏）。
- **IBeam 识别**用 `GetCursorInfo().hCursor` 与 `LoadCursorW(NULL, IDC_IBEAM)` 比较；如果其他软件（例如光标替换工具）替换了系统 IBeam 光标，可能识别不到，悬浮窗将不显示。
- 仅当鼠标光标处于 IBeam 状态时显示悬浮窗；鼠标离开文本区域后隐藏。
- 首次运行需要编译；运行时首次 GDI+ 字体加载可能有约 0.4–0.8 秒首帧延迟。

## 许可证

[MIT](LICENSE)
