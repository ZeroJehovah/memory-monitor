# 开发说明

## 当前实现

预览版已经实现原生 Windows 窗口、Windows API 采样、WSL 文件快照、脚本租约及构建/测试入口。当前采用 C17 + Win32 + GDI，Windows EXE 加一套 Bash 采集与启动脚本，不安装后台服务或启动项。版本唯一来源为 `VERSION`。

目标平台为 Windows x64 和 WSL 2；已经在 Windows 11 x64 运行。轻量预算仍需完整测量验收，真实休眠、显示器热拔插与 WSL 自然空闲退出影响尚未验证，不能把模拟消息测试当作这些实机场景通过。

界面使用原生 Win32/GDI，可拖动和退出。每行以一位小数显示已用 GiB、物理内存总量 GiB 和占用百分比；已用、总量、百分比分别成列，每列在两行间共享右边界。按当前字体的数字宽度为整数至少预留两位，小数点位置固定。某列的数值增长或恢复时，只调整该列。每行以当前字体的数字墨迹确定上下边缘。图标占用相同高度，斜杠、G 和百分号按这个高度绘制。切换主题、字号或 DPI 时重新测量。斜杠两侧不加空格，短数值仍在列内右对齐。Windows 冒烟测试通过窗口截图扫描验证亮色、暗色和错误状态。左右边距、图标到已用列、总量单位到百分比列使用同一 DPI 缩放间距。采样不可用时沿用最近列宽，按三列右边缘绘制短横线。右键菜单切换亮色/暗色与小/标准/大三档尺寸，选择保存在 `data/window.ini`，滚轮也可调尺寸。拖动使用鼠标捕获和屏幕坐标，以一次窗口定位更新每个鼠标移动；拖动期间暂存数据刷新，释放后合并更新，避免拖动被采集和重绘打断。只在显示内容变化时请求刷新，不使用持续渲染循环或高精度忙轮询。Windows 与 WSL 采集任务分别调度，不能让 WSL 阻塞窗口移动。

数据区第一行用 Windows 徽标、第二行用 Ubuntu 徽标标识 Windows 与 WSL/Linux；数值或三个短横线位于图标右侧。图标来源、许可与重生成方法见 `assets/icons/README.md`。构建时将亮色、暗色和高占用红色的多尺寸 ICO 编译进 EXE，运行时按当前 DPI/主题加载并由 Win32 绘制，不读取外部图片文件。

## 模块边界

- Windows 采集器：取得一次完整系统内存快照。
- WSL 采集脚本：从当前已运行的 WSL 读取 `/proc/meminfo`，向 Windows 本地目录发布快照，按会话租约退出。
- Windows 文件读取器：单独后台线程每秒读取、校验并维护新鲜度；WSL 异常时最多每 30 秒执行只读列表查询，超时两秒，并通过 WSL API 查询版本。
- 指标模型：验证原始值，计算已用量与百分比，记录采样时间、年龄和状态。
- Windows 窗口：接收快照、显示数据、处理交互和位置恢复，不执行阻塞 I/O。

对应源码为 `core/metrics.c`、`windows/main.c`、`wsl/collector.sh` 与 `wsl/collector-lib.sh`。显示真实采样；合成数据只用于 `tests/`。

## 主任务栏显示

