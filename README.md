# Memory Monitor / 内存监控悬浮窗

Windows 原生内存监控悬浮窗，以图标标识两行数据，分别显示 Windows 与 WSL 2 内部的「已用 / 总量 G · 百分比」，均保留一位小数。主程序使用 C17 + Win32 + GDI；任务栏模式由随程序分发的 `MemoryMonitorTaskbar.dll` 注入 Explorer，并沿用原生 XAML 布局。运行时不依赖 Windhawk、服务或常驻 helper。

**当前预览版支持 Windows 悬浮窗和主任务栏两种显示方式。** 实机验证及未完成项见下文；版本唯一来源为 [VERSION](VERSION)。

## 使用

1. 构建后将 `dist/MemoryMonitor/` 整个目录复制到一个 WSL 可写的 Windows 本地目录，保留 `scripts/` 和 `wsl/`。不要放到 WSL UNC 路径或网络盘；无需管理员权限。
2. 在**已经运行的 WSL 2** 中启动，以下路径仅为示例：

   ```bash
   bash /mnt/d/Apps/MemoryMonitor/scripts/start.sh /mnt/d/Apps/MemoryMonitor
   ```

3. 窗口在观察到第二份连续更新的 WSL 快照后开始显示数值。拖动可移动，右键菜单可退出或打开项目关于页；位置自动保存，启动、分辨率变化或从任务栏切回时会恢复到屏幕工作区内。

