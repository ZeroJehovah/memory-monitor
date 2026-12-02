param(
    [Parameter(Mandatory=$true)][string]$Exe,
    [Parameter(Mandatory=$true)][string]$Data,
    [int]$Seconds=300,
    [string]$OutputPath
)
$ErrorActionPreference='Stop'
[Console]::OutputEncoding=[Text.Encoding]::UTF8
if ($Seconds -lt 10) { throw 'Measure at least 10 seconds.' }
Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public class MeasureInjectedNative {
    public delegate bool EnumProc(IntPtr hwnd,IntPtr lparam);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern IntPtr FindWindow(string cls,string title);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc proc,IntPtr lparam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd,out uint pid);
    [DllImport("user32.dll",CharSet=CharSet.Unicode)] public static extern int GetClassName(IntPtr hwnd,StringBuilder text,int count);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hwnd,uint msg,IntPtr w,IntPtr l);
    public static IntPtr FindProcessWindow(uint pid,string className) {
        IntPtr found=IntPtr.Zero;
        EnumWindows((hwnd,lparam)=>{
            uint owner=0;
            if(GetWindowThreadProcessId(hwnd,out owner)==0||owner!=pid) return true;
            var text=new StringBuilder(128);
            if(GetClassName(hwnd,text,text.Capacity)==0||!String.Equals(text.ToString(),className,StringComparison.OrdinalIgnoreCase)) return true;
            found=hwnd;
            return false;
        },IntPtr.Zero);
        return found;
    }
}
'@

$viewer=$null
$explorerPid=0
$module=4096*1024
$samples=New-Object 'System.Collections.Generic.List[object]'

function Explorer-Process {
    $taskbar=[MeasureInjectedNative]::FindWindow('Shell_TrayWnd',$null)
    if ($taskbar -eq [IntPtr]::Zero) { throw 'Shell_TrayWnd is unavailable.' }
    $script:explorerPid=0
    [void][MeasureInjectedNative]::GetWindowThreadProcessId($taskbar,[ref]$script:explorerPid)
    Get-Process -Id $script:explorerPid
}
function Explorer-Dll([Diagnostics.Process]$Explorer) {
    $Explorer.Refresh()
    $Explorer.Modules | Where-Object { $_.ModuleName -eq 'MemoryMonitorTaskbar.dll' } | Select-Object -First 1
}
function Snapshot([Diagnostics.Process]$Process) {
    $Process.Refresh()
    [PSCustomObject]@{
        PrivateBytes=$Process.PrivateMemorySize64
        WorkingSetBytes=$Process.WorkingSet64
        CpuSeconds=$Process.TotalProcessorTime.TotalSeconds
        Handles=$Process.HandleCount
        Threads=$Process.Threads.Count
    }
}
function Wait-For([scriptblock]$Condition,[int]$Seconds=12,[string]$Message='condition') {
    $deadline=[DateTime]::UtcNow.AddSeconds($Seconds)
    do {
        $value=& $Condition
        if ($value) { return $value }
        Start-Sleep -Milliseconds 100
    } while ([DateTime]::UtcNow -lt $deadline)
    throw "Timed out waiting for $Message"
}
function Find-Panel {
    $condition=New-Object Windows.Automation.PropertyCondition(
        [Windows.Automation.AutomationElement]::AutomationIdProperty,'MemoryMonitorPanel')
    [Windows.Automation.AutomationElement]::RootElement.FindFirst(
        [Windows.Automation.TreeScope]::Descendants,$condition)
}
function Stop-Viewer {
    if (-not $viewer -or $viewer.HasExited) { return }
    $window=[MeasureInjectedNative]::FindProcessWindow([uint32]$viewer.Id,'MemoryMonitorWindow')
    if ($window -ne [IntPtr]::Zero) { [void][MeasureInjectedNative]::PostMessage($window,0x0010,[IntPtr]::Zero,[IntPtr]::Zero) }
    if (-not $viewer.WaitForExit(18000)) { throw 'Viewer did not stop within 18 seconds.' }
}

