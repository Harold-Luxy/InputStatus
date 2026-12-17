# InputStatus

Windows 微软拼音输入法状态提示小工具。原生 C++/Win32 源码，**不携带预编译 exe**；由 `run.cmd` 在本机按需编译并启动。

> 当前版本：**v0.2.0**（在已冻结的 v0.1.0 基础上继续开发）

## 效果图

鼠标光标为 I-beam（文本输入形态）时，悬浮窗会跟随光标并在其右侧显示当前输入状态（实际运行截图）：

| 中文模式 | 英文模式 | 大写锁定 |
|:---:|:---:|:---:|
| <img src="docs/images/effect-cn.png" width="210" alt="中文模式：中"> | <img src="docs/images/effect-en.png" width="190" alt="英文模式：a"> | <img src="docs/images/effect-caps.png" width="190" alt="大写锁定：A"> |
| `中` | `a` | `A` |

## 功能

- 单字符状态显示：`中`（中文模式）/ `a`（英文模式）/ `A`（大写锁定）。
- 状态来源：任务栏输入指示器 UIA 名称事件（事件驱动）；CapsLock 经 Raw Input + `GetKeyState` 读取。
- Shift 长按临时状态：按住超过阈值（默认 200 ms）时临时切换显示，松开立即恢复；不改变实际 IME / CapsLock 状态。
- 仅当鼠标光标为 IBeam（`IDC_IBEAM` 32513）时，在光标旁显示悬浮窗；其余时候隐藏。悬浮窗点击穿透、不抢焦点、不进任务栏/Alt+Tab。
- 托盘右键菜单可勾选开关“常驻悬浮窗”，并可重新加载配置或退出。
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
  - 编译产物（`InputStatus.exe`、`obj\`、`build-last.cmd`、`debug.log`）放在 `%LOCALAPPDATA%\InputStatus-v0.2.0\`，**不会在项目文件夹里生成 exe**；删除该缓存目录后下次运行会自动重新编译；
  - 启动由 cmd 的 `start` 完成。
- **双击 `run-debug.cmd`**：带 `INPUTSTATUS_DEBUG=1` 运行，日志位于 `%LOCALAPPDATA%\InputStatus-v0.2.0\debug.log`（脚本结束时会打印完整路径）。
- 依赖：Windows 10/11、系统自带的 Windows PowerShell 5.1、Visual Studio 2022 Build Tools（MSVC v143，x64）与 Windows SDK；不需要 .NET/WPF 运行时。
- 环境变量：`run.cmd` 自动设置 `INPUTSTATUS_CONFIG=<本文件夹>\config.json`；未设置时程序默认读取 exe 同目录的 `config.json`；`run-debug.cmd` 会设置 `INPUTSTATUS_DEBUG=1`。

## 交互

- 悬浮窗始终点击穿透、不抢焦点、不进任务栏/Alt+Tab；本程序不修改系统鼠标指针样式。
- **IBeam 旁跟踪悬浮窗**：程序周期读取 `GetCursorInfo`，仅当当前鼠标光标是 IBeam（`IDC_IBEAM` 32513）、输入状态可读（状态字符非空）、且 `overlayEnabled` 为 true 时显示；鼠标离开文本区域（光标不是 IBeam）或状态未知时隐藏。
- 定位锚点为 **IBeam 光标中心** 与 **悬浮窗中心**：`悬浮窗中心 = 光标屏幕坐标 + overlayOffsetX/Y × 显示器缩放`。其中光标屏幕坐标是 `GetCursorInfo().ptScreenPos`（IBeam 的热点即其中心），偏移单位为 DIP，正值分别向右、向下；最后按目标显示器工作区夹紧，保证窗口完整可见。
- **托盘图标右键菜单**：
  - `常驻悬浮窗`：勾选开关（对应 `overlayEnabled`），开启时按上面的 IBeam 规则显示，关闭时立即隐藏；
  - `重新加载配置`：重新读取 `config.json`；
  - `退出`。
- 托盘切换开关时立即生效并写回 `config.json`（保留未知键）。程序启动时不写配置。

## 配置 `config.json`

位于本文件夹；启动时读一次；托盘切换开关时写回。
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
| `overlayEnabled` | `true` | 是否在 IBeam 光标旁显示悬浮窗（托盘“常驻悬浮窗”） |
| `overlayOffsetX`, `overlayOffsetY` | `48`, `0` | 悬浮窗中心相对 IBeam 光标中心的 DIP 偏移；x 向右、y 向下为正，范围 -2000–2000 |

配置错误处理：布尔值只接受 `true`/`false`（兼容 `1`/`0`）；`overlayOffsetX/Y` 支持浮点数并夹紧到 -2000–2000。`config.json` 的颜色为 `#AARRGGBB`（注意与 SVG/Inkscape 的 `#RRGGBBAA` 不同）。

## 应用图标

- 图标源文件为 `src\icon.png`；`src\app.ico` 是由它生成的 16–256 多尺寸图标，`src\app.rc` 在构建时把该图标编入 exe。
- exe/窗口图标和托盘图标统一使用该图标；悬浮窗仍是工具窗，不显示任务栏按钮。

## 调试日志

`run-debug.cmd` 或设置 `INPUTSTATUS_DEBUG=1` 后运行，日志写入 `%LOCALAPPDATA%\InputStatus-v0.2.0\debug.log`（每次启动覆盖），记录完整性级别、配置路径与参数、UIA 状态变化、Shift/CapsLock 读数、悬浮窗 show/hide 及位置（只记录变化，不按鼠标移动刷屏）。

## 构建与缓存

- 正常无需手动构建：`run.cmd` 自动判断并编译。
- 强制重新编译：删除 `%LOCALAPPDATA%\InputStatus-v0.2.0\InputStatus.exe` 后再次双击 `run.cmd`。
- `build.ps1` 通过 `vswhere` 查找已安装的 VS（含 C++ 工具），回退查找 VS 2022 BuildTools/Community 默认路径，然后调用 `rc.exe` 编译图标资源、调用 `cl.exe`（`/O2 /MT`，静态 CRT）生成单个 exe；链接 `shcore.lib` 用于按显示器读取 DPI。

## 已知限制

- 中/英文状态来自任务栏输入指示器的 UIA 名称事件，进程需以 Medium 完整性运行（`run.cmd` 路径满足）；任务栏输入指示器需常显。
- 仅支持简体中文 Windows 的微软拼音指示器名称（`中文模式` / `英语模式`，兼容 `英文输入`）。
- **IBeam 识别**用 `GetCursorInfo().hCursor` 与 `LoadCursorW(NULL, IDC_IBEAM)` 比较；如果其他软件（例如光标替换工具）替换了系统 IBeam 光标，可能识别不到，悬浮窗将不显示。
- 仅当鼠标光标处于 IBeam 状态时显示悬浮窗；鼠标离开文本区域后隐藏。
- 首次运行需要编译；运行时首次 GDI+ 字体加载可能有约 0.4–0.8 秒首帧延迟。

## 许可证

[MIT](LICENSE)
