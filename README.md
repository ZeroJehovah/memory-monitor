# Memory Monitor / 内存监控悬浮窗

Windows 原生内存监控悬浮窗，以 Windows 徽标和 Ubuntu 徽标标识两行数据，分别显示 Windows 与 WSL 2 内部的「已用 / 总量 G · 百分比」，均保留一位小数。静态单色图标嵌入 EXE；C17 + Win32 + GDI，不引入额外的运行时 UI 或图像库，轻量优先。

**当前状态：0.1.0 预览版。Windows x64 程序与 WSL Bash 采集脚本已实现。** 实机验证及未完成项见下文；版本唯一来源为 [VERSION](VERSION)。

## 使用

1. 构建后将 `dist/MemoryMonitor/` 整个目录复制到一个 WSL 可写的 Windows 本地目录，保留 `scripts/` 和 `wsl/`。不要放到 WSL UNC 路径或网络盘；无需管理员权限。
2. 在**已经运行的 WSL 2** 中启动，以下路径仅为示例：

   ```bash
   bash /mnt/d/Apps/MemoryMonitor/scripts/start.sh /mnt/d/Apps/MemoryMonitor
   ```

3. 窗口出现后约 5–7 秒显示 WSL 的新样本。拖动可移动，右键菜单可退出；位置自动保存。

窗口中 Windows 徽标对应第一行，Ubuntu 徽标对应第二行 WSL/Linux 指标；图标不依赖 WSL 内发行版名称。每行以一位小数显示「已用 / 总量 G　百分比」。每列至少预留两个整数位，两行的小数点和百分号上下对齐。数值超过两位整数时只加宽对应列。窗口随当前内容收放，图标与本行文字的可见高度一致。右键菜单可切换亮色/暗色主题和小、标准、大三个尺寸档，滚轮也可调尺寸；设置保存在 `data/window.ini`。拖动时暂停界面数据刷新，松开后显示最新值。素材来源和 MIT 许可见 [`assets/icons/README.md`](assets/icons/README.md)。

`start.sh` 从当前 WSL 启动 Windows 程序和一个后台采集脚本，不执行启动、停止或重启发行版的命令。没有服务、计划任务或开机启动配置。脚本停止时不会关闭用户 WSL 会话。

Windows 每秒读取系统内存和 `data/wsl.snapshot`；脚本每 5 秒更新文件。窗口启动或恢复后等待样本序号推进，15 秒没有新样本就显示过期，Windows 行继续更新。文件坏损或读取失败单独显示错误，不用零值掩盖失败。

关闭窗口会删除会话文件，脚本通常在 5 秒内退出；窗口异常退出后，脚本在租约停止更新约 20 秒后退出。重新启动或 WSL 自然退出后再次使用，请重新执行上述 WSL 启动命令。直接双击 EXE 仅启动读取端，不会自动启动 WSL 或采集脚本。

这里的「总量」表示系统可管理的物理内存总量；「当前可用」是仍可分配的量。已用量统一由总量减当前可用量得到。Windows 与 WSL 是两个观察视角，不能相加。

## 构建与测试

已验证构建环境为 Ubuntu 24.04 x64、Bash、curl、tar、xz-utils、sha256sum；Linux 核心测试还需要 GCC，脚本集成测试需要 Python 3。运行采集只需要 Bash 4.4+、util-linux 的 `flock`、`setsid`、coreutils 的 `mv`、`sleep`、`rm` 及 WSL 自带的互操作支持。

```bash
bash scripts/test.sh
bash scripts/build.sh
python3 tests/collector-lifecycle.py  # 在已经运行的 WSL 中执行
```

构建脚本下载并校验固定版本 `llvm-mingw 20261117` 的 UCRT x64 工具链，缓存在 `${XDG_CACHE_HOME:-$HOME/.cache}/memory-monitor`，不安装系统软件。依赖用途、版本和 SHA-256 在 [toolchain.sh](scripts/toolchain.sh)；也可用 `MEMORY_MONITOR_TOOLCHAIN_CACHE` 指定缓存目录。Windows 运行依赖操作系统已有 DLL/UCRT，不需要额外 UI 或语言运行时。

Windows 功能检查使用合成快照，在临时目录运行并清理自己的窗口：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tests\windows-smoke.ps1 -Exe "C:\path\to\MemoryMonitor.exe"
```

资源测量入口如下；结果只覆盖指定 Windows 主进程，Linux 采集器与查询子进程必须另测，不能将其解释为总成本：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\measure.ps1 -ProcessId 1234 -Seconds 1800 -OutputPath viewer-metrics.json
```

## 配置、升级与卸载

- 默认数据目录为 EXE 同目录的 `data/`。可传 `--data-dir "D:\path\data" --distro "distribution-name"`；`start.sh` 自动传入当前发行版名称并保存到本地 `window.ini`。
- `data/` 包含快照、租约、锁文件、窗口位置、主题/尺寸设置和脚本错误输出，不提交或上传。仅选择一个 WSL 2 发行版作为发布入口；同目录的重复窗口或脚本会被拒绝。
- 升级时先通过右键退出，等待脚本结束，然后替换 EXE、`scripts/`、`wsl/`，保留 `data/window.ini`。重新从 WSL 启动即可。
- 卸载时退出并等待采集脚本结束，删除整个应用目录即可；没有系统服务或自启动项需要移除。
- 显示等待或过期时，检查 `data/collector.log`、目录写权限及脚本是否运行；不能据文件过期断言 WSL 已停止。程序在启动和异常时低频只读枚举 WSL，区分可确认的未安装、未运行及 WSL 1 状态，无法确认时保留等待/过期信息。

## 验证范围

已在 Windows 11 x64 实机运行真实采集，并检查合成快照的计算、过期、格式错误、恢复、单实例、退出租约清理，以及模拟恢复消息、显示变化消息和 150% DPI 消息。本轮 Windows 冒烟检查还验证一位小数与 `G` 单位、百分比增至三位时仅扩展百分比列、大容量恢复后窗口收窄、亮暗背景及设置持久化、三个尺寸档、滚轮改尺寸、拖动捕获与延后刷新；Windows 截图逐像素核对图标上下边缘、数字列及右边距。Linux 核心测试启用 AddressSanitizer / UndefinedBehaviorSanitizer；脚本测试覆盖字段、单位、溢出、重复写入及租约失效。

真实系统休眠、多显示器热拔插、WSL 自然空闲退出影响及完整 30 分钟整体资源预算验收仍待验证。后台脚本与跨系统 I/O 可能影响 WSL 存活，预览版不宣称已经满足这项约束；不会主动启停发行版来制造测试条件。

## 开发

公开实现契约与验证要求见 [DEVELOPMENT.md](DEVELOPMENT.md)，Agent 修改规则见 [AGENTS.md](AGENTS.md)。

代码、测试和构建均不依赖私有项目文档。公开仓库仅使用合成测试数据；真实配置、运行快照及本机测量结果保留在仓库外。
