# 开发说明

## 当前实现

预览版已经实现原生 Windows 悬浮窗、注入式主任务栏面板、Windows API 采样、WSL 文件快照、脚本租约及构建/测试入口。主程序采用 C17 + Win32 + GDI；任务栏显示使用项目自己的 C++/WinRT `MemoryMonitorTaskbar.dll`，由主程序注入 Explorer。运行时不依赖 Windhawk、后台服务、启动项或常驻 helper。版本唯一来源为 `VERSION`。

目标平台为 Windows x64 和 WSL 2；已经在 Windows 11 x64 运行。轻量预算仍需完整测量验收，真实休眠、显示器热拔插与 WSL 自然空闲退出影响尚未验证，不能把模拟消息测试当作这些实机场景通过。

界面使用原生 Win32/GDI，可拖动和退出。每行以一位小数显示已用 GiB、物理内存总量 GiB 和占用百分比；已用、总量、百分比分别成列，每列在两行间共享右边界。按当前字体的数字宽度为整数至少预留两位，小数点位置固定。某列的数值增长或恢复时，只调整该列。悬浮窗和任务栏都使用 Segoe UI、Tabler 线框 Windows 徽标及 `>_` WSL 图标；悬浮窗的小尺寸档从与任务栏相同的 13px 字号开始，使用相同的读数列宽和间距，图标为数字墨迹高度的 `11/9`（96 DPI、13px 字号下为 11px），并与读数垂直居中；读数过宽时按任务栏的 135-DIP 宽度上限缩小字号，标准与大尺寸按相同比例放大。图标随主题和状态着色，符号使用原生字形。悬浮窗先用 4 倍尺寸栅格化路径，再以 HALFTONE 缩小，不增加动画或外部图像依赖。启动、显示器工作区变化及切回悬浮窗时，将保存位置钳回最近屏幕的工作区并持久化。上下左右留白以及图标到已用列的间距均为一个数字宽，G 与百分比之间为一个普通空格。采样不可用时沿用最近列宽，按三列右边缘绘制短横线。右键菜单切换亮色/暗色与小/标准/大三档尺寸，选择保存在 `data/window.ini`，滚轮也可调尺寸；“关于”打开项目 GitHub 源码页。任务栏显示模式切换由首轮布局完成时的 feed ACK 消息直接触发主窗口显示状态更新，不等待主窗口的一秒刷新定时器；切回悬浮窗后，面板和 DLL 由任务栏宿主异步清理。拖动使用鼠标捕获和屏幕坐标，以一次窗口定位更新每个鼠标移动；拖动期间暂存数据刷新，释放后合并更新，避免拖动被采集和重绘打断。只在显示内容变化时请求刷新，不使用持续渲染循环或高精度忙轮询。Windows 与 WSL 采集任务分别调度，不能让 WSL 阻塞窗口移动。

数据区第一行使用 Tabler 线框 Windows 徽标，第二行 WSL/Linux 在悬浮窗和任务栏中均使用无外框的 Tabler `>_` 终端图标。两种图标共用线框风格；悬浮窗按数字墨迹高度的 `11/9` 绘制并与读数垂直居中，任务栏组件小尺寸档为 11px。数值或三个短横线位于图标右侧，颜色随主题和高占用状态变化。悬浮窗 GDI 在 4 倍尺寸的临时位图上绘制路径，再用 HALFTONE 缩小；任务栏面板使用按当前 DPI 取整的 XAML 矢量路径。图标均静态着色，不从 ICO 加载行图标。

## 模块边界

- Windows 采集器：取得一次完整系统内存快照。
- WSL 采集脚本：从当前已运行的 WSL 读取 `/proc/meminfo`，向 Windows 本地目录发布快照，按会话租约退出。
- Windows 文件读取器：单独后台线程每秒读取、校验并维护新鲜度；WSL 异常时最多每 30 秒执行只读列表查询，超时两秒，并通过 WSL API 查询版本。
- 指标模型：验证原始值，计算已用量与百分比，记录采样时间、年龄和状态。
- Windows 窗口：接收快照、显示数据、处理交互和位置恢复，不执行阻塞 I/O。
- 任务栏管理器：在 `MemoryMonitor.exe` 内维护隐藏 feed 窗口、ACK/命令/状态协议、Explorer 重启检测和生命周期重试。
- 任务栏注入器：定位 `Shell_TrayWnd` 所属 Explorer，远程装载本项目 DLL，并调用其 Start/Stop 导出。
- 任务栏宿主 DLL：在 Explorer UI 线程解析 `taskbar.dll` 私有 ABI，向 `SystemTrayFrameGrid` 插入两行 XAML 面板并维护清理。