可选 Windhawk 模组使用 Windows 11 主任务栏原有的 Grid 或 StackPanel，在通知区最前面加入 150 个逻辑像素宽的双行元素。在 Grid 中单设自动宽度列，退出后元素折叠，该列宽度归零。任务栏与桌面共用同一组格式化前的行数据。源码模板在 `taskbar/memory-monitor.wh.cpp.in`，构建时从 VERSION、共享消息定义和已授权的 Ubuntu SVG 生成独立的 `.wh.cpp`。任务栏宿主部分改自 GPL-3.0 项目 [Taskbar Disk Space Label](https://github.com/ramensoftware/windhawk-mods/blob/494cecad37227b5dc5cf0e112ee8bd91c350281b/mods/taskbar-disk-space-label.wh.cpp)，模组许可证见 [COPYING](taskbar/COPYING)，图标许可见 [LICENSE](assets/icons/LICENSE)。

面板视图在 `taskbar/panel.hpp.in`。构建时生成的 `build/taskbar-panel.hpp` 可以在持有 Windows XAML 容器的程序中使用，只需要 Windows SDK 的 C++/WinRT 头文件。宿主在自己的界面线程创建 `memory_monitor::TaskbarPanel`，挂载其 `element()`，用 `update` 提供两行读数及高占用标记，通过回调接收菜单操作。构建脚本将同一个视图放入现有 Windhawk 模组。当前发行版的主任务栏占位仍由该模组提供。

在仓库根执行 `python scripts/package-taskbar.py` 生成视图头文件。在带 Windows 10/11 SDK 的 x64 Visual Studio 开发命令行可构建独立视图测试。测试用本进程的 XAML 窗口加载合成读数，检查两行数据、告警颜色、无效状态和释放。

```cmd
cl /nologo /utf-8 /EHsc /std:c++20 /DUNICODE /D_UNICODE /Ibuild tests\taskbar-panel.cpp /Fobuild\taskbar-panel.obj /Febuild\taskbar-panel.exe /link windowsapp.lib ole32.lib oleaut32.lib user32.lib /MANIFEST:EMBED /MANIFESTINPUT:tests\taskbar-panel.manifest
build\taskbar-panel.exe
```

勾选任务栏模式的查看器通过仅消息窗口 `MemoryMonitor.TaskbarFeed.3` 的标题一次发布两行文本，每行首字符是查看器根据有效样本判定的颜色标记（`=` 正常，`!` 高占用），模组取出标记后绘制，通过窗口属性发布单调时钟。模组每秒读取一次，3 秒无更新则折叠。面板完成布局后才向查看器确认当前心跳。确认中断约 4 秒后查看器重新显示悬浮窗。公开数据仅有带颜色标记的两行文本和心跳，模组不读取磁盘快照、不另做采集。任务栏面板用 XAML MenuFlyout 管理菜单焦点和关闭。查看器只接收用户选定的切换、说明或退出命令。

任务栏两行使用同一等宽字体、图标尺寸和字符间距。查看器根据两行所需的最大位数确定已用量、总量、百分比的列宽，分别靠右放置保留一位小数的数值，使三列小数点上下对齐。斜杠和 G 不额外加空格，G 与百分比列间留一个空格。图标与首列之间、百分号右侧的边距均取当前字体一个数字的实际宽度。图标保持正方形。按当前 DPI 将字体的大写高度对齐到整像素，斜杠、百分号和图标共用这段高度。按两行较宽的读数选择能放入面板的字号。供辅助功能读取的行名称保留完整文字及符号。

## 指标契约

```text
Windows total     = MEMORYSTATUSEX.ullTotalPhys
Windows available = MEMORYSTATUSEX.ullAvailPhys

WSL total         = /proc/meminfo MemTotal     × 1024
WSL available     = /proc/meminfo MemAvailable × 1024

used              = total - available
percent           = 100.0 × used / total
```

查看器启动时分别读取 `window.ini` 的 `[thresholds]` 下的 `windows_percent` 和 `wsl_percent`，范围为 1–100，默认均为 90。只对有效样本比较原始容量，达到阈值（含等于）时整行文字与图标使用红色。即使格式化后的读数相同，颜色变化也须刷新。低于阈值或样本失效时恢复主题色。

同一行来自同一次采样。后台分别采样，每个 UI 定时周期取得两边的最新状态，两行一次绘入可复用位图并拷贝到窗口。容量以无符号 64 位字节存储，要求 `total > 0` 且 `available <= total`，先校验后计算。界面将 GiB（1024³ bytes）标记为 `G`，已用、总量和百分比均格式化为一位小数。

`MemAvailable` 缺失时返回明确错误，不退回 `MemFree`。必需字段重复、单位异常、数值溢出或输出不完整都应拒绝，不静默裁剪异常数据。字段解析兼容空白变化和无关行。

多个 WSL 2 发行版可能共享同一内核统计，不能按发行版相加。Windows 总占用已经包括其承载的 WSL 内存；Windows 页面文件、WSL swap 和硬件预留均不加入此处的物理内存百分比分母。

合成验证样本：总量 32 GiB、可用 8 GiB，应得到已用 24 GiB 和 75.0%；总量 8 GiB、可用 6 GiB，应得到已用 2 GiB 和 25.0%。

## 调度和状态

Windows 采样、WSL 脚本发布、Windows 文件读取和窗口统一刷新周期均为 1 秒，两边有效期均为 3 秒。正常采集不反复启动 WSL 查询进程；只在启动及异常阶段最多每 30 秒执行 `wsl.exe --list [--running] --quiet`，单次查询两秒超时、输出上限 16 KiB。不依赖本地语言的状态表格，兼容 UTF-16LE/UTF-8 名称列表，版本使用 `WslGetDistributionConfiguration`。

每个采集器最多一个进行中任务；后台读取有超时、取消和输出大小上限。退出时关闭所有本工具拥有的进程、线程和管道，不关闭用户 WSL 实例。采集不能自动启动已停止的发行版，实际方案必须验证枚举与读取之间的竞态以及对 WSL 空闲退出的影响。

Windows 只读取本地盘符目录，不访问 WSL UNC 路径，也不执行发行版内命令，因此文件采样不经过启动发行版的路径。启动脚本必须从已运行的 WSL 执行，使用当前发行版环境变量选择入口；系统自动启动和跨发行版切换不在预览版范围。单靠文件无更新不能推断 WSL 已停止，无法确认运行状态时，日志保留直接观察到的文件或新鲜度问题。

数据状态至少区分等待、正常、未安装、未运行、不支持、失败和过期。两边无有效样本时均显示 `- / - -`，去掉单位和旧数值。日志时间用墙钟，过期判断用单调时钟；休眠恢复后使旧值失效并重新采样。

## 文件与生命周期协议

`wsl.snapshot` 是至多 2048 字节的文本，所有字段各出现一次，行以 LF 或 CRLF 结束：

```text
format=1
session=synthetic-session
sequence=1
sampled_at=100
total_bytes=8589934592
available_bytes=6442450944
wsl_version=2
```

`session` 在每次脚本启动时生成，`sequence` 从 1 递增，`sampled_at` 为 Unix 秒；时间用于诊断，不拿跨系统墙钟差计算新鲜度。未知版本、未知字段、重复字段、NUL、缺少末尾换行和非法容量全部拒绝。同一会话序号倒退或同序号内容变化也拒绝。初读文件或会话变更只记录基线，必须观察到随后递增的序号才能显示实时数值，避免把残留文件当成新样本。

脚本无法取得有效内存指标时原子发布一行 `error=meminfo`（以 LF 结尾），并将校验原因写入 `collector.log`。读取端在下一次刷新显示占位。文件、序号、采样时效和 Windows API 的异常和恢复按变化写入 `viewer.log`。日志写盘在独立线程进行。

写端在目标同一目录写临时文件后重命名，读端每次重新打开、读完关闭，允许读/写/删除共享。使用 `flock` 保证同一数据目录只有一个 Linux 写入者；Windows 按规范化目录创建命名互斥体。进程正常退出关闭所有拥有的线程、管道、句柄和 Job Object，不能终止整个 WSL。

Windows 每 5 秒原子更新 `viewer.lease`，包含本次窗口标识与递增计数；启动脚本等待对应新租约再运行采集器。`setsid --fork` 让脚本独立于启动终端，窗口关闭删除租约后脚本在下一轮退出；租约不再变化 20 秒、窗口标识变化或文件不可读也退出。脚本保存自身 PID 供诊断，并在正常退出时删除。进程异常退出遗留的锁文件不等于锁仍被占用。

真正休眠恢复时脚本可能因租约过期退出；预览版显示占位并记录等待或过期原因，用户从已运行的 WSL 重新启动采集。该行为和自然空闲退出影响必须单独记录，不承诺自动恢复或无保活。

## 资源预算与构建方向

首轮原型目标为 EXE 不超过 1 MiB，稳定阶段主进程私有提交内存不超过 10 MiB、工作集不超过 20 MiB，工具及其采集子进程的平均 CPU 占整机总算力不超过 0.1%。这些是待校准的工程目标，没有实测通过记录；工作集包含共享页，不能作为独占物理内存使用量。

测量启动阶段及预热后至少 30 分钟的运行情况，分别记录主进程和采集子进程的平均值、峰值、CPU 时间、调用次数及句柄变化。对比监控关闭、仅 Windows 采集、完整采集三种情况，单独报告 WSL 查询延迟与对空闲退出的影响。外部 WSL 进程无法准确计量时应标明缺口，不能据主进程推断整体达标。

构建使用固定 `llvm-mingw 20261117` UCRT x64 工具链，下载 SHA-256 校验值由 `scripts/toolchain.sh` 记录，缓存位于仓库外；`scripts/build.sh` 生成版本资源、编译并记录 PE 导入表及产物哈希。依赖为系统 Win32 DLL 与 UCRT，没有额外 UI/语言运行时。工具链仅供构建，不分发进应用目录。

## 测试与交付

`scripts/test.sh` 使用合成输入覆盖正常值、零可用、可用等于总量、零总量、缺失字段、重复字段、错误单位、空白差异、整数溢出和新鲜度推进；C 测试开启 AddressSanitizer / UndefinedBehaviorSanitizer。`tests/collector-lifecycle.py` 需在已运行的 WSL 执行，检查真实采集、锁和租约退出；输入不会写入公共仓库。

进程集成验证覆盖 WSL 未安装、未运行、WSL 1、不支持的输出、超时、停止竞态及退出取消。Windows 实机验证覆盖交互、DPI、多屏、休眠恢复及长时间运行的 CPU、工作集和句柄数。

构建入口应固定或记录工具链版本，允许缓存到仓库外，输出放 `build/` 或 `dist/`。不提交工具链、构建产物、真实配置、日志或用户采样。首次可运行版本再设置唯一版本来源并补充 README 中的真实命令。

预览版使用便携目录：`data/window.ini` 保存窗口位置和选定发行版，其他文件为短期运行状态。不假定具体盘符、用户名或部署路径；说明中使用通用示例。自动测试仅清理自身临时目录和进程，不启停用户 WSL 或修改系统配置。