try {
    if (-not (Test-Path -LiteralPath $Exe)) { throw "Viewer not found: $Exe" }
    [IO.Directory]::CreateDirectory($Data)|Out-Null
    $explorer=Explorer-Process
    if (Explorer-Dll $explorer) { throw 'Taskbar DLL is already loaded. Exit the injected viewer first.' }
    if (Get-Process windhawk -ErrorAction SilentlyContinue) { throw 'Windhawk is running; measurements would not isolate this app.' }
    Start-Sleep -Seconds 2
    $explorerBefore=Snapshot $explorer

    $viewer=Start-Process -FilePath $Exe -ArgumentList ("--data-dir `"$Data`"") -PassThru
    $loaded=Wait-For { Explorer-Dll $explorer } 15 'taskbar DLL in Explorer'
    $module=$loaded.ModuleMemorySize
    [void](Wait-For { Find-Panel } 10 'injected XAML panel')
    Start-Sleep -Seconds 3

    $viewerCpuStart=(Snapshot $viewer).CpuSeconds
    $explorerCpuStart=(Snapshot $explorer).CpuSeconds
    $timer=[Diagnostics.Stopwatch]::StartNew()
    do {
        if ($viewer.HasExited) { throw 'The measured viewer exited.' }
        $v=Snapshot $viewer
        $e=Snapshot $explorer
        $samples.Add([PSCustomObject]@{
            Elapsed=$timer.Elapsed.TotalSeconds
            ViewerPrivateBytes=$v.PrivateBytes
            ViewerWorkingSetBytes=$v.WorkingSetBytes
            ExplorerPrivateBytes=$e.PrivateBytes
            ExplorerWorkingSetBytes=$e.WorkingSetBytes
        })
        Start-Sleep -Seconds 1
    } while ($timer.Elapsed.TotalSeconds -lt $Seconds)
    $elapsed=$timer.Elapsed.TotalSeconds
    $viewerCpu=(Snapshot $viewer).CpuSeconds-$viewerCpuStart
    $explorerCpu=(Snapshot $explorer).CpuSeconds-$explorerCpuStart
    $viewerPrivate=$samples|Measure-Object ViewerPrivateBytes -Average -Maximum
    $viewerWorking=$samples|Measure-Object ViewerWorkingSetBytes -Average -Maximum
    $explorerPrivate=$samples|Measure-Object ExplorerPrivateBytes -Average -Maximum
    $explorerWorking=$samples|Measure-Object ExplorerWorkingSetBytes -Average -Maximum

    Stop-Viewer
    [void](Wait-For { -not (Explorer-Dll $explorer) } 15 'DLL unload after viewer exit')
    Start-Sleep -Seconds 2
    $explorerAfter=Snapshot $explorer
    $processorCount=[Environment]::ProcessorCount
    $report=[PSCustomObject]@{
        ViewerPid=$viewer.Id
        ExplorerPid=$explorerPid
        ElapsedSeconds=$elapsed
        Samples=$samples.Count
        LogicalProcessors=$processorCount
        TaskbarDllImageBytes=$module
        ViewerPrivateBytesAverage=$viewerPrivate.Average
        ViewerPrivateBytesPeak=$viewerPrivate.Maximum
        ViewerWorkingSetBytesAverage=$viewerWorking.Average
        ViewerWorkingSetBytesPeak=$viewerWorking.Maximum
        ViewerCpuSeconds=$viewerCpu
        ViewerCpuPercentMachine=100*$viewerCpu/$elapsed/$processorCount
        ExplorerBaselinePrivateBytes=$explorerBefore.PrivateBytes
        ExplorerBaselineWorkingSetBytes=$explorerBefore.WorkingSetBytes
        ExplorerInjectedPrivateBytesAverage=$explorerPrivate.Average
        ExplorerInjectedWorkingSetBytesAverage=$explorerWorking.Average
        ExplorerPrivateDeltaAverage=$explorerPrivate.Average-$explorerBefore.PrivateBytes
        ExplorerWorkingSetDeltaAverage=$explorerWorking.Average-$explorerBefore.WorkingSetBytes
        ExplorerCpuSecondsDuringMeasurement=$explorerCpu
        ExplorerCpuPercentMachine=100*$explorerCpu/$elapsed/$processorCount
        ExplorerPrivateBytesAfterUnload=$explorerAfter.PrivateBytes
        ExplorerWorkingSetBytesAfterUnload=$explorerAfter.WorkingSetBytes
        Scope='Viewer plus Explorer process totals. Explorer CPU includes its normal background activity; the memory delta is the observed injected increase.'
        SamplesDetail=$samples
    }
    $json=$report|ConvertTo-Json -Depth 5
    if ($OutputPath) { [IO.File]::WriteAllText($OutputPath,$json,[Text.UTF8Encoding]::new($false)) }
    $json
} finally {
    try { Stop-Viewer } catch { if ($viewer -and -not $viewer.HasExited) { Stop-Process -Id $viewer.Id -Force } }
    if ($viewer) { $viewer.Dispose() }
}