对应源码为 `core/metrics.c`、`windows/main.c`、`windows/taskbar-host.c`、`windows/taskbar-injector.c`、`taskbar/host.cpp.in`、`taskbar/symbols.cpp`、`wsl/collector.sh` 与 `wsl/collector-lib.sh`。显示真实采样；合成数据只用于 `tests/`。

## 主任务栏显示

主程序创建隐藏的 `MemoryMonitor.TaskbarFeed.3` feed 窗口并发布两行文本、严重程度和 tick。`taskbar-injector.c` 与 Windhawk 的核心装载顺序一致：定位 Explorer、分配并写入远程路径和 x86-64 bootstrap、设置只读可执行保护、通过 `NtCreateThreadEx` 调用目标进程中的 `LoadLibraryW`，再以远程线程调用 DLL 的 Start/Stop 导出。只处理 Explorer 单进程，不引入 Windhawk 的全局进程枚举、注入器、private namespace 或运行时文件。

宿主 DLL 从 `Shell_TrayWnd` 的 `TaskbandHWND` 取得 `CTaskBand` 和 `ITaskListWndSite` 虚表子对象，调用 `CTaskBand::GetTaskbarHost`，并从 `TaskbarHost::FrameHeight` 指令恢复 XAML 字段偏移。它递归找到 `SystemTrayFrameGrid`，在 Grid 第 0 列插入自动宽度列，将现有子元素列号加一；面板最多 135 逻辑像素，按读数宽度收缩并让任务栏按钮和托盘内容真实重排。StackPanel 变体使用首个子元素插入路径。

`WH_CALLWNDPROC` 和注册消息只负责把 XAML 操作调度到 Explorer 任务栏 UI 线程，不是初始注入机制。watchdog 每秒检查任务栏树，托盘重建后重新插入。面板以 Segoe UI 原生 `TextBlock` 绘制数字、斜杠、G 与百分号，启用等宽数字并按三列测量宽度；不再用手画路径代替符号，也不通过 `Viewbox` 缩放整行。宽数值通过降低实际字号适配最多 135 逻辑像素，DPI 改变时重新测量；面板只占读数加左右各一个数字宽的空间，因此宽数值或字号变化时也不会留下过大的左侧空白。Windows 与 WSL 两行分别使用 Tabler `brand-windows` 和 `terminal` 矢量路径。两枚图标以 11 个逻辑像素为目标，并按当前 DPI 换算为整数物理像素；描边使用圆头、圆角并随主题色和高占用红色变化。图标和读数均设置垂直居中。斜杠保留与数字相同的原生字号和自然基线，按数字紧致行框高度裁去下端伸出，使上下可见边缘与数字对齐。裁剪高度和宽度随字号及 DPI 向上取整到整数物理像素，仅在布局变化时更新，不平移或缩放笔画。其他文字保留原生基线。构建时从保留上游版本及 MIT 许可的 `assets/icons/brand-windows.svg` 和 `terminal.svg` 提取路径，不引入图标字体或运行时依赖。G 与百分比之间显式保留一个普通空格的测量宽度。占位保留之前的列宽，布局仅在字段宽度或 DPI 变化时重算。保留两行列对齐、高占用红色和 `MenuFlyout`。`Stop` 在 UI 线程移除元素和列、还原 Grid 列号并停止 timer；正常退出随后远程调用 `FreeLibrary`。

主程序 feed 消失超过 3 秒时，Explorer watchdog 会清理 XAML 并调用 `FreeLibraryAndExitThread` 自卸载，避免主进程崩溃后永久残留。Explorer 重启时旧进程句柄失效，管理器会重新定位并注入；ACK 超过 3.5 秒仍不可用时恢复悬浮窗。`viewer.log` 记录注入、符号解析、XAML 插入、ACK 和卸载失败。