第一行使用 Tabler 线框 Windows 徽标；第二行 WSL/Linux 使用 Tabler `>_` 终端图标。两种图标使用同一套开源图标的笔画风格，悬浮窗和任务栏组件的小尺寸档均为 11px，比数字墨迹略大并与读数垂直居中；任务栏图标以整数物理像素尺寸和 1px 左右描边保持清晰，悬浮窗用超采样缩小得到平滑边缘。终端符号也能表示 CLI，不依赖 WSL 内发行版名称。每行以一位小数显示「已用/总量 G　百分比」，斜杠两侧不加空格。每列至少预留两个整数位，两行的小数点和百分号上下对齐。数值超过两位整数时只加宽对应列。悬浮窗的小尺寸档采用与任务栏组件相同的 Segoe UI 字号、读数列宽和间距；上下左右留白均为一个数字宽。读数较宽时也按任务栏的 135 DIP 上限缩小字号。标准与大尺寸沿用同一布局放大。短数值在自己的列内右对齐，G 与百分比之间留一个普通空格。右键菜单可切换亮色/暗色主题和小、标准、大三个尺寸档，滚轮也可调尺寸；“关于”打开 [GitHub 源码仓库](https://github.com/ZeroJehovah/memory-monitor)，其他设置保存在 `data/window.ini`。拖动时暂停界面数据刷新，松开后显示最新值。图标来源和 MIT 许可见 [`assets/icons/README.md`](assets/icons/README.md)。

`start.sh` 从当前 WSL 启动 Windows 程序和一个后台采集脚本，不执行启动、停止或重启发行版的命令。没有 Windows 侧的服务、计划任务或开机启动配置，脚本停止时也不会关闭用户 WSL 会话。

可选的 WSL 内自启动由一个 systemd 用户单元负责，单元只运行采集器本身，不启动发行版、不启动 Windows 程序：

```ini
# ~/.config/systemd/user/memory-monitor-collector.service
[Unit]
Description=memory-monitor WSL collector
StartLimitIntervalSec=0

[Service]
Type=simple
ExecStart=/usr/bin/bash /mnt/d/Apps/MemoryMonitor/wsl/collector.sh /mnt/d/Apps/MemoryMonitor/data
Restart=always
RestartSec=30
NoNewPrivileges=true

[Install]
WantedBy=default.target
```

```bash
systemctl --user daemon-reload
systemctl --user enable --now memory-monitor-collector.service
journalctl --user -u memory-monitor-collector -n 20
```

读取端关闭时采集器按租约自行退出，单元在 `RestartSec` 之后重试，因此不需要额外的包装脚本。配置了该单元后，`start.sh` 只会启动查看器并重启单元，不再另外启动采集进程。

Windows 和 WSL 每秒采样一次。窗口每秒取两边最新的有效数据，一起更新两行。任一侧采集失败或连续 3 秒没有新样本，该行显示 `- / - -`。三个短横线在原列内右对齐，恢复后自动换回数值。

悬浮窗和任务栏都按行提示高占用。Windows 和 WSL 默认阈值均为 **90%**。某一行的实际占用率达到阈值时，该行所有文字与图标一起变红。占用下降或采样失效时，恢复正常主题色。

关闭窗口会删除会话文件，脚本通常在下一秒退出；窗口异常退出后，脚本在租约停止更新约 20 秒后退出。重新启动查看器或 WSL 重启后，配置了 systemd 用户单元时采集器会在 30 秒内自动回来，否则重新执行上述 WSL 启动命令。直接双击 EXE 仅启动读取端，不会自动启动 WSL 或采集脚本。

这里的「总量」表示系统可管理的物理内存总量；「当前可用」是仍可分配的量。已用量统一由总量减当前可用量得到。Windows 与 WSL 是两个观察视角，不能相加。

## 在主任务栏显示

在 Windows 11 x64 上，任务栏模式会将两行读数固定显示在主屏通知区域左侧。启动监控后，右键勾选「在任务栏显示」。任务栏首次应用有效数据后会通过 ACK 消息立即隐藏悬浮窗，不额外等待一秒刷新；切回悬浮窗时，菜单命令立即显示窗口，任务栏面板随后异步清理。在任务栏读数上右键选择「切换到悬浮窗」可恢复悬浮窗，选择「关于」打开 GitHub 源码页，选择「退出」会关闭面板和程序。点击菜单外或按 Esc 可关闭菜单。读数采用 `21.4/27.7G 77.4%` 这样的格式，上下两行的图标对齐，已用量、总量和百分比三列各自按小数点对齐。短数值在列内靠右，图标与数值列之间、百分号右侧各留一个数字宽。面板使用任务栏背景透明效果并跟随系统亮暗主题，悬浮窗保留自己的主题、尺寸和位置。

任务栏模式不使用 Windhawk 的进程、DLL、helper 或便携目录。`MemoryMonitor.exe` 通过远程内存写入和 `NtCreateThreadEx` 在 `explorer.exe` 中装载自己的 `MemoryMonitorTaskbar.dll`，再调用 DLL 内的启动和停止导出。DLL 在 Explorer 的任务栏 UI 线程上向 `SystemTrayFrameGrid` 插入一列，保留旧模组的实际重排效果：面板最多占 135 个逻辑像素，并按读数宽度收缩，任务按钮和托盘内容分别让出对应空间。

面板、两行读数、高占用红色和 `MenuFlyout` 菜单均位于 Explorer 的 XAML 树中。任务栏使用 Segoe UI 原生数字、斜杠和百分号，斜杠保留相同字号与自然基线，裁去超出数字高度的下端，使上下边缘对齐数字，两枚 Tabler 线框矢量图标为 11px，与文字垂直居中，并以整数物理像素尺寸和 1px 左右描边绘制；宽容量通过选择较小字号适配，不缩放绘制后的整行。主程序退出或切回悬浮窗时会先移除面板和列，再卸载 DLL；主程序异常退出时，Explorer 内的 watchdog 会发现 feed 消失，清理 XAML 后自行卸载。资源管理器重启后，主进程会重新注入并恢复面板；恢复期间自动显示悬浮窗。

注入后的 DLL 内存会计入 Explorer 的资源口径。`scripts/measure-injected.ps1` 会同时记录主进程、Explorer 基线、注入期间均值和卸载后数值，避免把 Explorer 增量误算成主进程占用。

任务栏宿主和面板源自 Taskbar Disk Space Label 的 GPL-3.0 实现，随构建产物附带 `licenses/GPL-3.0.txt`。

## 构建与测试

已验证构建环境为 Ubuntu 24.04 x64、Bash、curl、tar、xz-utils、sha256sum、Python 3；Linux 核心测试还需要 GCC。任务栏 DLL 还需要 C++/WinRT projection headers，构建目录中必须存在 `winrt/Windows.UI.Xaml.h`。运行采集只需要 Bash 4.4+、util-linux 的 `flock`、`setsid`、coreutils 的 `mv`、`sleep`、`rm` 及 WSL 自带的互操作支持。

```bash
export MEMORY_MONITOR_WINRT_INCLUDE=/path/to/cppwinrt/include
bash scripts/test.sh
bash scripts/build.sh
python3 tests/collector-lifecycle.py  # 在已经运行的 WSL 中执行
```

构建脚本下载并校验固定版本 `llvm-mingw 20261117` 的 UCRT x64 工具链，缓存在 `${XDG_CACHE_HOME:-$HOME/.cache}/memory-monitor`，不安装系统软件。依赖用途、版本和 SHA-256 在 [toolchain.sh](scripts/toolchain.sh)；也可用 `MEMORY_MONITOR_TOOLCHAIN_CACHE` 指定缓存目录。C++/WinRT headers 可通过 `MEMORY_MONITOR_WINRT_INCLUDE` 指定，或放到工具链缓存同级的 `cppwinrt/include`。构建输出为 `MemoryMonitor.exe` 和 `MemoryMonitorTaskbar.dll`，并检查导入表中没有 Windhawk 或动态 libc++/libunwind。Windows 运行只依赖系统 DLL、UCRT 和 `dbghelp.dll`，不读取 Windhawk 文件。

Windows 功能检查使用合成快照，在临时目录运行并清理自己的窗口：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tests\windows-smoke.ps1 -Exe "C:\path\to\MemoryMonitor.exe"
powershell -NoProfile -ExecutionPolicy Bypass -File tests\taskbar-injected.ps1 -Exe "C:\path\to\MemoryMonitor.exe" -TaskbarDll "C:\path\to\MemoryMonitorTaskbar.dll"
```

悬浮窗检查可额外传 `-CaptureDirectory` 保存亮暗主题、三档尺寸及状态截图；结果文件由 `-ResultPath` 指定。

资源测量入口如下；数据目录中的 `window.ini` 应先启用 `taskbar=1`。脚本会分别报告主进程和 Explorer 注入增量，但 Explorer CPU 包含其正常后台活动：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\measure-injected.ps1 `
  -Exe "C:\path\to\MemoryMonitor.exe" -Data "C:\path\to\data" `
  -Seconds 1800 -OutputPath taskbar-metrics.json
```

## 配置、升级与卸载

要分别调整阈值，编辑 `data/window.ini` 中的两项，保存后重新启动监控。填写 1 到 100 的整数，不带百分号。缺失或无效的设置按该项默认值 90 处理。

```ini
[thresholds]
windows_percent=90
wsl_percent=90
```

- 默认数据目录为 EXE 同目录的 `data/`。可传 `--data-dir "D:\path\data" --distro "distribution-name"`；`start.sh` 自动传入当前发行版名称并保存到本地 `window.ini`。
- `data/` 包含快照、租约、锁文件、窗口位置、主题/尺寸设置和脚本错误输出，不提交或上传。仅选择一个 WSL 2 发行版作为发布入口；同目录的重复窗口或脚本会被拒绝。
- 升级时先通过右键退出，等待脚本结束，然后替换 EXE、`MemoryMonitorTaskbar.dll`、`scripts/`、`wsl/` 和 `licenses/`，保留 `data/window.ini`。重新从 WSL 启动即可。
- 卸载时退出并等待采集脚本结束，删除整个应用目录即可；没有系统服务或自启动项需要移除。
- 出现短横线时查看 `data/viewer.log`。按时间和来源可定位 Windows API 错误、WSL 文件读写、解析、版本、序号停更或租约问题。日志按故障变化记录，恢复时也会留一条记录。WSL 脚本的内存字段校验、写入失败和租约退出原因在 `data/collector.log`。

## 验证范围

已在 Windows 11 x64 实机运行真实采集，并检查合成快照的计算、过期、格式错误、恢复、单实例、退出租约清理，以及模拟恢复消息、显示变化消息和 150% DPI 消息。此前的 Windows 悬浮窗冒烟检查还验证一位小数与 `G` 单位、百分比增至三位时仅扩展百分比列、大容量恢复后窗口收窄、亮暗背景及设置持久化、三个尺寸档、滚轮改尺寸、拖动捕获与延后刷新；Windows 截图逐像素核对图标上下边缘、数字列及右边距。Linux 核心测试启用 AddressSanitizer / UndefinedBehaviorSanitizer；脚本测试覆盖字段、单位、溢出、重复写入及租约失效。

在 Windows 11 x64 主任务栏上已经实测项目 DLL 注入 Explorer、`SystemTrayFrameGrid` 插入列、Windows/WSL 两行数据、任务按钮和托盘内容重排、切回悬浮窗后的 DLL 卸载、重新注入、正常退出清理，以及主进程被强制结束后 watchdog 自清理。当前面板最多 135 DIP，并按读数宽度收缩。0.5.1 验证了此前 150 DIP 面板的原生符号、两行列对齐及普通、100%、宽容量、过期占位和恢复场景，并抓取任务栏截图核对清晰度；0.5.2 验证记录覆盖自适应宽度、边距和重排；0.5.8 在 96 DPI 实机截图确认两枚图标均为 11×11px，且中心与两行文字中心一致；0.5.9 的 Windows 冒烟测试确认悬浮窗图标/文字按 `11/9` 比例显示且四边留白相等。测试使用临时目录和合成快照；菜单指针检查结果以对应版本验证记录为准。

真实系统休眠、多显示器热拔插、WSL 自然空闲退出影响及完整 30 分钟整体资源预算验收仍待验证。后台脚本与跨系统 I/O 可能影响 WSL 存活，预览版不宣称已经满足这项约束；不会主动启停发行版来制造测试条件。

## 开发

公开实现契约与验证要求见 [DEVELOPMENT.md](DEVELOPMENT.md)，Agent 修改规则见 [AGENTS.md](AGENTS.md)。

代码、测试和构建均不依赖私有项目文档。公开仓库仅使用合成测试数据；真实配置、运行快照及本机测量结果保留在仓库外。