Windows 11 x64 实机验证：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tests\taskbar-injected.ps1 `
  -Exe "C:\path\to\MemoryMonitor.exe" `
  -TaskbarDll "C:\path\to\MemoryMonitorTaskbar.dll"
```

测试使用临时目录和合成快照，检查 Explorer 模块路径、最多 135 逻辑像素的自适应 XAML 面板、Windows/WSL 两行、任务按钮和托盘边界重排、命令切换、DLL 卸载、重新注入、正常退出清理及异常退出自清理；还检查原生符号、普通读数、100%、宽容量、过期占位和恢复后的列宽与边界。任务栏截图核对左右可见边距约为一个数字宽。可传 `-CaptureDirectory` 保存各状态的任务栏截图供核查。锁屏时不能向 Explorer 发送真实鼠标事件，此时测试走同一 feed 命令通道并明确报告 `MenuPointerTested=false`；桌面可交互时会真实右键打开原生菜单，再用 UI Automation 调用菜单命令。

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

真正休眠恢复时脚本可能因租约过期退出；预览版显示占位并记录等待或过期原因。WSL 内自启动推荐用一个 systemd 用户单元直接运行 `wsl/collector.sh`（`Type=simple`、`Restart=always`、`RestartSec=30`），不做额外的租约预检查：读取端没起来时采集器自己退出，单元稍后重试。`start.sh` 发现该单元已启用时只启动查看器并重启单元，避免和单元争同一把锁。真实休眠恢复、无人值守交接和自然空闲退出影响必须单独记录，不承诺无保活。

## 资源预算与构建方向

首轮原型目标为 EXE 不超过 1 MiB，稳定阶段主进程私有提交内存不超过 10 MiB、工作集不超过 20 MiB，工具及其采集子进程的平均 CPU 占整机总算力不超过 0.1%。任务栏 DLL 的私有页、工作集和 CPU 归 Explorer 口径，必须单独报告 Explorer 增量；工作集包含共享页，不能作为独占物理内存使用量。

`scripts/measure-injected.ps1` 在注入前记录 Explorer 基线，同时采样主进程、Explorer 注入均值和卸载后数值。测量启动阶段及预热后至少 30 分钟的运行情况，分别记录主进程、Explorer 增量、采集子进程的平均值、峰值、CPU 时间、调用次数及句柄变化。Explorer CPU 包含其正常后台活动，不能当作 DLL 独占 CPU；外部 WSL 进程无法准确计量时应标明缺口。

构建使用固定 `llvm-mingw 20261117` UCRT x64 工具链，下载 SHA-256 校验值由 `scripts/toolchain.sh` 记录；C++/WinRT projection headers 通过 `MEMORY_MONITOR_WINRT_INCLUDE` 或外部缓存提供。`scripts/build.sh` 生成版本资源、panel 源码和宿主源码，编译静态 C++ 运行时的 DLL，检查导入表并记录哈希。被禁止的导入包括 `windhawk.dll`、`libc++.dll` 和 `libunwind.dll`；工具链及 headers 仅供构建，不分发进应用目录。

## 测试与交付

`scripts/test.sh` 使用合成输入覆盖正常值、零可用、可用等于总量、零总量、缺失字段、重复字段、错误单位、空白差异、整数溢出和新鲜度推进；C 测试开启 AddressSanitizer / UndefinedBehaviorSanitizer。`tests/collector-lifecycle.py` 需在已运行的 WSL 执行，检查真实采集、锁和租约退出；输入不会写入公共仓库。

进程集成验证覆盖 WSL 未安装、未运行、WSL 1、不支持的输出、超时、停止竞态及退出取消。Windows 实机验证覆盖交互、DPI、多屏、休眠恢复、Explorer 重启、注入失败回退、菜单、资源增量及长时间运行的 CPU、工作集和句柄数。

构建入口应固定或记录工具链版本，允许缓存到仓库外，输出放 `build/` 或 `dist/`。不提交工具链、构建产物、真实配置、日志或用户采样。首次可运行版本再设置唯一版本来源并补充 README 中的真实命令。

预览版使用便携目录：`data/window.ini` 保存窗口位置和选定发行版，其他文件为短期运行状态。不假定具体盘符、用户名或部署路径；说明中使用通用示例。自动测试仅清理自身临时目录和进程，不启停用户 WSL 或修改系统配置。
